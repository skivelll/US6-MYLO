#pragma once
#include "ordinary_journal.hpp"
#include "capture_write.hpp"
#include "photo_delete_preflight.hpp"

// Cold boot never creates a product registration. A separate, explicitly
// approved provisioning operation must supply the independently verified
// restored raw image/logical catalogue hashes and exact observed source/CID.
namespace mylo::product_sd {
using ordinary_delete::JournalRecord;
struct Grant {
    medium::Id source{};
    medium::Digest cid{},restoredImage{},catalogueManifest{};
    unsigned initialHighwater=0;
    bool valid()const {
        return source!=medium::Id{}&&cid!=medium::Digest{}&&
            restoredImage!=medium::Digest{}&&catalogueManifest!=medium::Digest{}&&initialHighwater<=999999;
    }
    bool operator==(const Grant& x)const{
        return source==x.source&&cid==x.cid&&restoredImage==x.restoredImage&&
            catalogueManifest==x.catalogueManifest&&initialHighwater==x.initialHighwater;
    }
};
using GrantBytes=std::array<uint8_t,124>;
inline uint32_t crc(const GrantBytes& b){
    uint32_t c=0xffffffffu;
    for(size_t i=0;i<b.size()-4;++i){c^=b[i];for(unsigned j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320u:0);}
    return ~c;
}
inline GrantBytes encode(const Grant& g){
    GrantBytes b{'P','G','R','1'};size_t i=4;
    auto copy=[&](const auto& a){for(auto x:a)b[i++]=x;};
    auto put=[&](uint32_t v){for(unsigned n=0;n<4;++n){b[i++]=uint8_t(v);v>>=8;}};
    copy(g.source);copy(g.cid);copy(g.restoredImage);copy(g.catalogueManifest);put(g.initialHighwater);put(crc(b));
    return b;
}
inline bool decode(const GrantBytes& b,Grant& out){
    Grant g;size_t i=4;
    auto copy=[&](auto& a){for(auto& x:a)x=b[i++];};
    copy(g.source);copy(g.cid);copy(g.restoredImage);copy(g.catalogueManifest);
    for(unsigned n=0;n<4;++n)g.initialHighwater|=unsigned(b[i++])<<(8*n);
    if(!g.valid()||encode(g)!=b)return false;
    out=g;return true;
}
struct Probe {
    medium::Id id{};
    medium::Digest cid{};
    uint64_t generation=0;
    bool privateRoot=false,complete=false;
    unsigned highest=0;
};
inline bool matches(const Grant& g,const JournalRecord& j,const Probe& p){
    return g.valid()&&j.valid()&&!j.factory&&p.generation&&p.privateRoot&&p.complete&&
        p.id==g.source&&p.cid==g.cid&&j.stamp.source==g.source&&j.stamp.medium==g.cid&&
        j.stamp.highwater>=g.initialHighwater&&p.highest<=j.stamp.highwater&&
        j.stamp.epoch==1u+uint64_t(j.stamp.highwater-g.initialHighwater);
}
inline bool admit(const Grant& g,const JournalRecord& j,const Probe& p,size_t free,size_t total){
    return matches(g,j,p)&&free>=352&&free<=total&&total>=384;
}
struct ReadName {bool ok=false;unsigned highest=0;};
inline ReadName readOnlyName(const std::string& name,const std::string& alias,const std::string& parent,bool dir){
    if(name.empty()||shot::residue(name)||shot::residue(alias))return {};
    for(const auto& n:{name,alias}){
        const auto folded=delete_preflight::fold(n);
        if(folded=="ARMTEST.TXT"||folded=="USEDTEST.TXT"||folded=="MYLO.ID.NEW")return {};
        if(folded==".MYLO"&&(parent!="/"||name!=".MYLO"||!dir))return {};
    }
    return {true,std::max(reserved_number(name),reserved_number(alias))};
}
}


