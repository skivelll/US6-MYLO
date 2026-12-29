#include "test.hpp"
#include "mylo/photo_delete_storage.hpp"
#include "../firmware/photo_delete_usb.hpp"
#include "../src/album_files.hpp"
#include <map>
#include <limits>
#include <vector>

namespace mu=mylo::mutations;
namespace dp=mylo::delete_preflight;
namespace ms=mylo::delete_storage;
namespace re=mylo::medium::recovery;
namespace vol=mylo::medium::volume;
using mylo::medium::Read;
using mylo::medium::Blob;
using mylo::medium::Digest;
using mylo::medium::Id;
using std::string;

static const string source(32,'a');
static const string album="/DCIM/100MYLO";
static const string private_dir="/.MYLO";
static const string original=album+"/MYLO_000031.JPG";
static const string edit=album+"/MYLO_000031_EDIT_0001.JPG";
static const string meta=album+"/MYLO_000031.M02";
static const string date=original+".date";
static const string editDate=edit+".date";
static const string other=album+"/MYLO_000032.JPG";
static string hash(const string& s){return mylo::revision::digest_bytes(reinterpret_cast<const uint8_t*>(s.data()),s.size());}
static string field(const string& json,const char* key){
    auto token=string("\"")+key+"\":\"";
    auto pos=json.find(token);CHECK(pos!=string::npos);pos+=token.size();
    return json.substr(pos,json.find('"',pos)-pos);
}
struct Image {
    std::map<string,string> files;
    std::array<Blob,2> mb{};
    std::array<re::Bytes,3> cp{};
    re::Witness witness{};
    bool operator==(const Image& r)const{return files==r.files&&mb==r.mb&&cp==r.cp&&witness==r.witness;}
};
struct PowerLost{};
struct Media {
    Image im;
    std::vector<string> events;
    size_t cut=0,swap=0,refuse=0;
    bool held=false,qualify=true,present=true,spare=true,allowVirgin=false,loseWitness=false;
    bool badHash=false,failList=false;
    unsigned generated=0;
    uint64_t now=0,catalogEpoch=0;
    Digest cid{42};
    vol::MediumId card(unsigned boot)const{vol::MediumId x{{uint8_t(boot)},{uint8_t(boot)},{},cid};x.source.fill(0xaa);return x;}
    bool enter(const vol::MediumId& card,uint64_t epoch){if(!qualify||held||!present||card.cid!=cid||epoch!=catalogEpoch)return false;held=true;return true;}
    void leave(){CHECK(held);held=false;}
    bool pinned(const vol::MediumId& card,uint64_t epoch){return held&&present&&card.cid==cid&&epoch==catalogEpoch;}
    bool check(){return held&&present;}
    bool authorizeProvision(){return check()&&allowVirgin;}
    bool reserved(const mu::detail::Record& r){return check()&&r.number==31&&spare;}
    bool room(uint64_t bytes){return check()&&spare&&bytes<4096;}
    uint64_t clock(){return now;}
    Id newId(){Id id{};id[3]=++generated;return id;}
    string digest(const uint8_t* b,size_t n){return mylo::revision::digest_bytes(b,n);}
    bool readWitness(re::Witness& o){if(!check()||loseWitness)return false;o=im.witness;return true;}
    bool point(string what){
        events.push_back(what);
        if(cut==events.size())throw PowerLost{};
        if(swap==events.size())present=false;
        return check()&&refuse!=events.size();
    }
    bool cas(const re::Witness& old,const re::Witness& next){
        if(!point("witness.before")||!(old==im.witness)||next.serial!=old.serial+1)return false;
        im.witness=next;return point("witness.after");
    }
    bool readCP(unsigned i,re::Bytes& b){if(!check()||i>=3)return false;b=im.cp[i];return b!=re::Bytes{};}
    Read readEmptyCP(unsigned i){return !check()||i>=3?Read::Error:im.cp[i]==re::Bytes{}?Read::Missing:Read::Ok;}
    bool writeCP(unsigned i,const re::Bytes& b){
        if(i>=3||!point("cp.before"))return false;
        im.cp[i]=b;return point("cp.after");
    }
    Read readMB(unsigned i,Blob& b){
        if(!check()||i>=2)return Read::Error;
        b=im.mb[i];return b==Blob{}?Read::Missing:Read::Ok;
    }
    bool writeMB(unsigned i,const Blob& b){
        if(i>=2||!point("mb.before"))return false;
        im.mb[i]=b;return point("mb.after");
    }
    template<class Consumer> bool list(const string& folder,Consumer consume){
        if(!check()||failList)return false;
        const string prefix=folder=="/"?folder:folder+"/";
        std::map<string,dp::Entry> names;
        if(folder=="/"){
            names["DCIM"]={"DCIM","",0,false};
            names[".MYLO"]={".MYLO","MYLO~1",0,false};
        }else if(folder=="/DCIM")names["100MYLO"]={"100MYLO","",0,false};
        for(auto& p:im.files)if(p.first.compare(0,prefix.size(),prefix)==0){
            auto tail=p.first.substr(prefix.size());auto slash=tail.find('/');
            if(slash==string::npos)names[tail]={tail,"",p.second.size(),true};
            else {auto part=tail.substr(0,slash);if(!names.count(part))names[part]={part,"",0,false};}
        }
        for(const auto& item:names)if(!consume(item.second))return false;
        return check();
    }
    dp::Lookup fact(const string& path,uint64_t limit,mu::Fact& f){
        f={};if(!check()||badHash)return dp::Lookup::Error;
        auto it=im.files.find(path);
        if(it==im.files.end())return dp::Lookup::Missing;
        if(it->second.empty()||it->second.size()>limit)return dp::Lookup::Error;
        f={it->second.size(),hash(it->second)};return dp::Lookup::Present;
    }
    bool text(const string& path,uint64_t limit,string& out){
        out={};mu::Fact f;
        if(fact(path,limit,f)!=dp::Lookup::Present)return false;
        out=im.files.at(path);return true;
    }
    bool writeSync(const string& path,const string& bytes){
        CHECK(path==private_dir+"/MUT0.BIN"||path==private_dir+"/MUT1.BIN");
        if(!point("slot.before"))return false;
        im.files[path]=bytes;return point("slot.after");
    }
    bool renameSync(const string& from,const string& to){
        CHECK(from.rfind(private_dir,0)==0||to.rfind(private_dir,0)==0);
        if(!point("rename.before")||im.files.count(to)||!im.files.count(from))return false;
        im.files[to]=im.files.at(from);im.files.erase(from);return point("rename.after");
    }
    bool unlinkSync(const string& path){
        CHECK(path.rfind(private_dir+"/B",0)==0);
        if(!point("unlink.before")||im.files.erase(path)!=1)return false;
        return point("unlink.after");
    }
};

