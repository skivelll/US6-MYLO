#pragma once
#include "photo_delete_ordinary_sdk.hpp"
#include "mylo/hwtest_enrollment.hpp"
#include "hwtest_fixture.hpp"
#include <esp_partition.h>
#include <memory>
#include <new>
#if defined(ESP_PLATFORM)
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

// Physical-test lane only, isolated from the product. SDK for this lane
// must suppress stock initArduino NVS auto-erase. No flash layout change.
namespace mylo::hwtest {
namespace ord=ordinary_delete;
using mylo::revision::hex;
inline constexpr const char* armed="/ARMTEST.TXT";
inline constexpr const char* used="/USEDTEST.TXT";
struct TestNv {
    static constexpr bool poisonOnError=true;
private:
    inline static bool permitWrites=!MYLO_ORDINARY_REGISTERED_PROFILE;
public:
    static bool writesAllowed(){return permitWrites;}
    static void freezeBootWrites(){permitWrites=false;}
    // Called only at the end of checked setup, never from a wire command.
    static void enableOrdinaryOperations(){permitWrites=true;}
    static constexpr const char* partition="nvs";
    static constexpr const char* ns="mylo_sd_tst";
    static bool layout(){
        auto* p=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_DATA_NVS,partition);
        return p&&p->address==0x9000&&p->size==0x5000;
    }
    static esp_err_t open(nvs_open_mode_t mode,nvs_handle_t* h){
        return layout()&&(mode==NVS_READONLY||writesAllowed())?nvs_open_from_partition(partition,ns,mode,h):ESP_FAIL;
    }
    static esp_err_t stats(nvs_stats_t* s){return layout()?nvs_get_stats(partition,s):ESP_FAIL;}
    static Headroom headroom(){nvs_stats_t s{};return stats(&s)==ESP_OK?Headroom{s.free_entries,s.total_entries}:Headroom{};}
    static NamespaceState state(){
        nvs_stats_t s{};if(stats(&s)!=ESP_OK||s.free_entries>s.total_entries||!s.total_entries)return NamespaceState::Error;
        nvs_handle_t n{};
        const auto rc=open(NVS_READONLY,&n);
        if(rc==ESP_OK){nvs_close(n);return NamespaceState::Present;}
        return rc==ESP_ERR_NVS_NOT_FOUND?NamespaceState::Absent:NamespaceState::Error;
    }
    static bool registeredGenesis(const ord::Observation& o){
        if(!o.valid()||hex(o.source.data(),o.source.size())!=source||writesAllowed())return false;
        nvs_handle_t h{};
        if(open(NVS_READONLY,&h)!=ESP_OK)return false;
        struct Close{nvs_handle_t h;~Close(){nvs_close(h);}} close{h};
        const auto read=[&](const char* key,auto& out){
            size_t n=out.size();
            return nvs_get_blob(h,key,out.data(),&n)==ESP_OK&&n==out.size();
        };
        ord::JournalRecord r;ord::JournalBytes b{};
        if(!read("ord_authority",b)||!ord::decode(b,r)||r.factory||
           r.stamp.source!=o.source||r.stamp.medium!=o.cid||r.stamp.epoch!=1||
           r.stamp.highwater!=highwater||r.witness.serial!=2)return false;
        for(auto key:{"c0","p0","p1"}){
            size_t n=0;if(nvs_get_blob(h,key,nullptr,&n)!=ESP_ERR_NVS_NOT_FOUND)return false;
        }
        medium::recovery::Frame f;f.key.source=o.source;f.key.medium=o.cid;
        auto exact=[&](unsigned serial,const char* key,const medium::Digest& sealed){
            f.serial=serial;
            const auto expected=medium::recovery::encode(f);
            medium::recovery::Bytes got{};medium::Digest sha{};
            return read(key,got)&&got==expected&&
                mbedtls_sha256_ret(got.data(),got.size(),sha.data(),0)==0&&sha==sealed;
        };
        return exact(1,"c1",r.witness.prior)&&exact(2,"c2",r.witness.head);
    }
    static bool arm(const ord::Observation& o){
#if MYLO_ORDINARY_REGISTERED_PROFILE
        (void)o;return false;
#else
        if(!o.valid()||hex(o.source.data(),o.source.size())!=source||
           state()!=NamespaceState::Absent||!canEnroll(headroom()))return false;
        ord::JournalRecord r;r.factory=true;r.stamp.source=o.source;r.stamp.medium=o.cid;
        r.stamp.highwater=highwater;r.stamp.epoch=1;
        const auto bytes=ord::encode(r);
        nvs_handle_t h{};
        // Only this explicit one-time operation may create the test namespace.
        // No nvs_flash_init/erase, no namespace/key deletion, no fallback.
        if(open(NVS_READWRITE,&h)!=ESP_OK)return false;
        const bool ok=nvs_set_blob(h,"ord_authority",bytes.data(),bytes.size())==ESP_OK&&nvs_commit(h)==ESP_OK;
        nvs_close(h);ord::NvsRecord<TestNv> record;ord::JournalBytes got{};
        return ok&&record.read(got)&&got==bytes;
#endif
    }
};

