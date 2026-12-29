#pragma once
#include "photo_delete_ordinary.hpp"
#include "sd_diskio.h"
#include "sd_ordinary_gate.hpp"
#include <memory>
#include <new>

// Optional actual Arduino SDK bridge to the ordinary backend. This header
// belongs only in a separately authorized test/integration build with the
// exact patched SDK. Hooks supplies the sole board UI/storage task and the
// existing shared LCD/SD BusLock around each real SDK call. No power changes,
// no direct SPI ownership by a separate host, no default qualifying Hooks.
namespace mylo::ordinary_delete {
template<class Hooks,bool allowExternalWrite=true,bool requireWritePermit=false> class SdkDriver {
    Hooks& hooks;
    Observation known{};
    mylo_sd_ordinary::Cid raw{};
    unsigned drive=UINT32_MAX;
    bool stopped=false;
    static uint8_t mode(Lease l){
        using Mode=mylo_sd_ordinary::Mode;
        switch(l){
        case Lease::Internal:return uint8_t(Mode::Internal);
        case Lease::ExternalRead:return uint8_t(Mode::ExternalRead);
        case Lease::ExternalWrite:return uint8_t(Mode::ExternalWrite);
        default:return uint8_t(Mode::Dead);
        }
    }
    bool checkFile(unsigned d,medium::Id& id){
        const std::string path=std::string(1,char('0'+d))+":/MYLO.ID";
        // IDF FAT FIL reserves a full 4096-byte sector cache even for this
        // small identity file. Keep it off the Arduino task's 8192-byte stack.
        auto file=std::unique_ptr<FIL>(new(std::nothrow) FIL{});
        UINT got=0;std::array<uint8_t,32> bytes{};
        if(!file||f_open(file.get(),path.c_str(),FA_READ)!=FR_OK)return false;
        // Exact canonical identity; no guessed filesystem serial/capacity.
        if(f_size(file.get())!=bytes.size()||f_read(file.get(),bytes.data(),bytes.size(),&got)!=FR_OK||got!=bytes.size()){
            // Do not close an uncertain stale descriptor; driver is retired.
            return false;
        }
        if(f_close(file.get())!=FR_OK)return false;
        id={};
        const auto digit=[](uint8_t c){return c>='0'&&c<='9'?int(c-'0'):c>='a'&&c<='f'?int(c-'a'+10):-1;};
        for(size_t i=0;i<id.size();++i){
            const auto a=digit(bytes[i*2]),b=digit(bytes[i*2+1]);if(a<0||b<0)return false;id[i]=uint8_t(a*16+b);
        }
        return id!=medium::Id{};
    }
    bool hashCid(const mylo_sd_ordinary::Cid& cid,medium::Digest& out){
        std::array<uint8_t,24> data{'M','Y','L','O','C','I','D','1'};
        std::copy(cid.begin(),cid.end(),data.begin()+8);out={};
        return mbedtls_sha256_ret(data.data(),data.size(),out.data(),0)==0&&out!=medium::Digest{};
    }
public:
    explicit SdkDriver(Hooks& h):hooks(h){}
    bool onWorker()const{return hooks.onWorker();}
    bool ordinaryQualified()const{return !stopped&&onWorker()&&hooks.ordinaryAcceptance();}
    bool factoryAllowed()const{return ordinaryQualified()&&hooks.sacrificialFactoryAcceptance();}
    medium::Id freshId(){medium::Id id{};if(ordinaryQualified())esp_fill_random(id.data(),id.size());return id;}
    template<class Check> bool observeChecked(unsigned d,Observation& out,Check check){
        out={};
        if(!ordinaryQualified()||d>9||(drive!=UINT32_MAX&&drive!=d))return false;
        drive=d;
        Observation now;mylo_sd_ordinary::Cid cid{},after{};uint64_t gen=0,next=0;
        const bool ok=hooks.withBus([&]{
            if(!sd_ordinary_probe_begin(BYTE(d))||!sd_ordinary_probe_id(BYTE(d),cid.data(),&gen)||
               !checkFile(d,now.source)||!check(d,now.source)||!sd_ordinary_probe_id(BYTE(d),after.data(),&next)||
               cid!=after||gen!=next||!sd_ordinary_probe_end(BYTE(d)))return false;
            return true;
        });
        if(!ok||!hashCid(cid,now.cid)){revoke();return false;}
        now.drive=d;now.generation=gen;
        if(!now.valid()||(known.valid()&&!(known==now))){revoke();return false;}
        known=now;raw=cid;out=now;return true;
    }
    bool observe(unsigned d,Observation& out){return observeChecked(d,out,[](unsigned,const medium::Id&){return true;});}
    bool sameMedium(const Observation& expected){
        // Driver's cached generation is cheap; per-sector CMD10 checks in the
        // actual SDK and every acquire/release verify the raw observed CID.
        return ordinaryQualified()&&known.valid()&&expected==known&&
            sd_ordinary_check(BYTE(drive),raw.data(),known.generation);
    }
    bool acquire(const Observation& expected,Lease l){
        if constexpr(!allowExternalWrite)if(l==Lease::ExternalWrite)return false;
        if constexpr(requireWritePermit)if(l==Lease::ExternalWrite&&!hooks.internalWritesAllowed()){revoke();return false;}
        return sameMedium(expected)&&hooks.withBus([&]{return sd_ordinary_acquire(BYTE(drive),raw.data(),known.generation,mode(l));});
    }
    bool held(const Observation& expected,Lease l){
        return sameMedium(expected)&&sd_ordinary_held(BYTE(drive),raw.data(),known.generation,mode(l));
    }
    template<class Fn> bool one(const Observation& expected,bool write,Fn fn){
        if constexpr(requireWritePermit)if(write&&!hooks.internalWritesAllowed()){revoke();return false;}
        if(!held(expected,Lease::Internal))return false;
        return hooks.withBus([&]{
            if(!sd_ordinary_one(BYTE(drive),raw.data(),known.generation,true,write))return false;
            fn();
            // Dirty/failed FAT calls handled by typed FatFs port; SDK error
            // already poisons lower driver so no stale close/sync may follow.
            return sd_ordinary_one(BYTE(drive),raw.data(),known.generation,false,false);
        });
    }
    bool readyStatus(const Observation& expected){
        return held(expected,Lease::Internal)&&hooks.withBus([&]{return sd_ordinary_ready(BYTE(drive),raw.data(),known.generation);});
    }
    bool release(const Observation& expected,Lease l){
        return held(expected,l)&&hooks.withBus([&]{return sd_ordinary_release(BYTE(drive),raw.data(),known.generation,mode(l));});
    }
    void revoke(){stopped=true;if(drive<=9)sd_ordinary_revoke(BYTE(drive));}
    void yield(){hooks.yield();}
};
}