struct Usb {
    ms::Storage<Media> disk;
    mu::PhotoService<ms::Storage<Media>> service;
    mylo::delete_usb::ServiceAccess<ms::Storage<Media>> access;
    mylo::delete_usb::Port<decltype(access)> wire;
    explicit Usb(Media& m,unsigned boot,uint64_t epoch=0):disk(m,m.card(boot),epoch),service(disk),access(service),wire(access){}
    string req(const string& s,unsigned conn=1){return wire.request(conn,s);}
    string caps(unsigned conn=1){return req(R"({"op":"photo_caps"})",conn);}
    string inspect(unsigned conn=1){
        return req(R"({"op":"photo_inspect","source_id":")"+source+R"(","number":31})",conn);
    }
    string plan(const string& inspectResult,const string& action,unsigned conn=1){
        return req(R"({"op":"photo_prepare","source_id":")"+source+R"(","number":31,"mount_id":")"+
          field(inspectResult,"mount_id")+R"(","revision":")"+field(inspectResult,"revision")+
          R"(","original_sha256":")"+field(inspectResult,"original_sha256")+R"(","action":")"+action+R"("})",conn);
    }
    static string commit(const string& locked,bool confirm=true){
        return R"({"op":"photo_commit","op_id":")"+field(locked,"op_id")+R"(","digest":")"+
            field(locked,"digest")+R"(","token":")"+field(locked,"token")+
            R"(","confirmed":)"+(confirm?"true}":"false}");
    }
    string status(const string& locked,unsigned conn){
        return req(R"({"op":"photo_status","source_id":")"+source+R"(","op_id":")"+
            field(locked,"op_id")+R"(","digest":")"+field(locked,"digest")+R"("})",conn);
    }
};
static bool has(const string& s,const string& marker){return s.find(marker)!=string::npos;}
static Media seed(){
    Media m;
    m.im.files={{"/MYLO.ID",source},{original,"JPEG: untouched original"},{edit,"JPEG: valid edit"},
        {date,"2026-12-27"},{editDate,"2026-12-28"},{other,"JPEG: unrelated"},{"/README","preserve"}};
    m.im.files[meta]= R"({"version":1,"source_id":")"+source+R"(","number":31,"original_sha256":")"+
        hash(m.im.files.at(original))+R"(","edit_sha256":")"+hash(m.im.files.at(edit))+R"(","recipe":null})";
    Usb before(m,1);
    auto pristine=m.im;
    CHECK(!before.disk.provision()&&m.im==pristine);
    m.allowVirgin=true;
    CHECK(before.disk.provision());
    m.allowVirgin=false;m.events.clear();return m;
}
static void sameUnrelated(const Media& a,const Media& b){
    for(auto& x:{"/MYLO.ID","/README"})CHECK(a.im.files.at(x)==b.im.files.at(x));
    CHECK(a.im.files.at(other)==b.im.files.at(other));
}
static void roles(const Media& actual,const Media& base,bool whole,bool committed){
    sameUnrelated(actual,base);
    for(const auto& p:{original,edit,meta,date,editDate}){
        bool removed=committed&&(whole||p==edit||p==meta||p==editDate);
        CHECK(removed?!actual.im.files.count(p):actual.im.files.at(p)==base.im.files.at(p));
    }
}
static bool sealedCommit(const Media& m){
    for(const auto& i:m.im.files)if(i.first==private_dir+"/MUT0.BIN"||i.first==private_dir+"/MUT1.BIN"){
        mu::detail::Record r;
        if(r.decode(i.second)&&(r.phase==mu::Phase::Committed||r.phase==mu::Phase::Done))return true;
    }
    return false;
}
static string transact(Media& m,bool whole){
    Usb u(m,2);
    CHECK(u.service.start()==mu::Code::Ok&&has(u.caps(),"\"photo_mutations\":1"));
    const auto selected=u.inspect();CHECK(has(selected,"\"original_sha256\":"));
    const auto init=m.im;
    const auto p=u.plan(selected,whole?"delete_photo":"delete_edit");
    CHECK(has(p,R"("state":"READY")")&&m.im==init);
    CHECK(has(p,whole?R"("delete_jpegs":2,"delete_sidecars":3)":R"("delete_jpegs":1,"delete_sidecars":2)"));
    CHECK(has(u.req(Usb::commit(p,false)),"FORBIDDEN")&&m.im==init);
    auto result=u.req(Usb::commit(p));
    if(!has(result,R"("state":"DONE")"))return result;
    const auto end=m.im;const auto writes=m.events.size();
    CHECK(u.req(Usb::commit(p))==result&&m.im==end&&m.events.size()==writes);
    CHECK(u.status(p,2)==result&&m.im==end);
    CHECK(has(u.req(Usb::commit(p),2),"UPGRADE_REQUIRED")&&m.im==end);
    return result;
}

