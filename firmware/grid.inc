// Included once, after gallery_index. Only the loop owns FAT, power and LRU.
namespace grid {
constexpr int W=66,H=57,N=W*H;
struct Cache {
    struct Entry {uint32_t id=0;uint64_t used=0;} entries[24];
    uint64_t revision=0,clock=0;
    uint16_t* data=nullptr;
    unsigned hits=0,misses=0;
    void clear(){free(data);data=nullptr;revision=clock=0;for(auto& e:entries)e={};}
    bool reserve(uint64_t rev){
        if(revision!=rev){clear();revision=rev;}
        if(!data)data=static_cast<uint16_t*>(ps_malloc(24*N*2));
        return data!=nullptr;
    }
    bool get(uint64_t rev,uint32_t id,uint16_t* out){
        if(!data||!id||rev!=revision)return false;
        for(unsigned i=0;i<24;++i)if(entries[i].id==id){
            entries[i].used=++clock;
            if(out)memcpy(out,data+i*N,N*2);
            return true;
        }
        return false;
    }
    void put(uint64_t rev,uint32_t id,const uint16_t* pixels){
        if(!data||rev!=revision)return;
        unsigned slot=0;
        for(unsigned i=0;i<24;++i){
            if(entries[i].id==id){slot=i;break;}
            if(entries[i].used<entries[slot].used)slot=i;
        }
        memcpy(data+slot*N,pixels,N*2);entries[slot]={id,++clock};
    }
} cache;

struct Job {
    std::atomic<bool> stop{false},done{false};
    uint8_t* bytes=nullptr;
    size_t size=0,pos=0;
    uint32_t id=0,readUs=0,decodeUs=0,sampleUs=0;
    uint64_t revision=0;
    bool running=false,ok=false,oom=false;
    int row[W],col[H],filled=0,divisor=1;
    uint16_t pixels[N];
    ~Job(){free(bytes);}
    static int block(JPEGDRAW* d){
        if(!d||!d->pUser||!d->pPixels)return 0;
        auto& j=*static_cast<Job*>(d->pUser);
        if(j.stop.load())return 0;
        const auto start=micros();
        // Rotated target x maps to increasing JPEG y; y to decreasing x.
        int x=int(std::lower_bound(j.row,j.row+W,d->y)-j.row);
        for(;x<W&&j.row[x]<d->y+d->iHeight;++x){
            const auto* line=d->pPixels+(j.row[x]-d->y)*d->iWidth;
            for(int y=0;y<H;++y)if(j.col[y]>=d->x&&j.col[y]<d->x+d->iWidth){
                j.pixels[y*W+x]=line[j.col[y]-d->x];++j.filled;
            }
        }
        j.sampleUs+=micros()-start;return 1;
    }
    bool decode(JPEGDEC& jpeg){
        if(stop||size<64||bytes[0]!=255||bytes[1]!=216||bytes[size-2]!=255||bytes[size-1]!=217)return false;
        const auto start=micros();
        if(!jpeg.openRAM(bytes,int(size),block))return false;
        const int w=jpeg.getWidth(),h=jpeg.getHeight();
        if(w<1||h<1||w>5120||h>5120){jpeg.close();return false;}
        while(divisor<8&&h/(2*divisor)>=W&&w/(2*divisor)>=H)divisor*=2;
        const int a=h/divisor,b=w/divisor;
        const int cw=std::max(1,std::min(a,b*W/H)),ch=std::max(1,std::min(b,a*H/W));
        for(int x=0;x<W;++x)row[x]=(a-cw)/2+x*cw/W;
        for(int y=0;y<H;++y)col[y]=b-1-((b-ch)/2+y*ch/H);
        jpeg.setUserPointer(this);jpeg.setPixelType(RGB565_LITTLE_ENDIAN);
        const int scale=divisor==8?JPEG_SCALE_EIGHTH:divisor==4?JPEG_SCALE_QUARTER:divisor==2?JPEG_SCALE_HALF:0;
        const bool success=jpeg.decode(0,0,scale);
        jpeg.close();decodeUs=micros()-start-sampleUs;
        return success&&!stop&&filled==N;
    }
};
// No queue. A cancelled job remains owned until its final release-store.
Job* job=nullptr;
File input;
sdboard::Lease inputLease;
bool holding=false;
uint32_t epoch=1,candidates[12]{};
unsigned count=0,cursor=0;
bool planned=false;
StorageInfo space;
uint64_t revision(){
    return sd_ok&&mounted&&transfer_mode==Transfer::None&&sdboard::service.readAllowed(sdboard::Scene::Local)?
        (uint64_t(epoch)<<32)|recipe_generation():0;
}
void finishRead(){
    if(!holding)return;
    {BusLock lock;if(input){
        if(inputLease.live())input.close();
        else {
            // Releasing File may call fclose; managed admission depends on the
            // real authority's proven stale-descriptor driver fence.
            sdboard::service.detach();sd_ok=false;input=File{};
        }
    }}
    inputLease.reset();board::power_end_work();holding=false;
}
void reap(){
    if(job&&job->stop&&(!job->running||job->done.load())){
        // Keep a completed decode for the same photo and revision, never the old tile.
        if(job->running&&job->ok&&job->revision==revision())
            cache.put(job->revision,job->id,job->pixels);
        delete job;job=nullptr;
    }
}
void cancel(){
    if(job)job->stop=true;
    finishRead();reap();planned=false;count=cursor=0;
}
void invalidate(bool mount){
    cancel();cache.clear();space={};++epoch;
    if(mount)gallery_index={};
    for(auto& e:recent)e={};
}
void worker(void* arg){
    auto* j=static_cast<Job*>(arg);
    auto* jpeg=new(std::nothrow) JPEGDEC;
    if(jpeg){j->ok=j->decode(*jpeg);delete jpeg;}else j->oom=true;
    j->done.store(true);
    vTaskDelete(nullptr);
}
TileResult step(uint32_t id,uint16_t* out,bool lookup){
    const auto rev=revision();
    if(!rev||!id||id>999999)return TileResult::Error;
    if(lookup){
        const bool hit=cache.get(rev,id,out);
        if(hit)++cache.hits;else ++cache.misses;
        HW_LCD(if((cache.hits+cache.misses)%6==0)board::Diagnostics.printf("GRID_LOOKUP hit=%u miss=%u bytes=%u\n",cache.hits,cache.misses,cache.data?24*N*2:0u);)
        return hit?TileResult::Ready:TileResult::Miss;
    }
    reap();
    if(job&&(job->stop||job->id!=id||job->revision!=rev)){cancel();return TileResult::Pending;}
    const auto fail=[](bool oom){
        finishRead();delete job;job=nullptr;
        if(oom){cache.clear();for(auto& e:recent)e={};}
        return oom?TileResult::Legacy:TileResult::Error;
    };
    if(!job){
        if(cache.get(rev,id,out))return TileResult::Ready;
        if(!out&&!cache.data)return TileResult::Error;
        job=new(std::nothrow) Job;
        if(!job)return fail(true);
        job->id=id;job->revision=rev;
        holding=board::power_begin_work();
        if(!holding||!inputLease.acquire(sdboard::service,sdboard::Scene::Local))return fail(false);
        const auto start=micros();
        {BusLock lock;input=card.open(photo_path(id));if(input)job->size=input.size();}
        job->readUs=micros()-start;
        if(job->size<64||job->size>2*1024*1024)return fail(false);
        job->bytes=static_cast<uint8_t*>(ps_malloc(job->size));
        if(!job->bytes)return fail(true);
        return TileResult::Pending;
    }
    if(!job->running){
        if(!inputLease.live())return fail(false);
        const size_t part=std::min<size_t>(8192,job->size-job->pos);
        const auto start=micros();size_t n;
        {BusLock lock;n=input.read(job->bytes+job->pos,part);}
        job->readUs+=micros()-start;
        if(n!=part)return fail(false);
        job->pos+=n;
        if(job->pos<job->size)return TileResult::Pending;
        {BusLock lock;input.close();}
        inputLease.reset();job->running=true;
        if(xTaskCreatePinnedToCore(worker,"grid",6144,job,1,nullptr,1-xPortGetCoreID())!=pdPASS)return fail(true);
        return TileResult::Pending;
    }
    if(!job->done.load())return TileResult::Pending;
    finishRead();
    if(job->oom)return fail(true);
    const bool valid=job->ok&&job->revision==revision();
    if(valid){
        if(out)memcpy(out,job->pixels,N*2);
        if(cache.reserve(rev))cache.put(rev,id,job->pixels);
    }
    HW_LCD(board::Diagnostics.printf("GRID id=%u pre=%u ok=%u div=%u read_us=%u decode_us=%u sample_us=%u cache=%u hit=%u miss=%u\n",
        unsigned(id),unsigned(!out),unsigned(valid),unsigned(job->divisor),unsigned(job->readUs),unsigned(job->decodeUs),unsigned(job->sampleUs),cache.data?24*N*2:0u,cache.hits,cache.misses);)
    delete job;job=nullptr;
    return valid?TileResult::Ready:TileResult::Error;
}
void warm(uint32_t older,uint32_t newer){
    if(!cache.data||cache.revision!=revision())return;
    if(!planned){
        for(auto before:{older,newer})if(before)gallery_index.page(before,6,[](uint32_t id){candidates[count++]=id;});
        planned=true;
    }
    if(cursor<count&&step(candidates[cursor],nullptr,false)!=TileResult::Pending)++cursor;
}
}
