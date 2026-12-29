#pragma once
#include "mylo/photo_revision.hpp"
#include <array>
#include <utility>

// Storage contract: one Core per SD arbiter. All methods run under its exclusive
// mount-pinning lock. Reject MSC/busy readers in lock(). Authentication, owner
// session binding and randomId() entropy belong to the adapter. now = monotonic
// seconds. Rotate mount on detach; epoch counts durable external catalog writes.
// select binds number + operation namespace, rejects ambiguous names, unexpected
// scratch files and other operations. clean rejects legacy TXN/recovery debris.
// stat streams SHA-256, distinguishes absence from error. consistent validates
// original/sidecar links and duplicate EDITs. name returns actual bounded basename.
// Moves never overwrite. Mutating calls sync file AND directory before success.
// Slots are dedicated to this card, absent only on verified clean initialization.
// readSlot returns false on IO, empty only for a known unused slot. Validate slot
// lengths before allocation. No adapter callback may re-enter the core.
namespace mylo::mutations {
using std::string;
using revision::valid_hex;
enum Role { Original, Edit, Meta, OriginalDate, EditDate, Count };
constexpr int backup(int role){return Count+role;}
constexpr int staged(int role){return 2*Count+role;}
enum class Action : uint8_t { DeleteEdit, DeletePhoto, Put };
// Transport limits only; unchanged legacy 480-byte default and record format.
constexpr size_t PutChunkLegacy=480,PutChunkFast=3072;
enum class Code { Ok, Busy, NotFound, Conflict, WrongCard, Stale, Mismatch, Unknown,
                  Invalid, Forbidden, NoSpace, Offset, Expired, TooLate, Io, BadHash,
                  BadJpeg, BadRecipe, Recovery };
enum class Phase : uint8_t { Idle, Receiving, Ready, Applying, Committed, Done, Aborted };
struct Fact {
    uint64_t size=0;
    string sha;
    explicit operator bool()const{return !sha.empty();}
    bool operator==(const Fact& b)const{return size==b.size&&sha==b.sha;}
    bool operator!=(const Fact& b)const{return !(*this==b);}
};
using Group=std::array<Fact,Count>;
struct Inspection {
    Fact original,edit;
    string originalName,editName;
};
struct Key {
    unsigned number=0;
    string source,mount,original,revision;
};
struct Plan {
    string id,digest,token;
    unsigned jpegs=0,sidecars=0;
};
struct Status {
    Phase phase=Phase::Idle;
    uint64_t generation=0,jpegOffset=0,recipeOffset=0;
};

namespace detail {
inline void le(string& out,uint64_t x,unsigned n=8){
    for(unsigned i=0;i<n;++i){out.push_back(char(x&255));x>>=8;}
}
inline void field(string& out,const string& s){le(out,s.size(),4);out+=s;}
inline void rawHash(string& out,const string& sha){
    auto digit=[](char c){return c<='9'?c-'0':c-'a'+10;};
    for(size_t i=0;i<64;i+=2)out+=char(digit(sha[i])*16+digit(sha[i+1]));
}
inline void fact(string& out,const Fact& f){
    out+=char(bool(f));
    if(f){le(out,f.size);rawHash(out,f.sha);}
}
inline uint32_t crc(const string& s,size_t n){
    uint32_t v=~0u;
    for(size_t i=0;i<n;++i){
        v^=uint8_t(s[i]);
        for(int bit=0;bit<8;++bit)v=(v>>1)^((v&1)?0xedb88320u:0u);
    }
    return ~v;
}
struct Reader {
    const string& bytes;
    size_t pos=0;
    bool ok=true;
    uint64_t get(unsigned n=8){
        if(pos+n>bytes.size()){ok=false;return 0;}
        uint64_t v=0;
        for(unsigned i=0;i<n;++i)v|=uint64_t(uint8_t(bytes[pos++]))<<(8*i);
        return v;
    }
    string take(size_t n){
        if(pos+n>bytes.size()){ok=false;return {};}
        pos+=n;return bytes.substr(pos-n,n);
    }
    Fact readFact(){
        auto present=get(1);
        if(!present)return {};
        if(present!=1)ok=false;
        auto n=get();auto raw=take(32);
        return {n,revision::hex(reinterpret_cast<const uint8_t*>(raw.data()),raw.size())};
    }
};
struct Record {
    uint64_t seq=0,generation=0;
    Phase phase=Phase::Idle;
    Action action=Action::DeleteEdit;
    unsigned number=0;
    string source,mount,id,digest;
    Group before{},after{};
    string encode()const{
        string out="MUT2";
        le(out,seq);le(out,generation);le(out,unsigned(phase),1);le(out,unsigned(action),1);
        le(out,number,4);out+=source+mount+id+digest;
        for(auto& f:before)fact(out,f);
        for(auto& f:after)fact(out,f);
        le(out,out.size(),4);
        out.resize(636,0);le(out,crc(out,out.size()),4);
        return out;
    }
    bool decode(const string& s){
        if(s.size()!=640)return false;
        Reader r{s};
        if(r.take(4)!="MUT2")return false;
        seq=r.get();generation=r.get();phase=Phase(r.get(1));action=Action(r.get(1));
        number=unsigned(r.get(4));source=r.take(32);mount=r.take(32);id=r.take(32);digest=r.take(64);
        for(auto& f:before)f=r.readFact();
        for(auto& f:after)f=r.readFact();
        auto length=r.pos;
        if(!r.ok||r.get(4)!=length)return false;
        r.pos=636;
        if(r.get(4)!=crc(s,636)||!seq||!number||number>999999||
           !valid_hex(source,32)||!valid_hex(mount,32)||!valid_hex(id,32)||!valid_hex(digest,64)||
           phase<Phase::Receiving||phase>Phase::Aborted||action>Action::Put||!before[Original])return false;
        if(action==Action::DeletePhoto)return after==Group{};
        if(before[Original]!=after[Original]||before[OriginalDate]!=after[OriginalDate]||after[EditDate])return false;
        if(action==Action::DeleteEdit)return before[Edit]&&!after[Edit]&&!after[Meta];
        return after[Edit]&&(phase==Phase::Receiving||phase==Phase::Aborted||after[Meta]);
    }
};
inline bool terminal(Phase p){return p==Phase::Idle||p==Phase::Done||p==Phase::Aborted;}
} // detail

template<class Storage> class Core {
    using Record=detail::Record;
    using C=Code;
    Storage& fs;
    struct Guard {
        Storage& disk;
        bool held;
        explicit Guard(Storage& d):disk(d),held(d.lock()){}
        ~Guard(){if(held)disk.unlock();}
    };
    Record job;
    Key base;
    Plan ticket;
    Fact recipe;
    string settings;
    uint64_t last=0,offset=0;
    bool active=false, cancelled=false;
    static bool valid(const Fact& f){return f.size&&valid_hex(f.sha,64);}
    template<bool Verified=false> C load(Record& out){
        if(!valid_hex(fs.source,32)||!valid_hex(fs.mount,32))return C::WrongCard;
        if(!fs.clean())return C::Recovery;
        out={};
        unsigned used=0;
        for(unsigned i=0;i<2;++i){
            string bytes;
            if(!fs.readSlot(i,bytes))return C::Io;
            if(bytes.empty())continue;
            Record r;
            if(!r.decode(bytes)||(r.seq&1)!=i||r.source!=fs.source)return C::Recovery;
            if(used&&!(r.seq+1==out.seq||out.seq+1==r.seq))return C::Recovery;
            if(r.seq>out.seq)out=std::move(r);
            ++used;
        }
        if(used==1&&out.seq!=1)return C::Recovery;
        // Older slots may describe a finished operation on a prior mount.
        // Only the latest nonterminal record can authorize file mutations.
        if(!detail::terminal(out.phase)&&out.mount!=fs.mount){
            if constexpr(Verified){
                if(!fs.sameMedium(out.source,out.mount,fs.mount,out.id))return C::WrongCard;
            }else return C::WrongCard;
        }
        return C::Ok;
    }
    bool save(Record& r,Phase phase){
        if(r.seq==UINT64_MAX)return false;
        ++r.seq;r.phase=phase;
        auto bytes=r.encode();
        string check;
        return fs.writeSlot(r.seq&1,bytes)&&fs.readSlot(r.seq&1,check)&&bytes==check;
    }
    bool readGroup(Group& g,int start=0){
        for(int i=0;i<Count;++i){
            if(!fs.stat(start+i,g[i]))return false;
            if(g[i]?!valid(g[i]):g[i].size!=0)return false;
        }
        return true;
    }
    C snapshot(unsigned number,uint64_t generation,Key& key,Group& group){
        if(!number||number>999999)return C::Invalid;
        if(!fs.consistent())return C::Conflict;
        if(!readGroup(group))return C::Io;
        if(!group[Original])return C::NotFound;
        if(!group[Edit]&&(group[Meta]||group[EditDate]))return C::Conflict;
        string bytes;
        detail::le(bytes,1);detail::field(bytes,fs.source);detail::le(bytes,number);
        detail::le(bytes,generation);detail::le(bytes,fs.epoch);
        for(int i=0;i<Count;++i){
            const auto& f=group[i];bytes+=char(bool(f));
            if(f){
                auto name=fs.name(i);
                if(name.empty()||name.size()>64)return C::Conflict;
                detail::field(bytes,name);detail::le(bytes,f.size);detail::rawHash(bytes,f.sha);
            }
        }
        key={number,fs.source,fs.mount,group[Original].sha,fs.hash(bytes)};
        return valid_hex(key.revision,64)?C::Ok:C::Io;
    }
    // Preflight every role before rollback. A previous recovery may itself have
    // stopped between moving the new file aside and restoring the old one.
    bool finish(Record& r){
        const bool committed=r.phase==Phase::Committed;
        const bool upload=r.phase==Phase::Receiving||r.phase==Phase::Ready;
        Group live,old,tmp;
        if(!readGroup(live)||!readGroup(old,Count)||!readGroup(tmp,2*Count))return false;
        for(int i=0;i<Count;++i){
            const auto& a=r.before[i];const auto& b=r.after[i];
            if(old[i]&&(old[i]!=a||a==b||upload))return false;
            if(tmp[i]&&(r.action!=Action::Put||(i!=Edit&&i!=Meta)||committed||
                        (r.phase!=Phase::Receiving&&tmp[i]!=b)))return false;
            if(upload)continue; // Only the private, unpublished staging area is ours.
            if(committed){if(live[i]!=b)return false;continue;}
            if(old[i]){
                if(live[i]&&(live[i]!=b||tmp[i]))return false;
            }else if(live[i]!=a&&(a||live[i]!=b||tmp[i]))return false;
        }
        if(!committed&&!upload){
            for(int i=0;i<Count;++i){
                if(live[i]&&live[i]!=r.before[i]&&!fs.move(i,staged(i)))return false;
                if(old[i]&&!fs.move(backup(i),i))return false;
            }
            if(!readGroup(live)||live!=r.before)return false;
        }
        for(int i=0;i<Count;++i){
            Fact f;
            int slot=committed?backup(i):staged(i);
            if(!fs.stat(slot,f))return false;
            if(f&&!fs.drop(slot))return false;
        }
        return save(r,committed?Phase::Done:Phase::Aborted);
    }
    C cancel(){
        active=false;
        if(job.phase!=Phase::Receiving&&job.phase!=Phase::Ready){cancelled=true;return C::Ok;}
        return finish(job)?C::Ok:C::Recovery;
    }
    C check(const Plan& p){
        if(!active||p.id!=ticket.id)return C::Unknown;
        if(p.digest!=ticket.digest)return C::Mismatch;
        if(p.token!=ticket.token)return C::Forbidden;
        if(fs.source!=base.source||fs.mount!=base.mount)return C::WrongCard;
        Record disk;
        auto rc=load(disk);
        if(rc!=C::Ok)return rc;
        if(disk.seq!=job.seq||!fs.select(job.number,job.id))return C::Recovery;
        if(fs.now-last>=120)return cancel()==C::Ok?C::Expired:C::Recovery;
        return C::Ok;
    }
    C receipt(const Plan& p,Status& out){
        if(cancelled&&p.id==ticket.id&&base.source==fs.source&&base.mount==fs.mount){
            if(p.digest!=ticket.digest)return C::Mismatch;
            out={Phase::Aborted,job.generation,0,0};
            return C::Ok;
        }
        Record disk;auto rc=load(disk);
        if(rc!=C::Ok)return rc;
        if(!disk.seq||disk.id!=p.id)return C::Unknown;
        if(disk.digest!=p.digest)return C::Mismatch;
        out={disk.phase,disk.generation,0,0};
        return C::Ok;
    }
    C stage(){
        if(!fs.jpeg(staged(Edit)))return C::BadJpeg;
        if(recipe&&(!fs.recipe(settings)||fs.hash(settings)!=recipe.sha))return C::BadRecipe;
        string json="{\"version\":1,\"source_id\":\""+base.source+"\",\"number\":"+
            std::to_string(base.number)+",\"original_sha256\":\""+base.original+
            "\",\"edit_sha256\":\""+job.after[Edit].sha+"\",\"recipe\":"+
            (recipe?settings:"null")+"}";
        if(json.size()>1024)return C::BadRecipe;
        Fact meta{json.size(),fs.hash(json)},actual;
        if(!valid(meta)||!fs.append(staged(Meta),0,json)||!fs.stat(staged(Meta),actual)||
           actual!=meta)return C::Io;
        job.after[Meta]=meta;
        return C::Ok;
    }
    bool ready()const{return job.action!=Action::Put||bool(job.after[Meta]);}
    C apply(){
        Group tmp;
        if(!readGroup(tmp,Count)||tmp!=Group{})return C::Recovery;
        if(!readGroup(tmp,2*Count))return C::Io;
        for(int i=0;i<Count;++i){
            bool expected=job.action==Action::Put&&(i==Meta||i==Edit);
            if(tmp[i]!=(expected?job.after[i]:Fact{}))return C::BadHash;
        }
        // Identical roles need no replacement. Remove redundant staging before
        // publishing intent, so rollback never confuses identical versions.
        for(int i=0;i<Count;++i)
            if(tmp[i]&&job.before[i]==job.after[i]&&!fs.drop(staged(i)))return C::Io;
        active=false;
        if(!save(job,Phase::Applying))return C::Recovery;
        for(int i=0;i<Count;++i){
            if(job.before[i]==job.after[i])continue;
            if(job.before[i]&&!fs.move(i,backup(i)))return C::Recovery;
            if(job.after[i]&&!fs.move(staged(i),i))return C::Recovery;
        }
        Group live;
        if(!readGroup(live)||live!=job.after)return C::Recovery;
        ++job.generation;
        if(!save(job,Phase::Committed))return C::Recovery;
        return finish(job)?C::Ok:C::Recovery;
    }
public:
    explicit Core(Storage& disk):fs(disk){}
    Core(const Core&)=delete;
    Core& operator=(const Core&)=delete;

    // Call periodically even when no packets arrive. On detach discard only
    // volatile authority. The old medium must run recover() at its next mount.
    C poll(){
        Guard lock(fs);if(!lock.held)return C::Busy;
        if(!active)return C::Ok;
        if(fs.source!=base.source||fs.mount!=base.mount){
            active=false;
            return C::WrongCard;
        }
        return fs.now-last>=120?check(ticket):C::Ok;
    }
    // Call at mount before exposing the catalog. Never run against a live plan.
private:
    template<bool Verified> C recoverImpl(){
        Guard lock(fs);if(!lock.held||active)return C::Busy;
        Record r;auto rc=load<Verified>(r);
        if(rc!=C::Ok||detail::terminal(r.phase))return rc;
        if(!fs.select(r.number,r.id))return C::Recovery;
        return finish(r)?C::Ok:C::Recovery;
    }
public:
    C recover(){return recoverImpl<false>();}
    // Optional adapter hook for reboot: sameMedium must independently prove
    // the physical medium and prior operation under the pinned mount lock.
    // Never expose to clients. No proof means use recover() only.
    C recoverVerified(){return recoverImpl<true>();}
    C inspect(unsigned number,Key& out,Inspection* info=nullptr){
        Guard lock(fs);if(!lock.held)return C::Busy;
        Record r;auto rc=load(r);
        if(rc!=C::Ok)return rc;
        if(!detail::terminal(r.phase))return C::Busy;
        if(!number||number>999999)return C::Invalid;
        if(!fs.select(number,{}))return C::Recovery;
        Group g;rc=snapshot(number,r.generation,out,g);
        if(rc==C::Ok&&info)*info={g[Original],g[Edit],fs.name(Original),g[Edit]?fs.name(Edit):string{}};
        return rc;
    }
    C prepare(const Key& expected,Action action,const Fact& jpeg,const Fact& rec,Plan& out){
        Guard lock(fs);if(!lock.held||active)return C::Busy;
        Record prev;auto rc=load(prev);
        if(rc!=C::Ok)return rc;
        if(!detail::terminal(prev.phase)||prev.seq>UINT64_MAX-5||prev.generation==UINT64_MAX)
            return C::Recovery;
        if(expected.source!=fs.source||expected.mount!=fs.mount)return C::WrongCard;
        if(!expected.number||expected.number>999999||action>Action::Put)return C::Invalid;
        if(action==Action::Put){
            if(!valid(jpeg)||jpeg.size>16*1024*1024||
               (rec!=Fact{}&&(!valid(rec)||rec.size>1024)))return C::Invalid;
        }else if(jpeg!=Fact{}||rec!=Fact{})return C::Invalid;
        cancelled=false;job={};ticket={};offset=0;settings.clear();recipe=rec;
        job.source=fs.source;job.mount=fs.mount;job.number=expected.number;job.action=action;
        job.generation=prev.generation;job.seq=prev.seq;
        job.id=fs.randomId();ticket.id=job.id;ticket.token=fs.randomId();
        if(!valid_hex(job.id,32)||job.id==prev.id||!valid_hex(ticket.token,32)||
           ticket.token==job.id)return C::Io;
        if(!fs.select(job.number,job.id))return C::Recovery;
        {
            Group scratch;
            if(!readGroup(scratch,Count)||scratch!=Group{}||
               !readGroup(scratch,2*Count)||scratch!=Group{})return C::Recovery;
        }
        rc=snapshot(job.number,job.generation,base,job.before);
        if(rc!=C::Ok)return rc;
        if(expected.original!=base.original||expected.revision!=base.revision)return C::Stale;
        if(action==Action::DeleteEdit&&!job.before[Edit])return C::NotFound;
        if(!fs.room(jpeg.size+1024+2*640))return C::NoSpace;
        if(action!=Action::DeletePhoto){
            job.after[Original]=job.before[Original];job.after[OriginalDate]=job.before[OriginalDate];
            job.after[Edit]=jpeg;
        }
        for(int i=0;i<Count;++i){
            if(job.before[i]&&(action==Action::DeletePhoto||(i!=Original&&i!=OriginalDate))){
                if(i==Original||i==Edit)++ticket.jpegs;else ++ticket.sidecars;
            }
        }
        string bytes="MUT1"+base.source+base.mount+base.revision+job.id;
        bytes+=char(action);bytes+=char(ticket.jpegs);bytes+=char(ticket.sidecars);
        detail::fact(bytes,jpeg);detail::fact(bytes,rec);
        job.digest=ticket.digest=fs.hash(bytes);
        if(!valid_hex(job.digest,64))return C::Io;
        if(action==Action::Put&&!save(job,Phase::Receiving))return C::Recovery;
        active=true;last=fs.now;out=ticket;return C::Ok;
    }
    C chunk(const Plan& p,bool partRecipe,uint64_t pos,const string& data,size_t chunkLimit=PutChunkLegacy){
        Guard lock(fs);if(!lock.held)return C::Busy;
        auto rc=check(p);if(rc!=C::Ok)return rc;
        if(job.action!=Action::Put||data.empty()||(chunkLimit!=PutChunkLegacy&&chunkLimit!=PutChunkFast)||
           (partRecipe&&chunkLimit!=PutChunkLegacy)||data.size()>chunkLimit)return C::Invalid;
        auto& jpeg=job.after[Edit];
        uint64_t n=partRecipe?settings.size():offset;
        uint64_t limit=partRecipe?recipe.size:jpeg.size;
        if(pos>n||data.size()>limit-pos||(partRecipe&&offset!=jpeg.size))return C::Offset;
        if(pos<n){
            if(data.size()>n-pos)return C::Offset;
            bool same=partRecipe?settings.compare(size_t(pos),data.size(),data)==0:
                                  fs.equal(staged(Edit),size_t(pos),data);
            if(!same)return C::Offset;
        }else if(partRecipe)settings+=data;
        else {
            if(!fs.append(staged(Edit),size_t(pos),data))rc=C::Io;
            offset+=data.size();
            if(rc==C::Ok&&offset==jpeg.size){
                Fact actual;
                if(!fs.stat(staged(Edit),actual))rc=C::Io;
                else if(actual!=jpeg)rc=C::BadHash;
            }
        }
        if(rc==C::Ok&&!ready()&&offset==jpeg.size&&settings.size()==recipe.size){
            rc=stage();
            if(rc==C::Ok&&!save(job,Phase::Ready)){
                active=false; // Uncertain slot write. Reload both slots before cleanup.
                return C::Recovery;
            }
        }
        if(rc!=C::Ok)return cancel()==C::Ok?rc:C::Recovery;
        last=fs.now;
        return C::Ok;
    }
    C status(const string& source,const Plan& p,Status& out){
        Guard lock(fs);if(!lock.held)return C::Busy;
        if(fs.source!=source)return C::WrongCard;
        if(!active||p.id!=ticket.id)return receipt(p,out);
        auto rc=check(p);if(rc!=C::Ok)return rc;
        out={ready()?Phase::Ready:Phase::Receiving,job.generation,offset,settings.size()};
        return C::Ok;
    }
    C abort(const Plan& p){
        Guard lock(fs);if(!lock.held)return C::Busy;
        if(!active){
            Status s;auto rc=receipt(p,s);
            if(rc!=C::Ok)return rc;
            return s.phase==Phase::Aborted?C::Ok:C::TooLate;
        }
        auto rc=check(p);return rc==C::Ok?cancel():rc;
    }
    C commit(const Plan& p,bool confirmed){
        Guard lock(fs);if(!lock.held)return C::Busy;
        if(!confirmed)return C::Forbidden;
        if(!active||p.id!=ticket.id){
            Status s;auto rc=receipt(p,s);
            if(rc!=C::Ok)return rc;
            if(s.phase==Phase::Done)return C::Ok;
            return s.phase==Phase::Aborted?C::TooLate:C::Recovery;
        }
        auto rc=check(p);if(rc!=C::Ok)return rc;
        if(!ready())return C::Offset;
        Group current;Key key;
        rc=snapshot(job.number,job.generation,key,current);
        if(rc!=C::Ok)return rc;
        if(key.revision!=base.revision||current!=job.before)return C::Stale;
        return apply();
    }
};
} // namespace mylo::mutations
