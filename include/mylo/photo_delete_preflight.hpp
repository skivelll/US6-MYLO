#pragma once
#include "mylo/photo_mutations.hpp"
#include "mylo/photo_reservation.hpp"
#include "mylo/album_name.hpp"
#include "mylo/capture_write.hpp"
#include <string_view>

namespace mylo::delete_preflight {
using mutations::Action;
using mutations::Code;
using mutations::Fact;
using mutations::Group;
using mutations::Role;
using mutations::Original;
using mutations::Edit;
using mutations::Meta;
using mutations::OriginalDate;
using mutations::EditDate;
using mutations::Count;
using mutations::Phase;
using std::string;
using std::string_view;

inline bool hex(const string& s,size_t n){
    return revision::valid_hex(s,n)&&s.find_first_not_of('0')!=string::npos;
}
inline std::array<string,Count> names(unsigned n){
    if(!n||n>999999)return {};
    char b[12];std::snprintf(b,sizeof b,"MYLO_%06u",n);
    const string base=b,original=base+".JPG",edit=base+"_EDIT_0001.JPG";
    return {original,edit,base+".M02",original+".date",edit+".date"};
}
struct Entry {
    string name,alias;
    uint64_t size=0;
    bool regular=false;
};
enum class Lookup { Missing, Present, Error };
// A verified, pinned read port must provide a complete enumeration, valid
// FatFs error distinctions, fresh source checks, and checked streaming SHA.
// This code is only an inventory/proof helper; it grants no write lease.
struct Result {
    unsigned number=0;
    string source;
    std::array<string,Count> paths;
    Group facts{};
    std::pair<unsigned,unsigned> count(Action a)const{
        unsigned jpegs=0,sidecars=0;
        if(a==Action::Put||(a==Action::DeleteEdit&&!facts[Edit]))return {};
        for(int i=0;i<Count;++i)if(facts[i]&&(a==Action::DeletePhoto||(i!=Original&&i!=OriginalDate))){
            if(i==Original||i==Edit)++jpegs;else ++sidecars;
        }
        return {jpegs,sidecars};
    }
};
inline string fold(string value){
    for(auto& c:value)if(c>='a'&&c<='z')c=char(c-'a'+'A');
    return value;
}
inline bool valid_fact(const Fact& f,uint64_t limit){
    return f?f.size>0&&f.size<=limit&&hex(f.sha,64):f.size==0&&f.sha.empty();
}
inline uint64_t limit(unsigned i){
    return i==Original||i==Edit?16u*1024u*1024u:i==Meta?1024u:10u;
}

// The firmware produces this exact compact v1 record (CaptureWrite::copy,
// revision::Transaction::save or Core::stage); recognize only a canonical
// source/number/hash binding and its bounded supported recipe. Unknown or
// noncanonical historical records remain readable by gallery, not deletable.
class RecipeReader {
    string_view s;
public:
    explicit RecipeReader(string_view bytes):s(bytes){}
    bool take(string_view text){
        if(s.substr(0,text.size())!=text)return false;
        s.remove_prefix(text.size());return true;
    }
    bool number(int& n,int low,int high){
        const bool negative=take("-");
        if(s.empty()||s[0]<'0'||s[0]>'9')return false;
        const auto first=s[0];unsigned used=0;
        n=0;
        while(!s.empty()&&s[0]>='0'&&s[0]<='9'){
            if(++used>8)return false;
            n=n*10+(s[0]-'0');s.remove_prefix(1);
        }
        if((used>1&&first=='0')||(negative&&!n))return false;
        if(negative)n=-n;
        return n>=low&&n<=high;
    }
    bool recipe(){
        if(take("null"))return s.empty();
        if(!take("{\"bands\":")||(!take("true")&&!take("false")))return false;
        int filter,turns,shakal,stamp;
        if(!take(",\"filter\":")||!number(filter,0,9)||
           !take(",\"turns\":")||!number(turns,0,3)||
           !take(",\"shakal\":")||!number(shakal,0,3)||
           !take(",\"stamp\":")||!number(stamp,0,20991231))return false;
        if(stamp&&!mylo::valid_date({stamp/10000,stamp/100%100,stamp%100}))return false;
        if(filter>=6){
            int v;if(!take(",\"base\":")||!number(v,0,5)||!take(",\"p\":["))return false;
            for(int i=0;i<4;++i){if(i&&!take(","))return false;if(!number(v,-100,100))return false;}
            if(!take("]"))return false;
        }
        return take("}")&&s.empty();
    }
};
inline bool metadata(const string& text,const string& card,unsigned number,const Group& facts){
    if(!hex(card,32)||!number||number>999999||!facts[Original]||!facts[Edit]||text.size()>1024)return false;
    const string prefix="{\"version\":1,\"source_id\":\""+card+"\",\"number\":"+std::to_string(number)+
        ",\"original_sha256\":\""+facts[Original].sha+"\",\"edit_sha256\":\""+facts[Edit].sha+"\",\"recipe\":";
    if(text.compare(0,prefix.size(),prefix)||text.size()<=prefix.size()||text.back()!='}')return false;
    return RecipeReader(string_view(text).substr(prefix.size(),text.size()-prefix.size()-1)).recipe();
}
inline bool date_text(const string& text){
    if(text.size()!=10||text[4]!='-'||text[7]!='-')return false;
    int y=0,m=0,d=0;
    for(unsigned i=0;i<text.size();++i){
        if(i==4||i==7)continue;
        const auto c=text[i];if(c<'0'||c>'9')return false;
        auto& n=i<4?y:i<7?m:d;n=n*10+(c-'0');
    }
    return mylo::valid_date({y,m,d});
}

// Reader is read-only by API: no mkdir, create, rename, unlink, journal
// writes or provisioning. The caller must serialize ALL album I/O externally.
// pin() checks the qualified mount at each transition; Reader must hold it
// throughout each bounded directory/file read, not only at the return.
template<class Reader> Code observe(Reader& reader,const string& card,unsigned number,Result& out){
    out={};
    if(!hex(card,32)||!number||number>999999)return Code::Invalid;
    const auto same=[&](){
        string src;
        return reader.pin()&&reader.text(revision::identity,32,src)&&reader.pin()&&src==card;
    };
    if(!same())return Code::WrongCard;
    Result result;result.number=number;result.source=card;
    const auto known=names(number);
    std::array<string,Count> folded;
    for(int i=0;i<Count;++i){
        result.paths[i]=string(revision::directory)+known[i];folded[i]=fold(known[i]);
    }
    const auto base=known[Original].substr(0,11);
    std::array<bool,Count> seen{};
    std::array<uint64_t,Count> sizes{};
    Code error=Code::Ok;unsigned visited=0;
    const bool listed=reader.list([&](const Entry& e){
        if(!reader.pin()){error=Code::WrongCard;return false;}
        if(++visited>65536){error=Code::Recovery;return false;}
        const auto n=fold(e.name),alias=fold(e.alias);
        if(shot::residue(n)||shot::residue(alias)){error=Code::Recovery;return false;}
        const bool own=n.compare(0,base.size(),base)==0;
        // Case-folded or alternate aliases may not act as a second path to
        // one of the selected roles, regardless of the LFN visible on host.
        for(int i=0;i<Count;++i)if(!alias.empty()&&alias==folded[i]&&e.name!=known[i]){
            error=Code::Conflict;return false;
        }
        if(!own){
            if(reserved_number(n)&&(!e.regular||!parse_album_name(n))){
                error=Code::Recovery;return false;
            }
            return true;
        }
        for(int i=0;i<Count;++i)if(n==folded[i]){
            if(e.name!=known[i]||seen[i]||!e.regular||!e.size||e.size>limit(i)){
                error=Code::Conflict;return false;
            }
            seen[i]=true;sizes[i]=e.size;return true;
        }
        error=Code::Conflict;return false;
    });
    if(!reader.pin())return Code::WrongCard;
    if(error!=Code::Ok)return error;
    if(!listed)return Code::Io;
    // Enumerated absence alone does not prove absence on FAT. Independently
    // stat each of the five canonical paths; distinguish missing from I/O.
    for(int i=0;i<Count;++i){
        if(!reader.pin())return Code::WrongCard;
        auto& fact=result.facts[i];
        const auto found=reader.fact(result.paths[i],limit(i),fact);
        if(!reader.pin())return Code::WrongCard;
        if(found==Lookup::Error)return Code::Io;
        if((found==Lookup::Present)!=seen[i]||fact.size!=sizes[i]||
           !valid_fact(fact,limit(i))||bool(fact)!=seen[i])return Code::Stale;
    }
    if(!same())return Code::WrongCard;
    out=std::move(result);return Code::Ok;
}

template<class Reader> Code scan(Reader& reader,const string& card,unsigned number,Result& out){
    out={};Result result;
    const auto observed=observe(reader,card,number,result);
    if(observed!=Code::Ok)return observed;
    const auto& g=result.facts;
    if(!g[Original])return g!=Group{}?Code::Conflict:Code::NotFound;
    if(bool(g[Edit])!=bool(g[Meta])||(!g[Edit]&&g[EditDate]))return Code::Conflict;
    for(unsigned i:{unsigned(Meta),unsigned(OriginalDate),unsigned(EditDate)})if(g[i]){
        string text;
        if(!reader.pin())return Code::WrongCard;
        const bool read=reader.text(result.paths[i],limit(i),text);
        if(!reader.pin())return Code::WrongCard;
        if(!read)return Code::Io;
        if(text.size()!=g[i].size||reader.hash(text)!=g[i].sha)return Code::Conflict;
        if(i==Meta?!metadata(text,card,number,g):!date_text(text))return Code::Conflict;
    }
    string final;
    if(!reader.pin()||!reader.text(revision::identity,32,final)||!reader.pin()||final!=card)return Code::WrongCard;
    out=std::move(result);return Code::Ok;
}

struct RecoveryTree {
    Group live{},backup{},stage{};
    string scratch_owner;
    bool foreign_private=false;
};
// Independent delete-only proof consumed by a future Worker::proven port.
// Caller must authenticate the Record and obtain each role by exact,
// private path mapping under a qualified lease. This returns no permission.
// PUT proof is separate from deletion: authenticated journal ownership +
// exact original preimage + private staging, not general album write access.
inline bool provePut(const mutations::detail::Record& r,const RecoveryTree& t){
    if(!r.seq||!r.number||r.number>999999||!hex(r.source,32)||!hex(r.mount,32)||
       !hex(r.id,32)||!hex(r.digest,64)||r.action!=Action::Put||!r.before[Original]||
       !r.after[Edit]||r.before[Original]!=r.after[Original]||
       r.before[OriginalDate]!=r.after[OriginalDate]||r.after[EditDate]||
       bool(r.before[Edit])!=bool(r.before[Meta])||(!r.before[Edit]&&r.before[EditDate])||
       t.foreign_private||(!t.scratch_owner.empty()&&t.scratch_owner!=r.id)||
       ((t.backup!=Group{}||t.stage!=Group{})&&t.scratch_owner!=r.id))return false;
    if(r.phase==Phase::Receiving&&r.after[Meta])return false;
    if(r.phase!=Phase::Receiving&&r.phase!=Phase::Aborted&&!r.after[Meta])return false;
    for(int i=0;i<Count;++i){
        const auto& a=r.before[i];const auto& b=r.after[i];const auto& live=t.live[i];
        const auto& bak=t.backup[i];const auto& tmp=t.stage[i];
        if(!valid_fact(a,limit(i))||!valid_fact(b,limit(i))||!valid_fact(live,limit(i))||
           !valid_fact(bak,limit(i))||!valid_fact(tmp,limit(i)))return false;
        if(bak&&(bak!=a||a==b))return false;
        if(tmp&&i!=Edit&&i!=Meta)return false;
        if(tmp&&r.phase==Phase::Receiving&&i==Edit&&tmp.size>b.size)return false;
        if(tmp&&r.phase!=Phase::Receiving&&tmp!=b)return false;
        if(i==Original||i==OriginalDate){if(live!=a||bak||tmp)return false;continue;}
        switch(r.phase){
        case Phase::Receiving:case Phase::Ready:
            // Partial owned staging can be cleaned after a cut; the published
            // catalogue must still be exactly the preimage.
            if(live!=a||bak)return false;
            break;
        case Phase::Applying:
            if(a==b){if(live!=a||bak||tmp)return false;break;}
            if(bak){if(live&&(live!=b||tmp))return false;}
            else if(live!=a&&(a||live!=b||tmp))return false;
            break;
        case Phase::Committed:if(live!=b||tmp)return false;break;
        case Phase::Done:if(live!=b||bak||tmp)return false;break;
        case Phase::Aborted:if(live!=a||bak||tmp)return false;break;
        default:return false;
        }
    }
    return true;
}
inline bool prove(const mutations::detail::Record& r,const RecoveryTree& t){
    if(r.action==Action::Put)return provePut(r,t);
    if(!r.seq||!r.number||r.number>999999||!hex(r.source,32)||!hex(r.mount,32)||
       !hex(r.id,32)||!hex(r.digest,64)||!r.before[Original]||
       (r.action!=Action::DeleteEdit&&r.action!=Action::DeletePhoto)||
       t.foreign_private||t.stage!=Group{}||
       (!t.scratch_owner.empty()&&t.scratch_owner!=r.id)||
       (t.backup!=Group{}&&t.scratch_owner!=r.id))return false;
    if(bool(r.before[Edit])!=bool(r.before[Meta])||(!r.before[Edit]&&r.before[EditDate]))return false;
    Group expected{};
    if(r.action==Action::DeleteEdit){
        if(!r.before[Edit])return false;
        expected[Original]=r.before[Original];expected[OriginalDate]=r.before[OriginalDate];
    }
    if(expected!=r.after)return false;
    for(int i=0;i<Count;++i){
        const auto& a=r.before[i];const auto& b=r.after[i];const auto& live=t.live[i];const auto& bak=t.backup[i];
        if(!valid_fact(a,limit(i))||!valid_fact(b,limit(i))||
           !valid_fact(live,limit(i))||!valid_fact(bak,limit(i)))return false;
        if(bak&&(bak!=a||a==b))return false;
        switch(r.phase){
        case Phase::Applying:
            // Each preimage must be present exactly once and untouched roles
            // cannot be shadowed. A missing or alien preimage is ambiguous.
            if(a==b){if(live!=a||bak)return false;}
            else if(bak){if(live)return false;}
            else if(live!=a)return false;
            break;
        case Phase::Committed:if(live!=b)return false;break;
        case Phase::Done:if(live!=b||bak)return false;break;
        case Phase::Aborted:if(live!=a||bak)return false;break;
        default:return false;
        }
    }
    return true;
}
}

