#include "test.hpp"
#include "../src/album_files.hpp"
#include "mylo/photo_mutations.hpp"
#include <map>
using namespace mylo::mutations;
using std::string;

static string sha(const string& s) {
    return mylo::revision::digest_bytes(reinterpret_cast<const uint8_t*>(s.data()),s.size());
}
struct Cut {};
struct Disk {
    string source=string(32,'a'), mount=string(32,'b'), slots[2];
    uint64_t epoch=0, now=0;
    unsigned serial=0, step=0, cut=0;
    bool committed=false, locked=false, legacy=false, conflict=false, full=false, shortWrite=false, failRead=false;
    std::map<int,string> files{{Original,"camera"},{Edit,"old"},{Meta,"info"},{OriginalDate,"date"},{EditDate,"stamp"}};
    // Simulates an independent durable binding outside the removable medium.
    string boundOperation;
    bool sameMedium(const string& src,const string& previous,const string& current,const string& op){
        CHECK(locked);
        return src==source&&previous==string(32,'b')&&current==mount&&op==boundOperation;
    }
    bool lock(){if(locked)return false;return locked=true;}
    void unlock(){locked=false;}
    void point(){CHECK(locked);if(++step==cut)throw Cut{};}
    string randomId(){return sha(std::to_string(++serial)).substr(0,32);}
    string hash(const string& bytes){return sha(bytes);}
    bool select(unsigned n,const string&){CHECK(locked);return n==31;}
    bool clean(){return !legacy;}
    bool consistent(){return !conflict;}
    bool room(uint64_t){return !full;}
    bool readSlot(unsigned i,string& out){CHECK(locked);out=slots[i];return !failRead;}
    bool writeSlot(unsigned i,const string& s){point();slots[i]=s;
        detail::Record rec;CHECK(rec.decode(s));
        if(rec.phase==Phase::Committed)committed=true;
        point();return true;}
    bool stat(int role,Fact& f){
        CHECK(locked);
        f={};
        if(files.count(role))f={files.at(role).size(),sha(files.at(role))};
        return !failRead;
    }
    string name(int role){return "slot"+std::to_string(role);}
    bool move(int from,int to){
        CHECK(files.count(from)&&!files.count(to));
        point();files[to]=files.at(from);files.erase(from);point();return true;
    }
    bool drop(int role){point();CHECK(files.erase(role)==1);point();return true;}
    bool append(int role,size_t offset,const string& data){
        point();CHECK(files[role].size()==offset);
        files[role]+=shortWrite?data.substr(0,data.size()-1):data;
        point();return true;
    }
    bool equal(int role,size_t pos,const string& bytes){return files.at(role).substr(pos,bytes.size())==bytes;}
    bool jpeg(int role){return files.at(role).find("jpg")==0;}
    bool recipe(const string& data){return data=="{}";}
};
// Fixed-pattern streaming sink. A cursor represents the staged JPEG; every
// byte is checked as it arrives. The digest is an independent fixture for
// b"jpg" + b"a" * (16777216 - 3). This does not measure target heap or FAT.
struct StreamDisk : Disk {
    static constexpr size_t length=16*1024*1024;
    static constexpr auto digest="aa0e6d0d3e51a6d0e16dcbf661161de364fb2795ed2dcccad6978c9fa4dfe0ca";
    size_t cursor=0,largest=0;
    int stream=staged(Edit);
    bool append(int role,size_t pos,const string& data){
        if(role!=stream)return Disk::append(role,pos,data);
        CHECK(locked&&pos==cursor&&data.size()<=480);
        for(char c:data){
            CHECK(c==(cursor<3?"jpg"[cursor]:'a'));
            ++cursor;
        }
        if(data.size()>largest)largest=data.size();
        return true;
    }
    bool stat(int role,Fact& f){
        if(role!=stream||!cursor)return Disk::stat(role,f);
        CHECK(locked&&cursor==length);
        f={cursor,digest};
        return true;
    }
    bool jpeg(int role){return role==stream&&cursor==length;}
    bool move(int from,int to){
        if(from!=stream)return Disk::move(from,to);
        CHECK(locked&&to==Edit&&!files.count(to));
        stream=to;
        return true;
    }
};
using Engine=Core<Disk>;
using C=Code;
static const string original=sha("camera");
static Plan prepare(Engine& e,Action a,const string& data="jpgnew",const string& recipe=""){
    Key key;
    CHECK(e.inspect(31,key)==C::Ok);
    Plan p;
    CHECK(e.prepare(key,a,a==Action::Put?Fact{data.size(),sha(data)}:Fact{},
                    recipe.empty()?Fact{}:Fact{recipe.size(),sha(recipe)},p)==C::Ok);
    return p;
}
static void run(Disk& d,Action a){
    Engine e(d);
    auto p=prepare(e,a);
    if(a==Action::Put)CHECK(e.chunk(p,false,0,"jpgnew")==C::Ok);
    CHECK(e.commit(p,true)==C::Ok);
}
static void verify(Disk& d,const std::map<int,string>& before,const std::map<int,string>& after){
    d.cut=0;
    for(int i=0;i<2;++i){
        Engine restarted(d);
        CHECK(restarted.recover()==C::Ok);
        CHECK(d.files==(d.committed?after:before));
        if(d.files.count(Original))CHECK(sha(d.files.at(Original))==original);
    }
}
int main(){
    test("T01 delete edit",[]{
        Disk d;run(d,Action::DeleteEdit);
        CHECK(d.files.size()==2&&sha(d.files.at(Original))==original&&d.files.at(OriginalDate)=="date");
        Engine e(d);Key k;Plan p;
        CHECK(e.inspect(31,k)==C::Ok&&e.prepare(k,Action::DeleteEdit,{},{},p)==C::NotFound);
    });
    test("T02 count, confirm, abort",[]{
        for(bool edited:{false,true}){
            Disk d;
            if(!edited)run(d,Action::DeleteEdit);
            auto old=d.files;
            Engine e(d);auto p=prepare(e,Action::DeletePhoto);
            CHECK(p.jpegs==(edited?2:1)&&p.sidecars==(edited?3:1));
            CHECK(e.commit(p,false)==C::Forbidden&&d.files==old);
            CHECK(e.abort(p)==C::Ok&&d.files==old);
            run(d,Action::DeletePhoto);CHECK(d.files.empty());
        }
    });
    test("T03 put from original",[]{
        Disk d;run(d,Action::DeleteEdit);run(d,Action::Put);
        CHECK(d.files.at(Meta).find("\"recipe\":null")!=string::npos);
        Engine e(d);auto p=prepare(e,Action::Put,"jpg2","{}");
        CHECK(e.chunk(p,false,0,"jpg2")==C::Ok&&e.chunk(p,true,0,"{}")==C::Ok);
        CHECK(e.commit(p,true)==C::Ok);
        CHECK(d.files.at(Meta).find(sha("jpg2"))!=string::npos&&sha(d.files.at(Original))==original);
        CHECK(d.files.at(Meta).find(original)!=string::npos&&d.files.at(Edit)=="jpg2");
    });
    test("T04 source and mount",[]{
        Disk d;Engine e(d);auto p=prepare(e,Action::DeletePhoto);
        auto old=d.files;d.source[0]='c';CHECK(e.commit(p,true)==C::WrongCard);
        d.source[0]='a';d.mount[0]='d';CHECK(e.commit(p,true)==C::WrongCard);
        CHECK(d.files==old&&d.step==0);
        Key key;d.source.clear();CHECK(e.inspect(31,key)==C::WrongCard);
    });
    test("T05 stale",[]{
        for(int i=0;i<4;++i){
            Disk d;Engine e(d);auto p=prepare(e,Action::DeletePhoto);
            if(i==0)d.files[Original]="change";
            if(i==1)d.files[Meta]="diff";
            if(i==2)++d.epoch;
            if(i==3)d.conflict=true;
            CHECK(e.commit(p,true)==(i==3?C::Conflict:C::Stale)&&!d.step);
        }
    });
    test("T06 duplicate and lost ACK",[]{
        Disk d;Engine e(d);auto p=prepare(e,Action::DeleteEdit);
        CHECK(e.commit(p,true)==C::Ok);auto steps=d.step;
        Engine restart(d);
        CHECK(restart.commit(p,true)==C::Ok&&steps==d.step);
        Plan wrong=p;wrong.digest=sha("wrong");CHECK(restart.commit(wrong,true)==C::Mismatch);
        run(d,Action::Put);
        CHECK(restart.commit(p,true)==C::Unknown);
    });
    test("T07 blocks and lease",[]{
        Disk d;Engine e(d);auto old=d.files;auto p=prepare(e,Action::Put);
        CHECK(e.chunk(p,false,2,"g")==C::Offset);
        CHECK(e.chunk(p,false,0,"jpg")==C::Ok&&e.chunk(p,false,0,"jpg")==C::Ok);
        CHECK(e.chunk(p,false,0,"xxx")==C::Offset);
        CHECK(e.commit(p,true)!=C::Ok);
        d.now+=121;CHECK(e.chunk(p,false,3,"new")==C::Expired);
        CHECK(d.files==old);
        p=prepare(e,Action::Put);CHECK(e.chunk(p,false,0,"jpg")==C::Ok);
        CHECK(e.abort(p)==C::Ok&&d.files==old);
    });
    test("T07 unattended expiry, bad token and private staging",[]{
        Disk d;Engine e(d);auto old=d.files;
        auto p=prepare(e,Action::Put);auto bad=p;bad.token.clear();
        CHECK(e.chunk(bad,false,0,"jpg")==C::Forbidden);
        CHECK(e.chunk(p,false,0,"jpg")==C::Ok);
        Status s;CHECK(e.status(d.source,p,s)==C::Ok&&s.jpegOffset==3);
        d.now+=120;CHECK(e.poll()==C::Expired&&d.files==old);
        CHECK(e.status(d.source,p,s)==C::Ok&&s.phase==Phase::Aborted);
        auto plan=prepare(e,Action::DeletePhoto);
        d.locked=true;CHECK(e.commit(plan,true)==C::Busy);d.locked=false;
        CHECK(e.abort(plan)==C::Ok);
        CHECK(e.status(d.source,plan,s)==C::Ok&&s.phase==Phase::Aborted);
    });
    test("T07 bounded streaming and card return",[]{
        Disk d;Engine e(d);string jpg="jpg"+string(30000,'a');
        auto plan=prepare(e,Action::Put,jpg);
        CHECK(e.chunk(plan,false,0,jpg.substr(0,481))==C::Invalid);
        for(size_t pos=0;pos<jpg.size();pos+=480)
            CHECK(e.chunk(plan,false,pos,jpg.substr(pos,480))==C::Ok);
        CHECK(e.commit(plan,true)==C::Ok&&d.files.at(Edit)==jpg);
        CHECK(e.abort(plan)==C::TooLate);
        auto old=d.files;
        auto second=prepare(e,Action::Put);
        CHECK(e.chunk(second,false,0,"jpg")==C::Ok);
        d.mount[2]='a';
        auto steps=d.step;
        CHECK(e.poll()==C::WrongCard&&steps==d.step);
        auto stagedFiles=d.files;
        CHECK(e.recover()==C::WrongCard&&steps==d.step&&d.files==stagedFiles);
        CHECK(e.recoverVerified()==C::WrongCard&&steps==d.step);
        d.boundOperation=second.id;
        CHECK(e.recoverVerified()==C::Ok&&d.files==old);
        CHECK(e.recover()==C::Ok);
        CHECK(e.commit(second,true)!=C::Ok);
    });
    test("T04 remount refuses every unfinished phase without evidence",[]{
        Disk complete;run(complete,Action::Put);
        unsigned phases=0;
        for(unsigned i=1;i<=complete.step;++i){
            Disk d;d.cut=i;
            try{run(d,Action::Put);CHECK(false);}catch(Cut&){}
            detail::Record last;
            for(const auto& bytes:d.slots){
                detail::Record r;
                if(r.decode(bytes)&&r.seq>last.seq)last=r;
            }
            if(detail::terminal(last.phase))continue;
            phases|=1u<<unsigned(last.phase);
            d.cut=0;d.mount[0]='e';
            auto before=d.files;auto steps=d.step;string a=d.slots[0],b=d.slots[1];
            Engine reboot(d);Key key;
            CHECK(reboot.recover()==C::WrongCard&&reboot.inspect(31,key)==C::WrongCard);
            d.boundOperation="different";
            CHECK(reboot.recoverVerified()==C::WrongCard);
            CHECK(d.files==before&&d.step==steps&&d.slots[0]==a&&d.slots[1]==b);
            d.boundOperation=last.id;
            CHECK(reboot.recoverVerified()==C::Ok);
            verify(d,Disk{}.files,complete.files);
        }
        for(auto phase:{Phase::Receiving,Phase::Ready,Phase::Applying,Phase::Committed})
            CHECK(phases&(1u<<unsigned(phase)));
    });
    test("T07 READY aborts private staging only and recovery is repeatable",[]{
        Disk d;auto before=d.files;
        Engine e(d);auto p=prepare(e,Action::Put);
        CHECK(e.chunk(p,false,0,"jpgnew")==C::Ok);
        detail::Record ready;
        CHECK(ready.decode(d.slots[0])&&ready.phase==Phase::Ready&&ready.mount==d.mount);
        Disk damaged=d;damaged.files[staged(Meta)]="foreign";
        auto changed=damaged.files;
        CHECK(Engine(damaged).recover()==C::Recovery&&damaged.files==changed);
        Engine restarted(d);Status status;
        CHECK(restarted.recover()==C::Ok&&d.files==before);
        CHECK(restarted.status(d.source,p,status)==C::Ok&&status.phase==Phase::Aborted);
        auto steps=d.step;
        CHECK(restarted.recover()==C::Ok&&d.step==steps&&d.files==before);
        CHECK(restarted.commit(p,true)==C::TooLate);
    });
    test("T07 full 16 MiB without an in-memory JPEG",[]{
        StreamDisk d;Core<StreamDisk> e(d);Key key;Plan p;
        CHECK(e.inspect(31,key)==C::Ok);
        CHECK(e.prepare(key,Action::Put,{d.length+1,d.digest},{},p)==C::Invalid);
        CHECK(e.prepare(key,Action::Put,{d.length,d.digest},{},p)==C::Ok);
        for(size_t pos=0;pos<d.length;pos+=480){
            string block(d.length-pos<480?d.length-pos:480,'a');
            if(!pos)block.replace(0,3,"jpg");
            CHECK(e.chunk(p,false,pos,block)==C::Ok);
        }
        CHECK(e.commit(p,true)==C::Ok&&d.stream==Edit&&d.cursor==d.length);
        CHECK(d.largest==480&&sha(d.files.at(Original))==original);
        std::cout<<"synthetic bytes "<<d.cursor<<", largest block "<<d.largest
                 <<", sizeof host core "<<sizeof(e)<<'\n';
    });
    test("T08 power loss during operation and recovery",[]{
        unsigned cases=0,initialCuts=0;
        for(auto a:{Action::Put,Action::DeletePhoto,Action::DeleteEdit}){
            for(unsigned setup=0;setup<(a==Action::Put?3u:1u);++setup){
                Disk initial;
                if(setup==1)run(initial,Action::DeleteEdit);
                if(setup==2)run(initial,Action::Put);
                initial.step=0;initial.committed=false;
                Disk done=initial;run(done,a);
                for(unsigned i=1;i<=done.step;++i){
                    Disk d=initial;d.cut=i;++initialCuts;
                    try{run(d,a);CHECK(false);}catch(Cut&){}
                    Disk saved=d;d.step=d.cut=0;
                    verify(d,initial.files,done.files);
                    for(unsigned j=1;j<=d.step;++j){
                        Disk retry=saved;retry.step=0;retry.cut=j;
                        try{Engine e(retry);e.recover();CHECK(false);}catch(Cut&){}
                        verify(retry,initial.files,done.files);CHECK(retry.files==d.files);
                        ++cases;
                    }
                }
            }
        }
        std::cout<<"initial cuts "<<initialCuts<<", nested cuts "<<cases<<'\n';
    });
    test("T09 corrupt backup and dirty namespace",[]{
        Disk d;Engine e(d);auto p=prepare(e,Action::DeleteEdit);
        d.files[backup(Edit)]="foreign";auto old=d.files;
        CHECK(e.commit(p,true)==C::Recovery&&d.files==old);
        Disk interrupted;
        // First delete-edit rename is durable, its backup must match the journal.
        interrupted.cut=4;
        try{run(interrupted,Action::DeleteEdit);CHECK(false);}catch(Cut&){}
        interrupted.files.at(backup(Edit))="bad";
        auto damaged=interrupted.files;
        CHECK(Engine(interrupted).recover()==C::Recovery&&interrupted.files==damaged);
        Disk torn;run(torn,Action::Put);torn.slots[0][80]^=1;
        auto before=torn.files;CHECK(Engine(torn).recover()==C::Recovery&&torn.files==before);
    });
    test("T09 error paths",[]{
        Disk d;Engine e(d);Key k;Plan p;
        CHECK(e.inspect(31,k)==C::Ok);
        d.full=true;CHECK(e.prepare(k,Action::DeletePhoto,{},{},p)==C::NoSpace);
        d.full=false;d.legacy=true;CHECK(e.recover()==C::Recovery);
        d.legacy=false;d.failRead=true;CHECK(e.recover()!=C::Ok);
        for(int i=0;i<4;++i){
            Disk x;auto old=x.files;Engine t(x);
            auto q=prepare(t,Action::Put,i==2?"badjpg":"jpgnew",i==3?"[]":"");
            x.shortWrite=i==0;
            auto rc=t.chunk(q,false,0,i==2?"badjpg":i==1?"jpgBAD":"jpgnew");
            if(i==3){CHECK(rc==C::Ok);rc=t.chunk(q,true,0,"[]");}
            CHECK(rc!=C::Ok&&t.commit(q,true)!=C::Ok);
            CHECK(Engine(x).recover()==C::Ok&&x.files==old);
        }
        d.failRead=false;d.slots[0]="broken";CHECK(e.recover()==C::Recovery);
    });
}