int main(){
    const auto baseline=seed();
    for(bool whole:{false,true}){
        auto m=baseline;auto result=transact(m,whole);
        CHECK(has(result,R"("state":"DONE")"));
        roles(m,baseline,whole,true);
        const auto end=m.im;Usb reboot(m,3);
        CHECK(reboot.service.start()==mu::Code::Ok&&m.im==end);
        std::printf("PASS wire %s durable exact groups, duplicate and reconnect status\n",whole?"delete_photo":"delete_edit");
        const auto count=m.events.size();
        unsigned recovered=0,blocked=0,repeat=0;
        for(size_t cut=1;cut<=count;cut++){
            auto trial=baseline;trial.cut=cut;
            try{transact(trial,whole);CHECK(false);}catch(const PowerLost&){}
            trial.held=false;trial.cut=0;trial.events.clear();
            const auto snapshot=trial;
            const auto expected=sealedCommit(snapshot);
            {
                Usb r(trial,3);
                if(r.service.start()==mu::Code::Ok){roles(trial,baseline,whole,expected);++recovered;}
                else {CHECK(trial.im==snapshot.im);sameUnrelated(trial,baseline);++blocked;}
            }
            const auto settled=trial.im;auto writes=trial.events.size();
            {Usb r(trial,4);(void)r.service.start();CHECK(trial.im==settled&&trial.events.size()==writes);}
            for(size_t cut2=1;cut2<=writes;cut2++){
                auto t=snapshot;t.cut=cut2;
                try{Usb r(t,3);(void)r.service.start();CHECK(false);}catch(const PowerLost&){}
                t.held=false;t.cut=0;const auto old=t.im;
                Usb r(t,4);
                if(r.service.start()==mu::Code::Ok)roles(t,baseline,whole,expected);
                else {CHECK(t.im==old);sameUnrelated(t,baseline);}
                ++repeat;
            }
        }
        CHECK(recovered+blocked==count&&recovered>0&&blocked>0&&repeat>0);
        std::printf("PASS %s cuts=%zu recovered=%u quarantined=%u repeat=%u\n",whole?"delete_photo":"delete_edit",count,recovered,blocked,repeat);
    }
    {
        auto m=baseline;Usb u(m,2);CHECK(u.service.start()==mu::Code::Ok);u.caps();
        const auto old=u.inspect();m.im.files[original]="different file";const auto changed=m.im;
        auto result=u.plan(old,"delete_photo");
        CHECK(!has(result,R"("state":"READY")")&&m.im==changed);
        std::puts("PASS stale selected bytes do not mutate");
    }
    {
        auto m=baseline;Usb u(m,2);CHECK(u.service.start()==mu::Code::Ok);u.caps();
        const auto p=u.plan(u.inspect(),"delete_edit");
        m.now=120;auto end=m.im;
        CHECK(has(u.req(Usb::commit(p)),"EXPIRED")&&m.im==end);
        std::puts("PASS expired authority cannot mutate");
    }
    {
        auto m=baseline;Usb u(m,2);CHECK(u.service.start()==mu::Code::Ok);u.caps();
        const auto p=u.plan(u.inspect(),"delete_edit");
        auto end=m.im;u.wire.set_session(0);u.caps(2);
        CHECK(!has(u.req(Usb::commit(p),2),R"("state":"DONE")")&&m.im==end);
        std::puts("PASS disconnect revokes a prepared delete");
    }
    for(unsigned i=0;i<5;++i){
        auto m=baseline;
        if(i==0)m.qualify=false;
        if(i==1)m.loseWitness=true;
        if(i==2)m.im.files[private_dir+"/FOREIGN.BIN"]="alien";
        if(i==3)m.im.files[album+"/MYLO_000031.CAP"]="legacy";
        if(i==4)m.cid[0]++;
        const auto end=m.im;
        Usb u(m,3);
        CHECK(u.service.start()!=mu::Code::Ok&&m.im==end&&has(u.caps(),"\"photo_mutations\":0"));
    }
    std::puts("PASS qualification, missing witness, foreign private, legacy marker, wrong card fail closed");
    {
        auto m=baseline;Usb u(m,2);CHECK(u.service.start()==mu::Code::Ok);u.caps();
        const auto p=u.plan(u.inspect(),"delete_edit");
        const auto unchanged=m.im;
        ++m.catalogEpoch;
        CHECK(!has(u.req(Usb::commit(p)),R"("state":"DONE")")&&m.im==unchanged&&m.events.empty());
        std::puts("PASS external catalogue epoch change denies identical-byte ABA");
    }
    {
        auto m=baseline;Usb u(m,2);CHECK(u.service.start()==mu::Code::Ok);u.caps();
        m.im.files[album+"/MYLO_000031_EDIT_0002.JPG"]="legacy inactive";
        const auto end=m.im;
        CHECK(has(u.inspect(),"CONFLICT")&&m.im==end&&m.events.empty());
        std::puts("PASS duplicate legacy edit blocks only that group's wire inspection");
    }
    {
        auto m=baseline;Usb u(m,2);CHECK(u.service.start()==mu::Code::Ok);u.caps();
        const auto selected=u.inspect();m.spare=false;const auto end=m.im;
        CHECK(has(u.plan(selected,"delete_edit"),"NO_SPACE")&&m.im==end);
        std::puts("PASS low resource rejects before writing");
    }
    {
        auto m=baseline;transact(m,true);
        auto count=m.events.size();
        for(size_t i=1;i<=count;++i){
            auto trial=baseline;trial.swap=i;
            CHECK(!has(transact(trial,true),R"("state":"DONE")"));
            CHECK(trial.events.size()==i);
            sameUnrelated(trial,baseline);
        }
        std::printf("PASS lease loss prevents subsequent writes at %zu ports\n",count);
    }
}