inline std::string path(unsigned drive,const std::string& p){return std::string(1,char('0'+drive))+":"+p;}
// Used only under SDK Probe mode or an internal lease. Stop on any FAT error;
// do not attempt to close uncertain/stale descriptors after transport failure.
template<class Consume> bool readExact(unsigned d,const std::string& name,size_t count,Consume consume){
    // A real FIL contains the largest configured FAT sector cache (4096 B),
    // regardless of the actual 512-byte SD sectors. Allocate both bounded
    // buffers BEFORE opening any descriptor; allocation failure is read-only.
    constexpr size_t block=1024;
    if(!count)return false;
    auto f=std::unique_ptr<FIL>(new(std::nothrow) FIL{});
    if(!f)return false;
    auto data=std::unique_ptr<uint8_t[]>(new(std::nothrow) uint8_t[block]);
    if(!data)return false;
    const auto p=path(d,name);
    if(f_open(f.get(),p.c_str(),FA_READ)!=FR_OK||f_size(f.get())!=count)return false;
    size_t sinceYield=0;
    while(count){const UINT n=UINT(std::min<size_t>(count,block));UINT got=0;
        if(f_read(f.get(),data.get(),n,&got)!=FR_OK||got!=n||!consume(data.get(),got))return false;
        count-=n;sinceYield+=n;
        // Keep the sole owner and BusLock while allowing other RTOS tasks
        // one tick every 4 KiB of this potentially long read-only hash pass.
        // No driver timeout/CRC/ownership check is relaxed.
        if(count&&sinceYield>=4096){sinceYield=0;
#if defined(ESP_PLATFORM)
            vTaskDelay(1);
#endif
        }
    }
    return f_close(f.get())==FR_OK;
}
inline bool markerMatches(unsigned d,bool virgin){
    std::string value;
    const auto p=virgin?armed:used;
    FILINFO check{};
    if(f_stat(path(d,virgin?used:armed).c_str(),&check)!=FR_NO_FILE)return false;
    return readExact(d,p,sizeof(marker)-1,[&](const uint8_t* b,size_t n){value.append(reinterpret_cast<const char*>(b),n);return true;})&&value==marker;
}
inline bool hashMatches(unsigned d,const std::string& p,const FileSpec& spec){
    mbedtls_sha256_context ctx;mbedtls_sha256_init(&ctx);medium::Digest result{};
    const bool ok=mbedtls_sha256_starts_ret(&ctx,0)==0&&
        readExact(d,p,spec.size,[&](const uint8_t* ptr,size_t n){return mbedtls_sha256_update_ret(&ctx,ptr,n)==0;})&&
        mbedtls_sha256_finish_ret(&ctx,result.data())==0;
    mbedtls_sha256_free(&ctx);return ok&&hex(result.data(),result.size())==spec.digest;
}
struct DirSpec {const char* name;bool dir;size_t size;bool optional=false;};
template<size_t N> bool exactDirectory(unsigned d,const char* folder,const std::array<DirSpec,N>& expected){
    FF_DIR dir{};if(f_opendir(&dir,path(d,folder).c_str())!=FR_OK)return false;
    std::array<bool,N> seen{};
    // Only the exact fixture tree is accepted; bounded even for a wrong SD.
    bool end=false;
    for(size_t n=0;n<N+4;++n){
        FILINFO info{};if(f_readdir(&dir,&info)!=FR_OK)return false;
        if(!info.fname[0]){end=true;break;}
        const std::string name=info.fname,alias=delete_preflight::fold(info.altname);
        const bool folderEntry=bool(info.fattrib&AM_DIR);
        if(folderEntry&&(name=="."||name==".."))continue;
        bool found=false;
        for(size_t i=0;i<N;++i){
            if(name==expected[i].name){
                if(seen[i]||folderEntry!=expected[i].dir||(!folderEntry&&info.fsize!=expected[i].size))return false;
                seen[i]=found=true;
            }else if(!alias.empty()&&alias==delete_preflight::fold(expected[i].name))return false;
        }
        if(!found)return false;
    }
    if(!end||f_closedir(&dir)!=FR_OK)return false;
    for(size_t i=0;i<N;++i)if(!seen[i]&&!expected[i].optional)return false;
    return true;
}
inline bool fixtureTree(unsigned d,bool virgin,bool requireFull=false){
    const bool full=virgin||requireFull;
    const std::array<DirSpec,5> root={{
        {"DCIM",true,0},{".MYLO",true,0},{"MYLO.ID",false,sizeof(source)-1},
        {virgin?"ARMTEST.TXT":"USEDTEST.TXT",false,sizeof(marker)-1},{"System Volume Information",true,0,true}}};
    const std::array<DirSpec,1> dcim={{{"100MYLO",true,0}}};
    const std::array<DirSpec,0> empty{};
    std::array<DirSpec,album.size()> photos{};
    for(size_t i=0;i<album.size();++i)
        photos[i]={album[i].name,false,album[i].size,!full&&std::string_view(album[i].name)!="KEEP.TXT"};
    if(!exactDirectory(d,"/",root)||!exactDirectory(d,"/DCIM",dcim)||
       (full&&!exactDirectory(d,"/.MYLO",empty))||!exactDirectory(d,"/DCIM/100MYLO",photos))return false;
    // After any ordinary interruption, live roles may have moved to the
    // CP01-owned private scratch. Admit ONLY the remaining exact synthetic
    // subset. Core independently verifies the private tree and recovery.
    // Unknown/corrupted live files on even the same physical card are denied.
    for(auto& spec:album){
        const std::string p=std::string("/DCIM/100MYLO/")+spec.name;
        FILINFO info{};
        const auto rc=f_stat(path(d,p).c_str(),&info);
        if(!full&&std::string_view(spec.name)!="KEEP.TXT"&&rc==FR_NO_FILE)continue;
        if(rc!=FR_OK||(info.fattrib&AM_DIR)||info.fsize!=spec.size||!hashMatches(d,p,spec))return false;
    }
    return markerMatches(d,virgin);
}

