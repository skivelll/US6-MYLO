#pragma once
#include "test.hpp"
#include <functional>
#include "../src/album_files.hpp"
#include "mylo/medium_recovery.hpp"
#include <vector>
#include <set>
#include <fstream>
#include <algorithm>
using namespace mylo::medium;
using namespace mylo::medium::recovery;
namespace mu=mylo::mutations;
using C=mu::Code;
using Files=std::array<string,3*mu::Count>;
static string hashOf(const string& s){
    return mylo::revision::digest_bytes(reinterpret_cast<const Byte*>(s.data()),s.size());
}
struct Cut {};
struct Medium {
    Digest cid{1};
    string slots[2];
    Files files{};
    string owner;
    bool foreign=false;
    bool operator==(const Medium& b)const{
        return cid==b.cid&&slots[0]==b.slots[0]&&slots[1]==b.slots[1]&&
            files==b.files&&owner==b.owner&&foreign==b.foreign;
    }
};
struct Nv {
    std::array<Blob,2> mb{};
    std::array<Bytes,3> keys{};
    bool operator==(const Nv& n)const{return mb==n.mb&&keys==n.keys;}
};
// Three independent failure domains. Only the oracle provides monotonic CAS.
// Copies below represent cold snapshots; a cut discards the whole worker.
struct Image {
    Medium sd;
    Nv nv;
    Witness oracle{};
    bool operator==(const Image& b)const{return sd==b.sd&&nv==b.nv&&oracle==b.oracle;}
};
struct Meter {
    size_t reads=0,cp=0,mb=0,mut=0,cas=0,tree=0;
    size_t writes()const{return cp+mb+mut+cas+tree;}
};
struct Rig {
    Image img{};
    Meter meter{};
    std::vector<string> events;
    unsigned cut=0;
    unsigned swapAt=0;
    bool noSpace=false,badRead=false,loseWitness=false,lostAck=false,substitute=false;
    std::function<bool(Rig&,const string&)> hook;
    std::function<bool()> pinned;
    std::function<bool(const string&)> validateJpeg,validateRecipe;
    uint64_t available=UINT64_MAX;
    bool point(const string& s){
        events.push_back(s);
        if(cut&&events.size()==cut)throw Cut{};
        return !hook||hook(*this,s);
    }
};
template<unsigned N=3> struct Disk {
    using W=Worker<Disk,N>;
    Rig& rig;
    Id current{};
    string source=string(32,'a'),mount;
    uint64_t epoch=0,now=0;
    bool locked=false,revoked=false;
    unsigned serial=0;
    string op;
    explicit Disk(Rig& h,Byte boot):rig(h){
        current[0]=boot;mount=mylo::revision::hex(current.data(),current.size());
    }
    Medium& sd(){return rig.img.sd;}
    Nv& nv(){return rig.img.nv;}
    W worker(){return W(*this,current);}
    bool lock(){if(locked||revoked||(rig.pinned&&!rig.pinned()))return false;locked=true;return true;}
    void unlock(){locked=false;}
    bool lease(const Digest& cid,const Id& id){
        return locked&&!revoked&&(!rig.pinned||rig.pinned())&&cid==sd().cid&&id==current;
    }
    bool virgin(){return nv()==Nv{}&&!sd().foreign&&sd().owner.empty();}
    bool reserved(const Record&){return !rig.noSpace;}
    bool sha(const Byte* data,size_t n,Digest& out){
        return journal_detail::unpack(mylo::revision::digest_bytes(data,n),out);
    }
    string hash(const string& s){return hashOf(s);}
    bool readWitness(Witness& w){
        if(rig.loseWitness)return false;
        w=rig.img.oracle;return true;
    }
    bool cas(const Witness& old,const Witness& next){
        CHECK(locked&&!revoked&&next.serial&&next.serial==old.serial+1);
        if(!(rig.img.oracle==old))return false;
        if(!rig.point("oracle.before"))return false;
        rig.img.oracle=next;++rig.meter.cas;if(!rig.point("oracle.after"))return false;

        if(rig.substitute||rig.swapAt==rig.meter.cas)sd().cid[1]++;
        return !rig.lostAck;
    }
    bool readCP(unsigned i,Bytes& b){b=nv().keys.at(i);return !rig.badRead;}
    bool writeCP(unsigned i,const Bytes& b){
        CHECK(locked&&!revoked&&i<N);
        if(!rig.point("cp.before"))return false;
        nv().keys[i]=b;++rig.meter.cp;if(!rig.point("cp.after"))return false;
        return true;
    }
    Read read(unsigned i,Blob& b){
        if(rig.badRead)return Read::Error;
        b=nv().mb.at(i);return b==Blob{}?Read::Missing:Read::Ok;
    }
    bool write(unsigned i,const Blob& b){
        CHECK(locked&&!revoked);
        string tag=i?"bind":"release";
        if(!rig.point(tag+".before"))return false;
        nv().mb.at(i)=b;++rig.meter.mb;if(!rig.point(tag+".after"))return false;
        return true;
    }
    bool readSlot(unsigned i,string& s){
        CHECK(i<2);++rig.meter.reads;s=sd().slots[i];return !rig.badRead;
    }
    bool publish(unsigned i,const string& bytes){
        Record r;CHECK(locked&&!revoked&&r.decode(bytes)&&i==(r.seq&1));
        auto tag="mut"+std::to_string(int(r.phase));
        if(!rig.point(tag+".before"))return false;
        sd().slots[i]=bytes;++rig.meter.mut;if(!rig.point(tag+".after"))return false;
        return true;
    }
    bool provision(){
        Id id{};id.fill(0xaa);CHECK(lock());
        const bool ok=worker().provision(sd().cid,id,true);unlock();return ok;
    }
    bool clean(){Binding k;return !sd().foreign&&worker().inspect(k);}
    bool sameMedium(const string& src,const string& old,const string& fresh,const string& id){
        Binding k;
        return src==source&&old!=fresh&&fresh==mount&&worker().inspect(k)&&
            k.valid()&&mylo::revision::hex(k.operation.data(),16)==id&&mylo::revision::hex(k.originMount.data(),16)==old;
    }
    bool writeSlot(unsigned i,const string& s){
        Record r;CHECK(r.decode(s)&&i==(r.seq&1));return worker().append(s);
    }
    string randomId(){return hash(mount+std::to_string(++serial)).substr(0,32);}
    bool consistent(){return !sd().foreign;}
    bool select(unsigned number,const string& id){
        op=id;return number==31&&!sd().foreign;
    }
    bool room(uint64_t n){return n<=rig.available;} // Independent check for CP01 reservation.
    bool stat(int i,mu::Fact& f){
        const auto& s=sd().files.at(i);f=s.empty()?mu::Fact{}:mu::Fact{s.size(),hash(s)};return true;
    }
    // Independent preflight before sealing any pending step. Never treat
    // a filename alone as evidence that a private byte stream belongs to us.
    bool proven(const Record& r){
        if(sd().foreign)return false;
        for(int i=0;i<mu::Count;++i){
            mu::Fact live,bak,tmp;
            stat(i,live);stat(mu::backup(i),bak);stat(mu::staged(i),tmp);
            const auto& a=r.before[i];const auto& b=r.after[i];
            if((bak||tmp)&&(!r.seq||sd().owner!=r.id))return false;
            if(tmp&&(r.action!=A::Put||(i!=mu::Edit&&i!=mu::Meta)))return false;
            if(tmp&&r.phase!=P::Receiving&&tmp!=b)return false;
            if(bak&&(bak!=a||a==b))return false;
            switch(r.phase){
            case P::Idle: if(tmp||bak)return false;break;
            case P::Done: if(live!=b||tmp||bak)return false;break;
            case P::Aborted: if(live!=a||tmp||bak)return false;break;
            case P::Ready:case P::Receiving:if(live!=a||bak)return false;break;
            case P::Committed:if(live!=b||tmp)return false;break;
            case P::Applying:
                if(bak){if(live&&(live!=b||tmp))return false;}
                else if(live!=a&&(a||live!=b||tmp))return false;
                break;
            }
        }
        return true;
    }
    string name(int i){return std::to_string(i);}
    bool move(int i,int j){
        auto& f=sd().files;
        CHECK(locked&&!revoked&&!f.at(i).empty()&&f.at(j).empty());
        if(!rig.point("move.before"))return false;
        sd().owner=op;f[i].swap(f[j]);++rig.meter.tree;return rig.point("move.after");
    }
    bool drop(int i){
        CHECK(locked&&!revoked&&i>=mu::Count&&sd().owner==op);
        if(!rig.point("drop.before"))return false;
        sd().files.at(i).clear();++rig.meter.tree;return rig.point("drop.after");
    }
    bool append(int i,size_t pos,const string& s){
        CHECK(locked&&!revoked&&i>=2*mu::Count&&sd().files.at(i).size()==pos);
        if(!rig.point("stage.before"))return false;
        sd().owner=op;sd().files[i]+=s;++rig.meter.tree;return rig.point("stage.after");
    }
    bool equal(int i,size_t pos,const string& b){return sd().files.at(i).substr(pos,b.size())==b;}
    bool jpeg(int i){return rig.validateJpeg?rig.validateJpeg(sd().files.at(i)):sd().files.at(i)=="jpg";}
    bool recipe(const string& s){return rig.validateRecipe&&rig.validateRecipe(s);}
    State seen=State::Ambiguous;
    State boot(){
        CHECK(lock());auto result=worker().reconcile(seen);unlock();
        if(result!=State::Sealed)return result;
        mu::Core<Disk> core(*this);
        if(core.recoverVerified()!=C::Ok)return State::Ambiguous;
        CHECK(lock());bool ok=worker().retire();unlock();
        return ok?State::Sealed:State::Ambiguous;
    }
};

