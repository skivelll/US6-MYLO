#include "test.hpp"
#include "../src/album_files.hpp"
#include "mylo/medium_journal.hpp"
using namespace mylo::medium;
namespace mu=mylo::mutations;
using std::string;
using R=mu::detail::Record;
using P=mu::Phase;
using A=mu::Action;
static string sha(const string& s){
    return mylo::revision::digest_bytes(reinterpret_cast<const Byte*>(s.data()),s.size());
}
struct Model {
    Checkpoint cp{};
    Digest cid{1};
    Id mount{2};
    bool pinned=true,allow=true,failWrite=false,failSeal=false,io=false,damageOther=false;
    unsigned probes=0,swapAt=0,anchors=0,swapAnchor=0;
    Blob keys[2]{};
    string slots[2];
    Read read(unsigned i,Blob& b){
        if(io)return Read::Error;
        b=keys[i];return b==Blob{}?Read::Missing:Read::Ok;
    }
    bool write(unsigned i,const Blob& b){keys[i]=b;return !failWrite;}
    bool lease(const Digest& d,const Id& m){
        if(++probes==swapAt)cid[0]++;
        return pinned&&cid==d&&mount==m;
    }
    string hash(const string& s){return sha(s);}
    bool readSlot(unsigned i,string& s){s=slots[i];return !io;}
    bool publish(unsigned i,const string& s){slots[i]=s;if(damageOther)slots[1-i]="torn";return !failWrite;}
    bool loadAnchor(Checkpoint& a){a=cp;return allow;}
    bool replaceAnchor(const Checkpoint& a){
        if(failSeal&&!a.pending)return false;
        cp=a;
        if(++anchors==swapAnchor)cid[0]++;
        return true;
    }
};
static Id source(){Id id{};id.fill(0xaa);return id;}
static R first(Model& m,A a=A::Put){
    R r;r.seq=1;r.number=31;r.id=string(32,'d');r.source=string(32,'a');
    r.mount=mylo::revision::hex(m.mount.data(),16);r.digest=sha("intent");r.action=a;
    r.phase=a==A::Put?P::Receiving:P::Applying;
    r.before[mu::Original]={3,sha("raw")};r.before[mu::Edit]={3,sha("old")};
    if(a!=A::DeletePhoto)r.after[mu::Original]=r.before[mu::Original];
    if(a==A::Put)r.after[mu::Edit]={3,sha("new")};
    return r;
}
static R next(R r,P p){
    ++r.seq;r.phase=p;
    if(p==P::Ready)r.after[mu::Meta]={4,sha("meta")};
    if(p==P::Committed)++r.generation;
    return r;
}
static Result put(Model& m,const R& r){
    return Journal<Model>(m,m.mount).append(r.encode());
}
static void init(Model& m){
    CHECK(Journal<Model>(m,m.mount).provision(m.cid,source(),true)==Result::Ok);
}
struct Device {
    Model port;
    string source=string(32,'a'),mount=mylo::revision::hex(port.mount.data(),16);
    uint64_t epoch=0,now=0;
    unsigned serial=0;
    bool locked=false;
    std::array<string,3*mu::Count> files{};
    Device(){init(port);files[mu::Original]="camera";}
    bool lock(){if(locked)return false;return locked=true;}
    void unlock(){locked=false;}
    bool clean(){Binding k;return locked&&Journal<Model>(port,port.mount).inspect(k)==Result::Ok;}
    bool consistent(){return true;}
    bool select(unsigned n,const string&){return n==31;}
    string randomId(){return sha(std::to_string(++serial)).substr(0,32);}
    string hash(const string& s){return sha(s);}
    bool room(uint64_t){return true;}
    bool readSlot(unsigned i,string& out){return port.readSlot(i,out);}
    bool writeSlot(unsigned i,const string& b){
        R r;CHECK(locked&&r.decode(b)&&(r.seq&1)==i);
        return Journal<Model>(port,port.mount).append(b)==Result::Ok;
    }
    bool stat(int i,mu::Fact& f){
        auto& s=files.at(i);f=s.empty()?mu::Fact{}:mu::Fact{s.size(),sha(s)};return true;
    }
    string name(int i){return std::to_string(i);}
    bool move(int i,int j){
        CHECK(!files.at(i).empty()&&files.at(j).empty());files[i].swap(files[j]);return true;
    }
    bool drop(int i){files.at(i).clear();return true;}
    bool append(int i,size_t pos,const string& s){
        CHECK(pos==files.at(i).size());files[i]+=s;return true;
    }
    bool equal(int i,size_t pos,const string& s){return files.at(i).substr(pos,s.size())==s;}
    bool jpeg(int i){return files.at(i)=="jpg";}
    bool recipe(const string&){return false;}
    bool sameMedium(const string& src,const string& origin,const string& current,const string& id){
        Binding k;
        return locked&&Journal<Model>(port,port.mount).inspect(k)==Result::Ok&&
            current==mount&&origin!=current&&src==source&&
            mylo::revision::hex(k.originMount.data(),16)==origin&&
            mylo::revision::hex(k.operation.data(),16)==id;
    }
};
int main(){
    test("Substitution inside checkpoint publication rejects every caller",[]{
        Model virgin;virgin.swapAnchor=1;
        CHECK(Journal<Model>(virgin,virgin.mount).provision(virgin.cid,source(),true)==Result::WrongCard);
        for(unsigned step:{1u,2u}){
            Model m;init(m);auto r=first(m);auto old=m;
            m.swapAnchor=m.anchors+step;
            CHECK(put(m,r)==Result::WrongCard);
            CHECK(m.anchors==m.swapAnchor);
            if(step==1)CHECK(m.cp.pending&&m.keys[1]==old.keys[1]&&m.slots[1].empty());
            else CHECK(!m.cp.pending&&m.slots[1]==r.encode());
            Binding k;
            CHECK(Journal<Model>(m,m.mount).inspect(k)!=Result::Ok);
            m=old;CHECK(put(m,r)==Result::Ok);
            CHECK(put(m,next(r,P::Aborted))==Result::Ok);
            const auto terminal=m;m.swapAnchor=m.anchors+step;
            CHECK(Journal<Model>(m,m.mount).retire(true)==Result::WrongCard);
            CHECK(m.anchors==m.swapAnchor&&m.slots[0]==terminal.slots[0]&&m.slots[1]==terminal.slots[1]);
            if(step==1)CHECK(m.cp.pending&&m.keys[0]==terminal.keys[0]);
            else CHECK(!m.cp.pending&&m.cp.ledgerSeq==2);
        }
    });
    test("Lost release acknowledgement stays blocked until trusted recovery",[]{
        Model m;init(m);auto r=first(m);CHECK(put(m,r)==Result::Ok);
        CHECK(put(m,next(r,P::Aborted))==Result::Ok);
        m.failSeal=true;Journal<Model> j(m,m.mount);
        CHECK(j.retire(true)!=Result::Ok&&m.cp.pending);
        auto saved=m;m.failSeal=false;
        CHECK(j.retire(true)==Result::Recovery);
        CHECK(m.keys[0]==saved.keys[0]&&m.keys[1]==saved.keys[1]&&m.anchors==saved.anchors);
    });
    test("Core emits PUT, DELETE_EDIT, DELETE_PHOTO and verified READY rollback",[]{
        Device d;using C=mu::Code;
        for(int step=0;step<4;++step){
            mu::Core<Device> engine(d);mu::Key key;mu::Plan plan;
            const auto a=step<2?A::Put:step==2?A::DeleteEdit:A::DeletePhoto;
            CHECK(engine.inspect(31,key)==C::Ok);
            CHECK(engine.prepare(key,a,a==A::Put?mu::Fact{3,sha("jpg")}:mu::Fact{},{},plan)==C::Ok);
            if(a==A::Put)CHECK(engine.chunk(plan,false,0,"jpg")==C::Ok);
            if(!step){
                d.port.mount[0]++;d.mount=mylo::revision::hex(d.port.mount.data(),16);
                mu::Core<Device> boot(d);CHECK(boot.recoverVerified()==C::Ok);
                CHECK(boot.recoverVerified()==C::Ok);
            }else CHECK(engine.commit(plan,true)==C::Ok);
            CHECK(d.files[mu::Original]==(step==3?"":"camera"));
            CHECK(d.files[mu::Edit]==(step==1?"jpg":""));
            for(int i=mu::Count;i<3*mu::Count;++i)CHECK(d.files[i].empty());
            CHECK(Journal<Model>(d.port,d.port.mount).retire(true)==Result::Ok);
        }
    });
    test("Missing witness, stale firstSeq with repaired CRC, clone and orphan",[]{
        Model m;init(m);auto r=first(m);CHECK(put(m,r)==Result::Ok);
        r=next(r,P::Ready);CHECK(put(m,r)==Result::Ok);
        Binding k;Journal<Model> j(m,m.mount);CHECK(j.inspect(k)==Result::Ok);
        auto saved=m;m.allow=false;CHECK(j.inspect(k)!=Result::Ok);
        m=saved;k.firstSeq=2;m.keys[1]=mylo::medium::detail::encode(k,1,true);
        CHECK(j.inspect(k)!=Result::Ok);
        m=saved;CHECK(put(m,next(r,P::Aborted))==Result::Ok);
        k.firstSeq=2;m.keys[1]=mylo::medium::detail::encode(k,1,true);
        CHECK(j.inspect(k)!=Result::Ok);
        m=saved;m.cid[2]++;CHECK(j.inspect(k)==Result::WrongCard);
        m=saved;m.slots[0].clear();m.slots[1].clear();CHECK(j.inspect(k)!=Result::Ok);
        m=saved;m.mount[0]++;CHECK(j.inspect(k)==Result::WrongCard);
    });
    test("No implicit provisioning or replay after lost keys",[]{
        Model m;Journal<Model> j(m,m.mount);Binding k;
        CHECK(j.inspect(k)!=Result::Ok);
        CHECK(j.provision(m.cid,source(),false)!=Result::Ok);
        init(m);CHECK(j.provision(m.cid,source(),true)!=Result::Ok);
        auto r=first(m);CHECK(put(m,r)==Result::Ok);
        auto before=m;auto abort=next(r,P::Aborted);CHECK(put(m,abort)==Result::Ok);
        CHECK(j.retire(false)!=Result::Ok);CHECK(j.retire(true)==Result::Ok);
        CHECK(j.inspect(k)==Result::Ok);
        m.keys[0]={};m.slots[0]=before.slots[0];CHECK(j.inspect(k)!=Result::Ok);
        m.keys[1]={};m.slots[1].clear();CHECK(j.inspect(k)!=Result::Ok);
        CHECK(j.provision(m.cid,source(),true)!=Result::Ok);
    });
    test("PUT and both deletes, non-unit firstSeq and release",[]{
        Model m;init(m);Journal<Model> j(m,m.mount);
        uint64_t seq=0,gen=0;
        for(auto a:{A::Put,A::DeleteEdit,A::DeletePhoto}){
            auto r=first(m,a);r.id[0]=char('1'+gen);r.seq=++seq;r.generation=gen;
            CHECK(put(m,r)==Result::Ok);
            if(a==A::Put){r=next(r,P::Ready);CHECK(put(m,r)==Result::Ok);
                r=next(r,P::Applying);CHECK(put(m,r)==Result::Ok);}
            r=next(r,P::Committed);CHECK(put(m,r)==Result::Ok);
            Binding k;CHECK(j.inspect(k)==Result::Ok&&k.firstSeq==seq);
            CHECK(j.retire(true)!=Result::Ok);
            r=next(r,P::Done);CHECK(put(m,r)==Result::Ok);
            CHECK(j.retire(true)==Result::Ok);seq=r.seq;gen=r.generation;
        }
    });
    test("Durable replay fence for both slots and remount",[]{
        Model m;init(m);auto r=first(m);CHECK(put(m,r)==Result::Ok);auto old=m;
        r=next(r,P::Ready);CHECK(put(m,r)==Result::Ok);m.mount[0]++;
        Binding k;Journal<Model> j(m,m.mount);CHECK(j.inspect(k)==Result::Ok&&k.firstSeq==1);
        auto copy=m;m.slots[0]=old.slots[0];CHECK(j.inspect(k)!=Result::Ok);
        m=copy;m.slots[1]=first(old,A::DeletePhoto).encode();CHECK(j.inspect(k)!=Result::Ok);
        m=copy;CHECK(put(m,next(r,P::Applying))!=Result::Ok);
        CHECK(put(m,next(r,P::Aborted))==Result::Ok);CHECK(j.retire(true)==Result::Ok);
    });
    test("Reject skips, changed intent, original, generation, damaged record",[]{
        Model m;init(m);auto r=first(m);CHECK(put(m,r)==Result::Ok);
        auto reject=[&](R bad){auto copy=m;CHECK(put(copy,bad)!=Result::Ok);CHECK(!copy.cp.pending&&copy.slots[0].empty());};
        reject(next(r,P::Done));auto ready=next(r,P::Ready);auto bad=ready;
        bad.digest=sha("other");reject(bad);bad=ready;bad.seq++;reject(bad);
        bad=ready;bad.before[0]=bad.after[0]={2,sha("xx")};reject(bad);
        bad=ready;bad.generation++;reject(bad);bad=ready;bad.id[3]='1';reject(bad);
        auto s=ready.encode();s[27]^=1;CHECK(Journal<Model>(m,m.mount).append(s)!=Result::Ok);
    });
    test("Orphan binding, lost ACK, unsealed publication, dropped lease and swap",[]{
        Model m;init(m);auto r=first(m);Binding k;
        for(unsigned i=1;i<=5;++i){
            auto t=m;t.swapAt=t.probes+i;CHECK(put(t,r)!=Result::Ok);
            CHECK(t.slots[1].empty());
        }
        auto t=m;t.failWrite=true;CHECK(put(t,r)!=Result::Ok);CHECK(t.cp.pending);
        CHECK(Journal<Model>(t,t.mount).inspect(k)!=Result::Ok);
        t=m;t.damageOther=true;CHECK(put(t,r)!=Result::Ok);CHECK(t.cp.pending);
        t=m;t.swapAt=t.probes+6;CHECK(put(t,r)!=Result::Ok);CHECK(t.cp.pending);
        t=m;t.failSeal=true;CHECK(put(t,r)!=Result::Ok);CHECK(t.cp.pending&&!t.slots[1].empty());
        CHECK(Journal<Model>(t,t.mount).inspect(k)!=Result::Ok);
        t=m;t.io=true;CHECK(put(t,r)!=Result::Ok);
        t=m;t.pinned=false;CHECK(put(t,r)!=Result::Ok);
        CHECK(put(m,r)==Result::Ok);m.failWrite=true;
        CHECK(put(m,next(r,P::Aborted))!=Result::Ok);CHECK(m.cp.pending);
    });
}