template<class Driver,class Authority,class Services> class Boot {
    Driver& driver;Authority& authority;Services& services;const unsigned drive;
    ord::Observation obs{};
public:
    Boot(Driver& d,Authority& a,Services& s,unsigned n):driver(d),authority(a),services(s),drive(n){}
    NamespaceState namespaceState(){return TestNv::state();}
    Headroom headroom(){return TestNv::headroom();}
    bool probe(bool virgin){
        return driver.observeChecked(drive,obs,[&](unsigned d,const medium::Id& id){
            return hex(id.data(),id.size())==source&&
                fixtureTree(d,virgin);
        });
    }
    bool probeRegistered(){
        return driver.observeChecked(drive,obs,[&](unsigned d,const medium::Id& id){
            return hex(id.data(),id.size())==source&&fixtureTree(d,false,true);
        });
    }
    bool registeredGenesis(){
        // NVS accesses must never occur inside observeChecked's BusLock.
        return driver.sameMedium(obs)&&TestNv::registeredGenesis(obs)&&driver.sameMedium(obs);
    }
    void block(){services.detach();driver.revoke();}
    bool consumeMarker(){
#if MYLO_ORDINARY_REGISTERED_PROFILE
        return false;
#else
        // Sole bounded non-photo mutation during explicit factory. Same CID,
        // checked rename + CTRL_SYNC + ready/status + exact readback.
        if(!driver.acquire(obs,ord::Lease::Internal))return false;
        bool renamed=false;
        if(!driver.one(obs,true,[&]{
            renamed=markerMatches(drive,true)&&f_rename(path(drive,armed).c_str(),path(drive,used).c_str())==FR_OK&&
                disk_ioctl(BYTE(drive),CTRL_SYNC,nullptr)==RES_OK;
        })||!renamed||!driver.readyStatus(obs)){driver.revoke();return false;}
        bool verified=false;
        if(!driver.one(obs,false,[&]{verified=markerMatches(drive,false);})||!verified||
           !driver.release(obs,ord::Lease::Internal)){driver.revoke();return false;}
        return true;
#endif
    }
    bool arm(){return driver.sameMedium(obs)&&TestNv::arm(obs);}
    bool provision(){
#if MYLO_ORDINARY_REGISTERED_PROFILE
        return false;
#else
        delete_board::MountEvidence e;
        if(!authority.prepareFactory(drive,e))return false;
        delete_storage::esp32::FatFs<Authority,TestNv> port(authority,BYTE(drive));
        delete_storage::Storage<decltype(port)> store(port,e.card,e.catalogueEpoch);
        return store.provision()&&authority.finishFactory();
#endif
    }
    bool admit(){return services.beginManaged(drive);}
};
}