struct Scenario{const char* name;A action;bool existing,cancel;};
static const Scenario cases[]={
    {"first",A::Put,false,false},{"replace",A::Put,true,false},
    {"delete_edit",A::DeleteEdit,true,false},{"delete_photo",A::DeletePhoto,true,false},
    {"cancel",A::Put,true,true}
};
template<unsigned N> static Rig seed(bool existing){
    Rig r;Disk<N> d(r,1);
    auto& f=d.sd().files;f[mu::Original]="raw";f[mu::OriginalDate]="date";
    if(existing){f[mu::Edit]="old";f[mu::Meta]="info";f[mu::EditDate]="stamp";}
    CHECK(d.provision());r.meter={};r.events.clear();return r;
}
template<unsigned N> static bool run(Rig& r,const Scenario& s,Byte mount=2){
    Disk<N> d(r,mount);mu::Core<Disk<N>> core(d);
    mu::Key key;mu::Plan plan;
    if(core.inspect(31,key)!=C::Ok||
       core.prepare(key,s.action,s.action==A::Put?mu::Fact{3,hashOf("jpg")}:mu::Fact{},{},plan)!=C::Ok)return false;
    if(s.action==A::Put){
        if(core.chunk(plan,false,0,"j")!=C::Ok||core.chunk(plan,false,1,"pg")!=C::Ok)return false;
    }
    if((s.cancel?core.abort(plan):core.commit(plan,true))!=C::Ok)return false;
    CHECK(d.lock());bool released=d.worker().retire();d.unlock();return released;
}
template<unsigned N> static Rig interrupt(const Rig& start,const Scenario& s,unsigned cut){
    Rig r=start;r.events.clear();r.cut=cut;
    try{run<N>(r,s);CHECK(false);}catch(Cut&){}
    r.cut=0;r.events.clear();r.meter={};return r;
}
inline bool durableCommit(const Image& r,const Image& before){
    uint64_t base=0;
    for(const auto& raw:before.sd.slots){
        Record rec;if(rec.decode(raw))base=std::max(base,rec.seq);
    }
    for(const auto& raw:r.sd.slots){
        Record rec;
        if(rec.decode(raw)&&rec.seq>base&&(rec.phase==P::Committed||rec.phase==P::Done))return true;
    }
    return false;
}
template<unsigned N> static State checkRestart(Rig& r,const Image& before,const Files& goal,Byte mount){
    const auto old=r.img;Disk<N> disk(r,mount);
    auto status=disk.boot();
    if(status!=State::Sealed){
        CHECK(r.img==old);
        CHECK(r.img.sd.files==before.sd.files);
        CHECK(status==State::OrphanedBound||N==2);
    }else{
        CHECK(r.img.sd.files==(durableCommit(old,before)?goal:before.sd.files));
        if(!r.img.sd.files[mu::Original].empty())
            CHECK(hashOf(r.img.sd.files[mu::Original])==hashOf(before.sd.files[mu::Original]));
        const auto& w=r.img.oracle;Frame f;
        CHECK(decode(r.img.nv.keys[w.serial%N],f)&&f.serial==w.serial);
        CHECK(f.step==Step::Sealed&&!(f.ledger&1)&&mu::detail::terminal(f.phase));
        for(unsigned i=0;i<2;++i){
            const auto& s=r.img.sd.slots[i];
            if(!s.empty()){
                Record entry;CHECK(entry.decode(s)&&entry.encode()==s&&(entry.seq&1)==i);
                CHECK(entry.seq==f.seq||entry.seq+1==f.seq);
                if(entry.seq==f.seq)CHECK(entry.phase==f.phase);
            }
        }
    }
    auto end=r.img;auto writes=r.meter.writes();
    Disk<N> again(r,mount+1);CHECK(again.boot()==status&&r.img==end&&r.meter.writes()==writes);
    return status;
}
