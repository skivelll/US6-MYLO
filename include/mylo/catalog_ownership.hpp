#pragma once
#include "medium_binding.hpp"
#include <cstdint>

// Store belongs to the independently authenticated hardware authority. A
// plain NVS mirror, an SD file or a guessed highest number is not a Store.
// Every capture consumes its number before the first FAT mutation. A lost
// CAS acknowledgement blocks this allocation instance; do not retry blindly.
namespace mylo::catalog_ownership {
struct Stamp {
    medium::Id source{};
    medium::Digest medium{};
    uint64_t epoch=0;
    unsigned highwater=0;
    bool valid()const{return source!=mylo::medium::Id{}&&medium!=mylo::medium::Digest{}&&epoch&&highwater<=999999;}
    bool operator==(const Stamp& b)const{
        return source==b.source&&medium==b.medium&&epoch==b.epoch&&highwater==b.highwater;
    }
};
template<class Store> class Allocator {
    Store& store;
    Stamp observed{};
    bool admitted=false;
public:
    explicit Allocator(Store& s):store(s){}
    bool load(const mylo::medium::Id& source,const mylo::medium::Digest& cid){
        admitted=false;Stamp now;
        if(!store.read(now)||!now.valid()||now.source!=source||now.medium!=cid)return false;
        observed=now;admitted=true;return true;
    }
    bool reserve(unsigned highest,unsigned& id){
        id=0;if(!admitted)return false;
        admitted=false;Stamp prior;
        if(!store.read(prior)||!(prior==observed)||highest>prior.highwater||
           prior.highwater>=999999||prior.epoch==UINT64_MAX)return false;
        Stamp next=prior;++next.highwater;++next.epoch;
        if(!store.cas(prior,next))return false;
        Stamp check;
        if(!store.read(check)||!(check==next))return false;
        observed=check;admitted=true;id=next.highwater;return true;
    }
    bool ready()const{return admitted;}
    const Stamp& stamp()const{return observed;}
};
} // namespace mylo::catalog_ownership