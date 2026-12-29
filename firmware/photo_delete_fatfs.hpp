#pragma once
#include "mylo/photo_delete_storage.hpp"
#include <ff.h>
#include <diskio.h>
#include <nvs.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <mbedtls/sha256.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>
#include <JPEGDEC.h>

// Real ESP32 primitives behind a mandatory board-specific authority. This
// header defines no board instance and is intentionally not wired to pc_session.
// DELIBERATE: no all-NVS witness, no inferred virgin state, no automatic mount
// or formatting. No unqualified application may provide an Authority.
//
// Authority::enter() must reserve the volume, including shared catalogue
// writers/readers, with a specific card, mount and durable catalogue epoch.
// one() owns all underlying FAT I/O until completion, including every sector
// write inside a single f_* call. It may never run on an unpinned card. A sampled
// CID before/after is NOT sufficient. poison() invalidates the mount and safely
// invalidates handles without flushing to another card. Authority remains the
// sole owner even while the SPI bus is released for NVS, hash or yield.
// durableBarrier() is mandatory; CTRL_SYNC by itself is not a durability proof.
namespace mylo::delete_storage::esp32 {
static_assert(FF_USE_LFN&&std::is_same<TCHAR,char>::value,"SD deletion requires visible FAT long and short ASCII names");

struct DefaultJournalNvs {
    static constexpr bool poisonOnError=false;
    static esp_err_t open(nvs_open_mode_t mode,nvs_handle_t* n){return nvs_open("mylo_mut",mode,n);}
    static esp_err_t stats(nvs_stats_t* s){return nvs_get_stats(nullptr,s);}
};
template<class Authority,class JournalNvs=DefaultJournalNvs> class FatFs {
    Authority& authority;
    const BYTE drive;
    vol::MediumId owned{};
    uint64_t generation=0;
    bool held=false,invalid=false;
    static constexpr unsigned block=4096;

    bool ok(){return held&&!invalid&&authority.pinned(owned,generation);}
    string path(const string& s)const{
        return drive<=9&&!s.empty()&&s[0]=='/'?string(1,char('0'+drive))+":"+s:string{};
    }
    void poison(){
        if(held&&!invalid){invalid=true;authority.poison(owned,generation);}
    }
    template<class Fn> bool one(bool write,Fn fn){
        if(!ok())return false;
        bool called=false,repeated=false;
        const bool finished=authority.one(owned,generation,write,[&]{
            if(called){repeated=true;return;}
            called=true;fn();
        });
        if(!finished||!called||repeated||!ok()){poison();return false;}
        return true;
    }
    template<class Fn> bool fat(bool writes,FRESULT& rc,Fn fn){
        if(!one(writes,[&]{rc=fn();}))return false;
        // Never keep a mount after transport or stale driver/FAT identity
        // failure. Expected absence and ordinary logical errors are distinct.
        switch(rc){
        case FR_DISK_ERR: case FR_INT_ERR: case FR_NOT_READY: case FR_INVALID_OBJECT:
        case FR_INVALID_DRIVE: case FR_NOT_ENABLED:
            poison();return false;
        default:return true;
        }
    }
    bool barrier(const string& a,const string& b){
        DRESULT rc=RES_ERROR;
        if(!one(true,[&]{rc=disk_ioctl(drive,CTRL_SYNC,nullptr);})||rc!=RES_OK||
           !authority.durableBarrier(owned,generation,drive,a,b)||!ok()){
            poison();return false;
        }
        return true;
    }
    static bool isBackup(const string& s,unsigned* role=nullptr){
        const string prefix=string(priv)+"/B";
        if(s.size()!=prefix.size()+37||s.compare(0,prefix.size(),prefix)||
           s.compare(s.size()-4,4,".BIN"))return false;
        const char i=s[s.size()-5];
        if(i<'0'||i>='0'+mu::Count||
           s!=backup(s.substr(prefix.size(),32),unsigned(i-'0')))return false;
        if(role)*role=unsigned(i-'0');
        return true;
    }
    static bool isStage(const string& s,unsigned* role=nullptr){
        const string prefix=string(priv)+"/S";
        if(s.size()!=prefix.size()+37||s.compare(0,prefix.size(),prefix)||s.compare(s.size()-4,4,".BIN"))return false;
        const char i=s[s.size()-5];
        if((i!='0'+mu::Edit&&i!='0'+mu::Meta)||s!=stage(s.substr(prefix.size(),32),unsigned(i-'0')))return false;
        if(role)*role=unsigned(i-'0');return true;
    }
    static bool expectedLive(const string& s,unsigned role){
        const string p=revision::directory;
        const auto first=p.size()+5;
        if(role>=mu::Count||s.size()<first+6||s.compare(0,p.size(),p)||s.compare(p.size(),5,"MYLO_"))return false;
        unsigned n=0;
        for(unsigned i=0;i<6;++i){
            const auto c=s[first+i];if(c<'0'||c>'9')return false;
            n=n*10+unsigned(c-'0');
        }
        return n&&s==p+pf::names(n)[role];
    }
    pf::Lookup lookup(const string& f,uint64_t limit,uint64_t& size){
        size=0;FILINFO info{};FRESULT rc=FR_DISK_ERR;
        auto p=path(f);
        if(p.empty()||!fat(false,rc,[&]{return f_stat(p.c_str(),&info);}))return pf::Lookup::Error;
        if(rc==FR_NO_FILE)return pf::Lookup::Missing;
        if(rc!=FR_OK||(info.fattrib&AM_DIR)||!info.fsize||info.fsize>limit)return pf::Lookup::Error;
        size=info.fsize;return pf::Lookup::Present;
    }
    template<class Consumer> bool stream(const string& s,uint64_t size,Consumer consume){
        auto file=std::unique_ptr<FIL>(new(std::nothrow) FIL{});
        auto buf=std::unique_ptr<uint8_t[]>(new(std::nothrow) uint8_t[std::min<uint64_t>(size,block)]);
        auto p=path(s);FRESULT rc=FR_DISK_ERR;
        if(!size||!file||!buf||p.empty()||!fat(false,rc,[&]{return f_open(file.get(),p.c_str(),FA_READ);})||rc!=FR_OK)return false;
        bool good=f_size(file.get())==size;
        uint64_t remaining=size;
        while(good&&remaining){
            const UINT n=UINT(std::min<uint64_t>(remaining,block));UINT got=0;
            good=fat(false,rc,[&]{return f_read(file.get(),buf.get(),n,&got);})&&rc==FR_OK&&got==n&&
                 consume(buf.get(),got);
            if(good){remaining-=n;if(remaining)authority.yield();}
        }
        if(!ok()){poison();return false;} // A lost mount must not see f_close.
        const bool closed=fat(false,rc,[&]{return f_close(file.get());})&&rc==FR_OK;
        if(!closed)poison();
        return good&&closed;
    }
    bool range(const string& s,uint64_t limit,uint64_t offset,uint8_t* result,size_t n){
        uint64_t size=0;FRESULT rc=FR_DISK_ERR;
        if(!n||n>480||!result||lookup(s,limit,size)!=pf::Lookup::Present||offset>size||n>size-offset)return false;
        auto file=std::unique_ptr<FIL>(new(std::nothrow) FIL{});const auto p=path(s);
        if(!file||p.empty()||!fat(false,rc,[&]{return f_open(file.get(),p.c_str(),FA_READ);})||rc!=FR_OK)return false;
        UINT got=0;
        const bool good=f_size(file.get())==size&&fat(false,rc,[&]{return f_lseek(file.get(),FSIZE_t(offset));})&&rc==FR_OK&&
            f_tell(file.get())==offset&&fat(false,rc,[&]{return f_read(file.get(),result,UINT(n),&got);})&&rc==FR_OK&&got==n;
        if(!ok()){poison();return false;}
        const bool closed=fat(false,rc,[&]{return f_close(file.get());})&&rc==FR_OK;
        if(!closed)poison();return good&&closed;
    }
    struct JpegReader {
        FatFs& disk;FIL& file;uint64_t size;bool good=true;unsigned draws=0;int width=0,height=0;uint64_t pixels=0;
        static int32_t read(JPEGFILE* f,uint8_t* data,int32_t count){
            auto& j=*static_cast<JpegReader*>(f->fHandle);
            if(!j.good||!data||count<0||count>4096||f_tell(&j.file)>j.size){j.good=false;return 0;}
            const auto need=UINT(std::min<uint64_t>(unsigned(count),j.size-f_tell(&j.file)));
            FRESULT rc=FR_DISK_ERR;UINT got=0;
            if(!j.disk.ok()||(need&&(!j.disk.fat(false,rc,[&]{return f_read(&j.file,data,need,&got);})||rc!=FR_OK||got!=need))){j.good=false;return 0;}
            return int32_t(got);
        }
        static int32_t seek(JPEGFILE* f,int32_t pos){
            auto& j=*static_cast<JpegReader*>(f->fHandle);FRESULT rc=FR_DISK_ERR;
            if(!j.good||pos<0||uint64_t(pos)>j.size||!j.disk.fat(false,rc,[&]{return f_lseek(&j.file,FSIZE_t(pos));})||
               rc!=FR_OK||f_tell(&j.file)!=uint64_t(pos)){j.good=false;return 0;}
            return 1;
        }
        static int draw(JPEGDRAW* d){
            if(!d||!d->pUser||!d->pPixels)return 0;
            auto& j=*static_cast<JpegReader*>(d->pUser);
            if(!j.good||!j.disk.ok()||d->x<0||d->y<0||d->x>=j.width||d->y>=j.height||
               d->iWidthUsed<=0||d->iWidthUsed>d->iWidth||d->iHeight<=0||
               d->iWidthUsed>j.width-d->x||d->iHeight>j.height-d->y){j.good=false;return 0;}
            j.pixels+=uint64_t(d->iWidthUsed)*uint64_t(d->iHeight);
            if(j.pixels>uint64_t(j.width)*uint64_t(j.height)){j.good=false;return 0;}
            ++j.draws;if(j.draws%64==0)j.disk.authority.yield();return j.disk.ok()?1:0;
        }
    };
    template<class Bytes> Read get(const char* key,Bytes& bytes){
        bytes={};nvs_handle_t n{};
        if(!ok()||JournalNvs::open(NVS_READONLY,&n)!=ESP_OK){
            if constexpr(JournalNvs::poisonOnError)poison();
            return Read::Error;
        }
        size_t size=bytes.size();
        const auto rc=nvs_get_blob(n,key,bytes.data(),&size);
        nvs_close(n);
        if(!ok())return Read::Error;
        const auto result=rc==ESP_ERR_NVS_NOT_FOUND?Read::Missing:
            rc==ESP_OK&&size==bytes.size()?Read::Ok:Read::Error;
        if constexpr(JournalNvs::poisonOnError)if(result==Read::Error)poison();
        return result;
    }
    template<class Bytes> bool set(const char* key,const Bytes& bytes){
        nvs_handle_t n{};
        // Read-only namespace must already exist before any read-write open.
        // This is a fixed app-side namespace under externally serialized NVS ownership.
        if(!ok()||JournalNvs::open(NVS_READONLY,&n)!=ESP_OK){
            if constexpr(JournalNvs::poisonOnError)poison();
            return false;
        }
        nvs_close(n);
        if(!ok()||JournalNvs::open(NVS_READWRITE,&n)!=ESP_OK){
            if constexpr(JournalNvs::poisonOnError)poison();
            return false;
        }
        const bool wrote=ok()&&nvs_set_blob(n,key,bytes.data(),bytes.size())==ESP_OK&&
            ok()&&nvs_commit(n)==ESP_OK;
        nvs_close(n);
        Bytes check{};
        const bool good=wrote&&ok()&&get(key,check)==Read::Ok&&check==bytes;
        if constexpr(JournalNvs::poisonOnError)if(!good)poison();
        return good;
    }
    static const char* cp(unsigned i){return i==0?"c0":i==1?"c1":"c2";}
    static const char* mb(unsigned i){return i==0?"p0":"p1";}
public:
    static constexpr bool supportsPut=true;
    FatFs(Authority& a,BYTE pdrv):authority(a),drive(pdrv){}
    FatFs(const FatFs&)=delete;
    FatFs& operator=(const FatFs&)=delete;
    bool enter(const vol::MediumId& card,uint64_t epoch){
        if(held||invalid||drive>9||!card.valid()||!authority.qualified(card,epoch,drive)||
           !authority.enter(card,epoch,drive))return false;
        held=true;owned=card;generation=epoch;
        if(ok())return true;
        poison();leave();return false;
    }
    bool pinned(const vol::MediumId& card,uint64_t epoch){return card==owned&&epoch==generation&&ok();}
    void leave(){if(held){authority.leave(owned,generation);held=false;}}
    bool authorizeProvision(){return ok()&&authority.factoryAuthorized(owned,generation);}
    uint64_t clock(){const auto n=esp_timer_get_time();return n>=0?uint64_t(n)/1000000:UINT64_MAX;}
    Id newId(){Id a{};if(ok())esp_fill_random(a.data(),a.size());return a;}
    string digest(const uint8_t* in,size_t n){
        Digest d{};return mbedtls_sha256_ret(in,n,d.data(),0)==0?revision::hex(d.data(),d.size()):string{};
    }
    bool readWitness(mr::Witness& w){return ok()&&authority.readWitness(owned,w)&&ok();}
    bool cas(const mr::Witness& a,const mr::Witness& b){
        return ok()&&authority.cas(owned,a,b)&&ok();
    }
    bool readCP(unsigned i,mr::Bytes& b){return i<3&&get(cp(i),b)==Read::Ok;}
    Read readEmptyCP(unsigned i){mr::Bytes b{};return i<3?get(cp(i),b):Read::Error;}
    bool writeCP(unsigned i,const mr::Bytes& b){return i<3&&set(cp(i),b);}
    Read readMB(unsigned i,Blob& b){return i<2?get(mb(i),b):Read::Error;}
    bool writeMB(unsigned i,const Blob& b){return i<2&&set(mb(i),b);}
    bool freeSd(uint64_t& clusters,uint64_t& clusterBytes){
        clusters=clusterBytes=0;
        DWORD free=0;FATFS* fs=nullptr;FRESULT rc=FR_DISK_ERR;
        const auto p=path("/");
        return !p.empty()&&fat(false,rc,[&]{
            auto result=f_getfree(p.c_str(),&free,&fs);
            if(result==FR_OK&&fs){clusters=free;clusterBytes=uint64_t(fs->csize)*512;}
            return result;
        })&&rc==FR_OK&&clusterBytes>=512; // Qualified port is SD (512-byte sectors), not arbitrary FatFs block media.
    }
    bool room(uint64_t bytes){
        uint64_t avail=0,k=0;return freeSd(avail,k)&&avail>=(bytes/k+bool(bytes%k))+12;
    }
    bool reserved(const Record& r){
        uint64_t f=0,k=0;nvs_stats_t stats{};
        // Independent budget includes recovery reserve, NVS GC and a monotonic
        // filename allocation counter. Local free-space estimate is only a minimum.
        return freeSd(f,k)&&f>=16&&ok()&&JournalNvs::stats(&stats)==ESP_OK&&ok()&&
            authority.reserve(owned,generation,r,f,k,stats)&&ok();
    }
    template<class Consumer> bool list(const string& folder,Consumer consume){
        FF_DIR d{};FRESULT rc=FR_DISK_ERR;
        const auto p=path(folder);
        if(p.empty()||!fat(false,rc,[&]{return f_opendir(&d,p.c_str());})||rc!=FR_OK)return false;
        bool good=false;
        for(unsigned n=0;n<=65536;++n){
            FILINFO e{};
            if(!fat(false,rc,[&]{return f_readdir(&d,&e);})||rc!=FR_OK)break;
            if(!e.fname[0]){good=true;break;}
            if(!consume(pf::Entry{e.fname,e.altname,e.fsize,!(e.fattrib&AM_DIR)}))break;
            if(n%128==127)authority.yield();
        }
        if(!ok()){poison();return false;}
        const bool closed=fat(false,rc,[&]{return f_closedir(&d);})&&rc==FR_OK;
        if(!closed)poison();
        return good&&closed;
    }
    pf::Lookup fact(const string& s,uint64_t limit,mu::Fact& f){
        f={};uint64_t size=0;
        auto rc=lookup(s,limit,size);
        if(rc!=pf::Lookup::Present)return rc;
        mbedtls_sha256_context ctx;mbedtls_sha256_init(&ctx);
        Digest d{};
        const bool good=mbedtls_sha256_starts_ret(&ctx,0)==0&&
            stream(s,size,[&](const uint8_t* data,size_t n){return mbedtls_sha256_update_ret(&ctx,data,n)==0;})&&
            mbedtls_sha256_finish_ret(&ctx,d.data())==0;
        mbedtls_sha256_free(&ctx);
        if(!good||!ok()||d==Digest{})return pf::Lookup::Error;
        f={size,revision::hex(d.data(),d.size())};
        return pf::Lookup::Present;
    }
    bool text(const string& s,uint64_t limit,string& out){
        out={};uint64_t size=0;
        if(!limit||limit>1024||lookup(s,limit,size)!=pf::Lookup::Present)return false;
        string value;
        if(!stream(s,size,[&](const uint8_t* in,size_t n){value.append(reinterpret_cast<const char*>(in),n);return true;}))return false;
        out=std::move(value);return true;
    }
    bool writeSync(const string& s,const string& data){
        if((s!=slot(0)&&s!=slot(1))||data.size()!=640)return false;
        Record r;
        if(!r.decode(data)||r.encode()!=data||s!=slot(unsigned(r.seq&1))||
           r.source!=revision::hex(owned.source.data(),owned.source.size()))return false;
        const auto p=path(s);
        auto file=std::unique_ptr<FIL>(new(std::nothrow) FIL{});
        FRESULT rc=FR_DISK_ERR;UINT count=0;
        if(!file||p.empty())return false;
        if(!fat(true,rc,[&]{return f_open(file.get(),p.c_str(),FA_CREATE_ALWAYS|FA_WRITE);})||rc!=FR_OK||
           !fat(true,rc,[&]{return f_write(file.get(),data.data(),UINT(data.size()),&count);})||rc!=FR_OK||count!=data.size()||
           !fat(true,rc,[&]{return f_sync(file.get());})||rc!=FR_OK||
           !fat(true,rc,[&]{return f_close(file.get());})||rc!=FR_OK){
            // If dirty, f_close could retry a sync, so discard via poisoned mount instead.
            poison();return false;
        }
        string check;
        return barrier(priv,priv)&&text(s,640,check)&&check==data;
    }
    bool appendStage(const string& s,size_t offset,const string& data,uint64_t limit){
        unsigned role=0;uint64_t before=0;FRESULT rc=FR_DISK_ERR;UINT count=0;
        if(!isStage(s,&role)||!limit||limit>pf::limit(role)||data.empty()||data.size()>(role==mu::Edit?mu::PutChunkFast:1024u)||
           offset>limit||data.size()>limit-offset)return false;
        const auto found=lookup(s,limit,before);
        if((offset==0&&found!=pf::Lookup::Missing)||(offset!=0&&(found!=pf::Lookup::Present||before!=offset)))return false;
        const auto p=path(s);auto file=std::unique_ptr<FIL>(new(std::nothrow) FIL{});
        if(!file||p.empty())return false;
        if(!fat(true,rc,[&]{return f_open(file.get(),p.c_str(),BYTE(FA_WRITE|(offset?FA_OPEN_EXISTING:FA_CREATE_NEW)));})||rc!=FR_OK||
           f_size(file.get())!=offset||!fat(true,rc,[&]{return f_lseek(file.get(),FSIZE_t(offset));})||rc!=FR_OK||f_tell(file.get())!=offset||
           !fat(true,rc,[&]{return f_write(file.get(),data.data(),UINT(data.size()),&count);})||rc!=FR_OK||count!=data.size()||
           !fat(true,rc,[&]{return f_sync(file.get());})||rc!=FR_OK||
           !fat(true,rc,[&]{return f_close(file.get());})||rc!=FR_OK){poison();return false;}
        uint64_t after=0;
        return barrier(priv,priv)&&lookup(s,limit,after)==pf::Lookup::Present&&after==offset+data.size();
    }
    bool equalStage(const string& s,size_t offset,const string& data,uint64_t limit){
        unsigned role;uint8_t check[480];
        if(!isStage(s,&role)||role!=mu::Edit||limit>pf::limit(role)||data.empty()||data.size()>mu::PutChunkFast||
           offset>limit||data.size()>limit-offset)return false;
        // Duplicate checks remain bounded-memory and read-only; no larger stack allocation.
        for(size_t at=0;at<data.size();){
            const auto part=std::min(sizeof check,data.size()-at);
            if(!range(s,limit,offset+at,check,part)||std::memcmp(check,data.data()+at,part))return false;
            at+=part;
        }
        return true;
    }
    bool jpegStage(const string& s,uint64_t size){
        unsigned role;uint64_t exact=0;uint8_t first[2],last[2];
        if(!isStage(s,&role)||role!=mu::Edit||size<4||size>pf::limit(role)||
           lookup(s,size,exact)!=pf::Lookup::Present||exact!=size||
           !range(s,size,0,first,2)||!range(s,size,size-2,last,2)||
           first[0]!=255||first[1]!=216||last[0]!=255||last[1]!=217)return false;
        auto file=std::unique_ptr<FIL>(new(std::nothrow) FIL{});
        auto decoder=std::unique_ptr<JPEGDEC>(new(std::nothrow) JPEGDEC{});
        const auto p=path(s);FRESULT rc=FR_DISK_ERR;
        if(!file||!decoder||p.empty()||!fat(false,rc,[&]{return f_open(file.get(),p.c_str(),FA_READ);})||rc!=FR_OK)return false;
        JpegReader j{*this,*file,size};
        const bool opened=f_size(file.get())==size&&decoder->open(&j,int(size),nullptr,JpegReader::read,JpegReader::seek,JpegReader::draw);
        bool valid=false;
        if(opened){
            const auto w=decoder->getWidth(),h=decoder->getHeight(),o=decoder->getOrientation();
            if(w>0&&h>0&&w<=5120&&h<=5120&&uint64_t(w)*uint64_t(h)<=16000000&&(o==0||o==1)){
                j.width=w;j.height=h;decoder->setUserPointer(&j);decoder->setPixelType(RGB565_LITTLE_ENDIAN);
                valid=decoder->decode(0,0,0)&&decoder->getLastError()==JPEG_SUCCESS&&j.good&&j.draws&&j.pixels==uint64_t(w)*uint64_t(h);
            }
            decoder->close();
        }
        if(!ok()){poison();return false;}
        const bool closed=fat(false,rc,[&]{return f_close(file.get());})&&rc==FR_OK;
        if(!closed)poison();return valid&&closed&&ok();
    }
    bool renameSync(const string& from,const string& to){
        unsigned role=0;
        const bool outgoing=(isBackup(to,&role)||isStage(to,&role))&&expectedLive(from,role);
        const bool returning=!outgoing&&(isBackup(from,&role)||isStage(from,&role))&&expectedLive(to,role);
        if(!outgoing&&!returning)return false;
        uint64_t size=0,exists=0;FRESULT rc=FR_DISK_ERR;
        if(lookup(from,pf::limit(role),size)!=pf::Lookup::Present||lookup(to,pf::limit(role),exists)!=pf::Lookup::Missing)return false;
        if(!fat(true,rc,[&]{return f_rename(path(from).c_str(),path(to).c_str());})||rc!=FR_OK){poison();return false;}
        uint64_t now=0;
        return barrier(album,priv)&&lookup(from,pf::limit(role),exists)==pf::Lookup::Missing&&
            lookup(to,pf::limit(role),now)==pf::Lookup::Present&&now==size;
    }
    bool unlinkSync(const string& s){
        unsigned role=0;uint64_t size=0;FRESULT rc=FR_DISK_ERR;
        if((!isBackup(s,&role)&&!isStage(s,&role))||lookup(s,pf::limit(role),size)!=pf::Lookup::Present)return false;
        if(!fat(true,rc,[&]{return f_unlink(path(s).c_str());})||rc!=FR_OK){poison();return false;}
        return barrier(priv,priv)&&lookup(s,pf::limit(role),size)==pf::Lookup::Missing;
    }
};
} // namespace mylo::delete_storage::esp32