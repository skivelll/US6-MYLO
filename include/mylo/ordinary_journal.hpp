#pragma once
#include "catalog_ownership.hpp"
#include "medium_recovery.hpp"
#include <array>

// Consumer-camera contract only: same MCU-NVS trust domain; no claim of
// resistance to coherent rollback of all MCU flash, or powered-on media swaps.
// Journal and FAT are physically distinct stores under ordinary power loss.
// The owner serializes all access; no create/erase on read/recovery.
namespace mylo::ordinary_delete {
namespace cat=catalog_ownership;
namespace rec=medium::recovery;
using JournalBytes=std::array<uint8_t,144>;
struct JournalRecord {
    cat::Stamp stamp{};
    rec::Witness witness{};
    bool factory=false;
    bool valid()const {
        if(!stamp.valid())return false;
        if(factory){
            return witness.serial==0?witness.head==medium::Digest{}&&witness.prior==medium::Digest{}:
                witness.serial==1&&witness.head!=medium::Digest{}&&witness.prior==medium::Digest{};
        }
        return witness.serial>=2&&witness.head!=medium::Digest{}&&witness.prior!=medium::Digest{}&&witness.head!=witness.prior;
    }
    bool operator==(const JournalRecord& x)const{return stamp==x.stamp&&witness==x.witness&&factory==x.factory;}
};
inline uint32_t journalCrc(const JournalBytes& b){
    uint32_t c=0xffffffffu;
    for(size_t i=0;i<b.size()-4;++i){
        c^=b[i];for(unsigned j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320u:0);
    }
    return ~c;
}
inline JournalBytes encode(const JournalRecord& r){
    JournalBytes b{'O','J','R','1',uint8_t(r.factory),0,0,0};
    size_t i=8;
    auto put=[&](uint64_t x,unsigned n){while(n--){b[i++]=uint8_t(x);x>>=8;}};
    auto append=[&](const auto& a){for(auto x:a)b[i++]=x;};
    append(r.stamp.source);append(r.stamp.medium);put(r.stamp.epoch,8);put(r.stamp.highwater,4);
    put(r.witness.serial,8);append(r.witness.head);append(r.witness.prior);put(journalCrc(b),4);
    return b;
}
inline bool decode(const JournalBytes& b,JournalRecord& out){
    JournalRecord r;
    size_t i=8;
    auto get=[&](unsigned n){uint64_t v=0;for(unsigned j=0;j<n;++j)v|=uint64_t(b[i++])<<(8*j);return v;};
    auto copy=[&](auto& a){for(auto& x:a)x=b[i++];};
    r.factory=b[4]==1;copy(r.stamp.source);copy(r.stamp.medium);r.stamp.epoch=get(8);r.stamp.highwater=unsigned(get(4));
    r.witness.serial=get(8);copy(r.witness.head);copy(r.witness.prior);
    if(!r.valid()||encode(r)!=b)return false;
    out=r;return true;
}
template<class Store> class Journal {
    Store& io;
    medium::Id source{};
    medium::Digest mediumId{};
    bool bound=false,failed=false;
    bool fault(){failed=true;bound=false;return false;}
    bool load(JournalRecord& r){
        JournalBytes b{};
        return io.read(b)&&decode(b,r);
    }
    bool update(const JournalRecord& next){
        if(!next.valid())return fault();
        auto bytes=encode(next);JournalRecord verify;
        if(!io.write(bytes)||!load(verify)||!(verify==next))return fault();
        return true;
    }
public:
    explicit Journal(Store& store):io(store){}
    Journal(const Journal&)=delete;Journal& operator=(const Journal&)=delete;
    bool bind(const medium::Id& id,const medium::Digest& cid,bool factory=false){
        if(failed||id==medium::Id{}||cid==medium::Digest{}||
           (bound&&(source!=id||mediumId!=cid)))return fault();
        JournalRecord current;
        if(!load(current)||current.stamp.source!=id||current.stamp.medium!=cid||
           current.factory!=factory||(factory&&current.witness.serial))return fault();
        source=id;mediumId=cid;bound=true;return true;
    }
    bool healthy()const{return bound&&!failed;}
    bool read(JournalRecord& r){
        if(!healthy()||!load(r)||r.stamp.source!=source||r.stamp.medium!=mediumId)return fault();
        return true;
    }
    bool cas(const rec::Witness& old,const rec::Witness& next){
        JournalRecord r;
        if(!read(r)||!(old==r.witness)||old.serial==UINT64_MAX||next.serial!=old.serial+1||
           next.prior!=old.head||next.head==medium::Digest{}||next.head==old.head)return fault();
        r.witness=next;
        if(r.factory&&next.serial==2)r.factory=false;
        return update(r);
    }
    bool cas(const cat::Stamp& old,const cat::Stamp& next){
        JournalRecord r;
        if(!read(r)||r.factory||!(old==r.stamp)||old.epoch==UINT64_MAX||old.highwater>=999999||
           next.source!=source||next.medium!=mediumId||next.epoch!=old.epoch+1||next.highwater!=old.highwater+1)return fault();
        r.stamp=next;return update(r);
    }
};
}
