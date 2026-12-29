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
    static constexpr bool supportsPut=true;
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
    bool room(uint64_t bytes){return check()&&spare&&bytes<=16777216+4096;}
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
        CHECK(path.rfind(private_dir+"/B",0)==0||path.rfind(private_dir+"/S",0)==0);
        if(!point("unlink.before")||im.files.erase(path)!=1)return false;
        return point("unlink.after");
    }
    bool appendStage(const string& path,size_t offset,const string& data,uint64_t limit){
        CHECK(path.rfind(private_dir+"/S",0)==0&&data.size()<=3072);
        if(!point("stage.before"))return false;
        auto it=im.files.find(path);
        if(offset==0){if(it!=im.files.end())return false;it=im.files.emplace(path,string{}).first;}
        if(it==im.files.end()||it->second.size()!=offset||data.size()>limit-offset)return false;
        it->second+=data;return point("stage.after");
    }
    bool equalStage(const string& path,size_t offset,const string& data,uint64_t limit){
        if(!check()||!im.files.count(path))return false;const auto& s=im.files.at(path);
        return s.size()<=limit&&offset<=s.size()&&data.size()<=s.size()-offset&&s.compare(offset,data.size(),data)==0;
    }
    bool jpegStage(const string& path,uint64_t size){
        if(!check()||!im.files.count(path)||im.files.at(path).size()!=size)return false;
        const auto& s=im.files.at(path);return bool(mylo::decode_jpeg(std::vector<uint8_t>(s.begin(),s.end())));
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

// Separate test-first PUT cases; existing delete matrix is unchanged.
static string jpeg(){
    static const char hex[]="ffd8ffe000104a46494600010100000100010000ffdb004300080606070605080707070909080a0c140d0c0b0b0c1912130f141d1a1f1e1d1a1c1c20242e2720222c231c1c2837292c30313434341f27393d38323c2e333432ffc0000b080001000101011100ffc40014000100000000000000000000000000000000ffc40014100100000000000000000000000000000000ffda0008010100003f003fffd9";
    string out;auto d=[](char c){return c<='9'?c-'0':c-'a'+10;};for(size_t i=0;i<sizeof(hex)-1;i+=2)out+=char((d(hex[i])<<4)|d(hex[i+1]));return out;
}
static string b64(const string& s){
    const string a="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";string out;
    for(size_t i=0;i<s.size();i+=3){unsigned x=unsigned(uint8_t(s[i]))<<16;unsigned n=std::min<size_t>(3,s.size()-i);
        if(n>1)x|=unsigned(uint8_t(s[i+1]))<<8;if(n>2)x|=uint8_t(s[i+2]);
        out+=a[(x>>18)&63];out+=a[(x>>12)&63];out+=n>1?a[(x>>6)&63]:'=';out+=n>2?a[x&63]:'=';}
    return out;
}
static string putPrepare(Usb& u,Media& m,const string& bytes,const string& inspection,const string& expectedSha={},uint64_t expectedSize=UINT64_MAX){
    const bool prior=m.im.files.count(edit);auto sha=expectedSha.empty()?(prior?hash(m.im.files.at(edit)):"none"):expectedSha;
    auto size=expectedSize==UINT64_MAX?(prior?m.im.files.at(edit).size():0):expectedSize;
    return R"({"op":"photo_put_prepare","source_id":")"+source+R"(","number":31,"mount_id":")"+field(inspection,"mount_id")+
        R"(","revision":")"+field(inspection,"revision")+R"(","original_sha256":")"+field(inspection,"original_sha256")+
        R"(","original_size":)"+std::to_string(m.im.files.at(original).size())+R"(,"expected_edit_sha256":")"+sha+
        R"(","expected_edit_size":)"+std::to_string(size)+R"(,"jpeg_sha256":")"+hash(bytes)+R"(","jpeg_size":)"+std::to_string(bytes.size())+"}";
}
static string putChunk(const string& p,size_t offset,const string& data){
    return R"({"op":"photo_put_chunk","op_id":")"+field(p,"op_id")+R"(","digest":")"+field(p,"digest")+R"(","token":")"+field(p,"token")+
        R"(","offset":)"+std::to_string(offset)+R"(,"data_b64":")"+data+"\"}";
}
static string abortPut(const string& p){
    return R"({"op":"photo_abort","op_id":")"+field(p,"op_id")+R"(","digest":")"+field(p,"digest")+R"(","token":")"+field(p,"token")+"\"}";
}
static void putNegotiate(Usb& u){
    CHECK(has(u.caps(),R"("photo_mutations":1)")&&!has(u.caps(),"put_edit"));
    const auto c=u.req(R"({"op":"photo_put_caps"})");CHECK(has(c,R"("photo_put":1)")&&has(c,R"("max_bytes":16777216)")&&has(c,R"("chunk_bytes":480)"));
}
static bool originalSame(const Media& a,const Media& b){
    return a.im.files.at(original)==b.im.files.at(original)&&a.im.files.at(date)==b.im.files.at(date)&&a.im.files.at(other)==b.im.files.at(other)&&
        a.im.files.at("/MYLO.ID")==b.im.files.at("/MYLO.ID")&&a.im.files.at("/README")==b.im.files.at("/README");
}
static void checkPut(const Media& m,const Media& base,const string& payload,bool success){
    CHECK(originalSame(m,base));
    for(const auto& [n,bytes]:m.im.files)CHECK(n.rfind(private_dir+"/S",0)!=0&&n.rfind(private_dir+"/B",0)!=0);
    if(success){
        CHECK(m.im.files.at(edit)==payload&&!m.im.files.count(editDate));
        mu::Group g;g[mu::Original]={m.im.files.at(original).size(),hash(m.im.files.at(original))};g[mu::Edit]={payload.size(),hash(payload)};
        CHECK(dp::metadata(m.im.files.at(meta),source,31,g));
    }else for(const auto& n:{edit,meta,editDate})CHECK(m.im.files.count(n)==base.im.files.count(n)&&(!m.im.files.count(n)||m.im.files.at(n)==base.im.files.at(n)));
}
static string putOnce(Media& m,const string& payload,bool inspectErrors=false){
    Usb u(m,2);CHECK(u.service.start()==mu::Code::Ok);putNegotiate(u);const auto i=u.inspect();CHECK(has(i,"original_sha256"));
    const auto pre=m.im;
    if(inspectErrors){
        CHECK(has(u.req(putPrepare(u,m,payload,i,string(64,'f'),m.im.files.count(edit)?m.im.files.at(edit).size():1)),"STALE")&&m.im==pre);
        CHECK(!has(u.req(putPrepare(u,m,payload,i,{},123)),R"("ok":true)")&&m.im==pre);
        CHECK(has(u.plan(i,"put_edit"),"INVALID")&&m.im==pre);
    }
    auto plan=u.req(putPrepare(u,m,payload,i));if(!has(plan,R"("state":"RECEIVING")"))return plan;
    CHECK(has(plan,R"("next_offset":0)")&&has(u.status(plan,1),R"("state":"RECEIVING")"));
    auto first=payload.substr(0,20);auto ack=u.req(putChunk(plan,0,b64(first)));
    if(!has(ack,R"("state":"RECEIVING")"))return ack;
    CHECK(has(ack,R"("next_offset":20)"));
    if(inspectErrors){
        CHECK(has(u.req(putChunk(plan,0,"AB==")),"INVALID"));
        CHECK(has(u.req(putChunk(plan,21,b64(first))),"BAD_OFFSET"));
        auto prior=m.im;auto writes=m.events.size();
        CHECK(has(u.req(putChunk(plan,0,b64(first))),R"("next_offset":20)")&&m.im==prior&&m.events.size()==writes);
        CHECK(has(u.req(putChunk(plan,0,b64(string(20,'x')))),"BAD_OFFSET")&&m.im==prior);
        CHECK(has(u.req(Usb::commit(plan,false)),"FORBIDDEN")&&m.im==prior);
        CHECK(has(u.req(Usb::commit(plan)),"BAD_OFFSET")&&m.im==prior);
    }
    for(size_t at=20;at<payload.size();){const auto n=std::min<size_t>(480,payload.size()-at);ack=u.req(putChunk(plan,at,b64(payload.substr(at,n))));at+=n;
        if(!has(ack,R"("ok":true)"))return ack;
        CHECK(has(ack,"\"next_offset\":"+std::to_string(at)));
        CHECK(has(ack,at==payload.size()?R"("state":"READY")":R"("state":"RECEIVING")"));
    }
    // No publication until confirmed commit.
    for(const auto& n:{original,date,other,edit,meta,editDate})CHECK(m.im.files.count(n)==pre.files.count(n)&&(!m.im.files.count(n)||m.im.files.at(n)==pre.files.at(n)));
    auto done=u.req(Usb::commit(plan));if(!has(done,R"("state":"DONE")"))return done;
    const auto after=m.im;const auto writes=m.events.size();
    CHECK(u.status(plan,2)==done&&m.im==after&&m.events.size()==writes);
    CHECK(has(u.req(Usb::commit(plan),2),"UPGRADE_REQUIRED")&&m.im==after&&m.events.size()==writes);
    return done;
}
static void putTests(){
    const auto bytes=jpeg();CHECK(!mylo::decode_jpeg(std::vector<uint8_t>(bytes.begin(),bytes.end())).image.pixels.empty());
    for(bool existing:{false,true}){
        auto base=seed();if(!existing){base.im.files.erase(edit);base.im.files.erase(meta);base.im.files.erase(editDate);}auto goal=base;
        const auto successful=putOnce(goal,bytes,true);if(!has(successful,R"("state":"DONE")"))std::cerr<<successful<<'\n';
        CHECK(has(successful,R"("state":"DONE")"));checkPut(goal,base,bytes,true);
        Usb reloaded(goal,3);CHECK(reloaded.service.start()==mu::Code::Ok);checkPut(goal,base,bytes,true);
        std::cout<<"PASS PUT "<<(existing?"replace":"create")<<" exact source/active hash/size, duplicate/gap rejection, preview/commit/status and immutable original\n";
        auto complete=base;CHECK(has(putOnce(complete,bytes),R"("state":"DONE")"));const auto count=complete.events.size();
        unsigned recovered=0,blocked=0,repeat=0;
        for(size_t cut=1;cut<=count;++cut){auto m=base;m.cut=cut;try{putOnce(m,bytes);CHECK(false);}catch(const PowerLost&){}
            m.held=false;m.cut=0;m.events.clear();auto stopped=m;const auto committed=sealedCommit(stopped);
            {Usb r(m,3);if(r.service.start()==mu::Code::Ok){checkPut(m,base,bytes,committed);++recovered;}
             else{CHECK(m.im==stopped.im&&originalSame(m,base));++blocked;}}
            const auto writes=m.events.size();const auto settled=m.im;{Usb r(m,4);(void)r.service.start();CHECK(m.im==settled&&m.events.size()==writes);}
            for(size_t cut2=1;cut2<=writes;++cut2){auto z=stopped;z.cut=cut2;try{Usb r(z,3);(void)r.service.start();CHECK(false);}catch(const PowerLost&){}
                z.held=false;z.cut=0;const auto before=z.im;Usb r(z,4);
                if(r.service.start()==mu::Code::Ok)checkPut(z,base,bytes,committed);else CHECK(z.im==before&&originalSame(z,base));++repeat;}
        }
        CHECK(recovered+blocked==count&&recovered&&blocked&&repeat);
        for(size_t lost=1;lost<=count;++lost){auto m=base;m.swap=lost;CHECK(!has(putOnce(m,bytes),R"("state":"DONE")"));CHECK(m.events.size()==lost&&originalSame(m,base));}
        std::cout<<"PASS PUT cut matrix "<<(existing?"replace":"create")<<" cuts="<<count<<" recovered="<<recovered<<" quarantined="<<blocked<<" repeat="<<repeat<<" mount loss="<<count<<'\n';
    }
    // Abort, expiration, bad JPEG/hash and access invalidation before commit.
    for(int test=0;test<5;++test){auto base=seed(),m=base;Usb u(m,2);CHECK(u.service.start()==mu::Code::Ok);putNegotiate(u);
        const string data=test==3?string("invalidjpeg"):bytes;const auto plan=u.req(putPrepare(u,m,data,u.inspect()));CHECK(has(plan,"RECEIVING"));
        if(test==3){CHECK(has(u.req(putChunk(plan,0,b64(data))),"BAD_JPEG"));}
        else if(test==4){CHECK(has(u.req(putChunk(plan,0,b64(string(data.size(),'x')))),"BAD_HASH"));}
        else{CHECK(has(u.req(putChunk(plan,0,b64(data.substr(0,20)))),"RECEIVING"));
            if(test==0)CHECK(has(u.req(abortPut(plan)),"ABORTED"));
            if(test==1){m.now=120;CHECK(u.wire.poll()==mu::Code::Expired);}
            if(test==2)CHECK(u.wire.set_session(0)==mu::Code::Ok);
        }
        checkPut(m,base,bytes,false);
    }
    std::puts("PASS PUT abort/timeout/disconnect/bad JPEG/bad SHA preserve old frame");
    // Same rendered bytes: retain original, avoid replacing identical EDIT/M02.
    {
        auto base=seed();base.im.files[edit]=bytes;base.im.files[meta]=R"({"version":1,"source_id":")"+source+R"(","number":31,"original_sha256":")"+hash(base.im.files.at(original))+R"(","edit_sha256":")"+hash(bytes)+R"(","recipe":null})";
        auto m=base;CHECK(has(putOnce(m,bytes),R"("state":"DONE")"));checkPut(m,base,bytes,true);
        std::puts("PASS identical rendered bytes do not replace original or duplicate active EDIT");
    }
    // Defense in depth: observe legitimate preimage drift between upload and commit.
    {
        auto base=seed(),m=base;Usb u(m,2);CHECK(u.service.start()==mu::Code::Ok);putNegotiate(u);
        auto p=u.req(putPrepare(u,m,bytes,u.inspect()));CHECK(has(p,"RECEIVING"));
        CHECK(has(u.req(putChunk(p,0,b64(bytes))),R"("state":"READY")"));
        m.im.files[edit]="external drift";m.im.files[meta]=R"({"version":1,"source_id":")"+source+R"(","number":31,"original_sha256":")"+hash(m.im.files.at(original))+R"(","edit_sha256":")"+hash(m.im.files.at(edit))+R"(","recipe":null})";
        auto drift=m.im;auto writes=m.events.size();CHECK(has(u.req(Usb::commit(p)),"STALE")&&m.im==drift&&m.events.size()==writes&&originalSame(m,base));
        std::puts("PASS changed active EDIT after READY refuses commit without mutation");
    }
}

// PC-only prototype acceptance: typed old/fast sessions over MYL1 and the
// actual cbe5abc0 recovery Storage/Service, backed by memory-only fake medium.
static void fastCapsTest(){auto m=seed();Usb u(m,2);CHECK(u.service.start()==mu::Code::Ok);putNegotiate(u);const auto cap=u.req(R"({"op":"photo_put_caps"})");CHECK(has(cap,R"("fast_chunk_bytes":3072)")&&has(cap,R"("fast_request_bytes":4352)")&&has(cap,R"("fast_protocol":"put-json-v2")"));}
#ifdef TEST_FAST
#include "../firmware/direct_wire.hpp"
#include "../firmware/photo_delete_dispatch.hpp"
#include <chrono>
namespace dd=mylo::delete_dispatch;
struct BenchEngine{
    Usb u;bool live=true;explicit BenchEngine(Media& m):u(m,2){CHECK(u.service.start()==mu::Code::Ok);}
    bool attached(){return live;}
    void detach(){live=false;}
    mu::Code set_session(uint64_t owner){return u.wire.set_session(owner);}
    mu::Code poll(){return u.wire.poll();}
    string request(uint64_t owner,std::string_view s){return u.wire.request(owner,s);}
};
struct BenchSignal{Media& m;unsigned changed=0,uncertain=0;uint64_t seconds(){return m.now;}bool onWorker(){return true;}string token(){return string(32,'d');}void catalogueChanged(){++changed;}void storageUncertain(){++uncertain;}};
struct FrameSink{std::vector<uint8_t> data;int availableForWrite()const{return 1024;}size_t write(const uint8_t* b,size_t n){data.insert(data.end(),b,b+n);return n;}};
struct Bench{
    BenchEngine e;BenchSignal sig;dd::Dispatcher<BenchEngine,BenchSignal> d;
    unsigned commands=0,rxFrames=0;size_t totalBytes=0,maxRequest=0;
    explicit Bench(Media& m):e(m),sig{m},d(e,sig){CHECK(d.select(dd::Surface::Cdc,1));}
    string req(const string& s,bool corrupt=false){
        mylo::direct::Wire tx,rx;FrameSink sink;CHECK(tx.send(77,s.data(),s.size(),1));while(tx.busy())CHECK(tx.pump(sink,1,1024));
        if(corrupt)sink.data.back()^=1;bool ready=false;
        ++commands;totalBytes+=sink.data.size()+14;maxRequest=std::max(maxRequest,s.size());
        for(auto c:sink.data){if(rx.feed(c,1,d.extendedReady()))ready=true;if(rx.errors())break;}
        if(!ready){CHECK(!rx.receiving());return "REJECTED_FRAME";}
        ++rxFrames;auto answer=d.cdc(1,{rx.request(),rx.request_size()});totalBytes+=answer.size()+16;return answer;
    }
    void negotiate(){CHECK(has(req(R"({"op":"photo_caps"})"),R"("photo_mutations":1)"));auto c=req(R"({"op":"photo_put_caps"})");CHECK(has(c,R"("chunk_bytes":480)")&&has(c,R"("fast_chunk_bytes":3072)"));}
    string inspect(){return req(R"({"op":"photo_inspect","source_id":")"+source+R"(","number":31})");}
};
static string fastOp(string s,const char* old,const char* replacement){auto p=s.find(old);CHECK(p!=string::npos);s.replace(p,std::strlen(old),replacement);return s;}
static string synthetic(size_t length){const auto bytes=jpeg();CHECK(length>=bytes.size());string out=bytes.substr(0,2);size_t left=length-bytes.size();
 while(left){size_t n=std::min<size_t>(left,65537);if(left-n&&left-n<4)n-=4-(left-n);CHECK(n>=4);unsigned field=n-2;out+=char(0xff);out+=char(0xef);out+=char(field>>8);out+=char(field);out.append(n-4,'X');left-=n;}
 out+=bytes.substr(2);CHECK(out.size()==length);return out;}
static Image benchTransfer(const string& payload,bool fast){
    auto base=seed(),m=base;Bench b(m);b.negotiate();auto facts=b.inspect();auto command=putPrepare(b.e.u,m,payload,facts);
    if(fast)command=fastOp(command,"photo_put_prepare","photo_put_prepare2");
    const auto plan=b.req(command);CHECK(has(plan,"RECEIVING")&&b.d.extendedReady()==fast);
    if(fast)CHECK(has(plan,R"("fast_chunk_bytes":3072)")&&has(plan,R"("fast_request_bytes":4352)"));
    const auto start=std::chrono::steady_clock::now();size_t chunks=0,at=0;auto bytesBefore=b.totalBytes;auto cmdBefore=b.commands;
    while(at<payload.size()){
        const auto n=std::min<size_t>(fast?3072:480,payload.size()-at);auto command=putChunk(plan,at,b64(payload.substr(at,n)));
        if(fast)command=fastOp(command,"photo_put_chunk","photo_put_chunk2");
        auto ack=b.req(command);at+=n;++chunks;
        if(!has(ack,"\"next_offset\":"+std::to_string(at)))std::cerr<<ack<<" at "<<at<<'\n';
        CHECK(has(ack,"\"next_offset\":"+std::to_string(at))&&has(ack,at==payload.size()?"READY":"RECEIVING"));
    }
    const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    const auto stageWrites=std::count(m.events.begin(),m.events.end(),"stage.after");CHECK(stageWrites==chunks+1); // final M02 separately staged
    CHECK(b.commands-cmdBefore==chunks);
    CHECK(has(b.req(Usb::commit(plan)),"DONE")&&b.sig.changed==1&&!b.d.extendedReady());checkPut(m,base,payload,true);
    std::cout<<"BENCH "<<(fast?"fast":"legacy")<<" bytes="<<payload.size()<<" chunks="<<chunks<<" stage_appends="<<stageWrites<<" framed_bytes="<<b.totalBytes-bytesBefore<<" max_request="<<b.maxRequest<<" pc_mock_ms="<<ms<<" pc_mock_Bps="<<payload.size()*1000/ms<<'\n';
    return m.im;
}
static Image receivingSnapshot(const string& payload,bool fast,size_t until){
    auto m=seed();Bench b(m);b.negotiate();auto command=putPrepare(b.e.u,m,payload,b.inspect());if(fast)command=fastOp(command,"photo_put_prepare","photo_put_prepare2");
    auto plan=b.req(command);CHECK(has(plan,"RECEIVING"));size_t at=0;
    while(at<until){const auto n=std::min<size_t>(fast?3072:480,until-at);auto command=putChunk(plan,at,b64(payload.substr(at,n)));if(fast)command=fastOp(command,"photo_put_chunk","photo_put_chunk2");
        at+=n;CHECK(has(b.req(command),"\"next_offset\":"+std::to_string(at)));}
    // Drop volatile objects without cancellation to represent abrupt reset.
    return m.im;
}
static void fastGuards(){
    const auto payload=synthetic(3100);auto base=seed(),m=base;Bench b(m);b.negotiate();auto facts=b.inspect();
    auto p=b.req(putPrepare(b.e.u,m,payload,facts));CHECK(!b.d.extendedReady());const auto before=m.im;
    auto command=fastOp(putChunk(p,0,b64(payload.substr(0,3072))),"photo_put_chunk","photo_put_chunk2");
    CHECK(b.req(command)=="REJECTED_FRAME"&&m.im==before);
    CHECK(has(b.req(fastOp(putChunk(p,0,b64(payload.substr(0,20))),"photo_put_chunk","photo_put_chunk2")),"FORBIDDEN")&&m.im==before);
    CHECK(has(b.req(abortPut(p)),"ABORTED"));checkPut(m,base,payload,false);
    auto p2=b.req(fastOp(putPrepare(b.e.u,m,payload,b.inspect()),"photo_put_prepare","photo_put_prepare2"));CHECK(b.d.extendedReady());
    const auto staged=m.im;auto large=fastOp(putChunk(p2,0,b64(payload.substr(0,3072))),"photo_put_chunk","photo_put_chunk2");
    CHECK(b.req(large,true)=="REJECTED_FRAME"&&m.im==staged);
    // Same physical pc_session policy: CRC errors revoke owner. No replay on new session.
    b.d.disconnect(dd::Surface::Cdc);CHECK(!b.d.extendedReady());checkPut(m,base,payload,false);
    CHECK(b.d.select(dd::Surface::Cdc,2)&&!b.d.extendedReady());
    std::cout<<"PASS v2 requires fast prep on same session, CRC and extension boundary, old/ordinary modes cannot send large chunk\n";
}
static string fastCutOnce(Media& m,const string& payload){
    Bench b(m);b.negotiate();auto plan=b.req(fastOp(putPrepare(b.e.u,m,payload,b.inspect()),"photo_put_prepare","photo_put_prepare2"));
    if(!has(plan,"RECEIVING"))return plan;
    for(size_t at=0;at<payload.size();){auto n=std::min<size_t>(3072,payload.size()-at);
        auto ack=b.req(fastOp(putChunk(plan,at,b64(payload.substr(at,n))),"photo_put_chunk","photo_put_chunk2"));
        if(!has(ack,R"("ok":true)"))return ack;at+=n;CHECK(has(ack,"\"next_offset\":"+std::to_string(at)));}
    return b.req(Usb::commit(plan));
}
template<class Run> static void routeCutMatrix(Run run,const char* label){const auto payload=synthetic(6400);
 for(bool replace:{false,true}){
    auto base=seed();if(!replace){base.im.files.erase(edit);base.im.files.erase(meta);base.im.files.erase(editDate);}
    auto complete=base;CHECK(has(run(complete,payload),R"("state":"DONE")"));checkPut(complete,base,payload,true);
    const auto count=complete.events.size();unsigned recovered=0,blocked=0,repeat=0;
    for(size_t cut=1;cut<=count;++cut){auto m=base;m.cut=cut;try{run(m,payload);CHECK(false);}catch(const PowerLost&){}
        m.held=false;m.cut=0;m.events.clear();auto stopped=m;const auto committed=sealedCommit(stopped);
        {Usb r(m,3);if(r.service.start()==mu::Code::Ok){checkPut(m,base,payload,committed);++recovered;}
         else{CHECK(m.im==stopped.im&&originalSame(m,base));++blocked;}}
        const auto settled=m.im;const auto writes=m.events.size();{Usb r(m,4);(void)r.service.start();CHECK(m.im==settled&&m.events.size()==writes);}
        for(size_t cut2=1;cut2<=writes;++cut2){auto z=stopped;z.cut=cut2;try{Usb r(z,3);(void)r.service.start();CHECK(false);}catch(const PowerLost&){}
            z.held=false;z.cut=0;const auto before=z.im;Usb r(z,4);
            if(r.service.start()==mu::Code::Ok)checkPut(z,base,payload,committed);else CHECK(z.im==before&&originalSame(z,base));++repeat;}
    }
    CHECK(recovered+blocked==count&&recovered&&blocked&&repeat);
    for(size_t lost=1;lost<=count;++lost){auto m=base;m.swap=lost;CHECK(!has(run(m,payload),R"("state":"DONE")"));CHECK(m.events.size()==lost&&originalSame(m,base));}
    std::cout<<"PASS "<<label<<" cut matrix "<<(replace?"replace":"create")<<" cuts="<<count<<" recovered="<<recovered<<" quarantined="<<blocked<<" repeat="<<repeat<<" mount loss="<<count<<'\n';
 }
}
#endif


static void httpMobilePut(bool replace){
 auto base=seed();if(!replace){base.im.files.erase(edit);base.im.files.erase(meta);base.im.files.erase(editDate);}auto m=base;BenchEngine e(m);BenchSignal sig{m};dd::Dispatcher<BenchEngine,BenchSignal> d(e,sig);
 CHECK(d.select(dd::Surface::Http,1));
 auto rq=[&](const string& action,const string& body,const string& session="",bool origin=true,bool post=true,bool json=true){auto r=d.http({action,body,session,post,origin,json});return r;};
 auto cap=rq("caps","{}");CHECK(cap.status==200&&has(cap.json,R"("photo_mutations":1)"));const auto token=field(cap.json,"session_id");
 CHECK(rq("put_caps","{}",token,false).status==403);CHECK(rq("put_caps","{}","bad").status==403);
 CHECK(rq("put_caps","{}",token,true,false).status==405);CHECK(rq("put_caps","{}",token,true,true,false).status==415);
 CHECK(rq("put_prepare","{}",token).status==404&&rq("put_chunk","{}",token).status==404);CHECK(!d.extendedReady());
 auto pc=rq("put_caps","{}",token);CHECK(pc.status==200&&has(pc.json,R"("fast_chunk_bytes":3072)"));
 auto info=rq("inspect",R"({"source_id":")"+source+R"(","number":31})",token);CHECK(info.status==200);
 const auto payload=synthetic(6680);string cmd=putPrepare(e.u,m,payload,info.json);const auto clean=[](const string& wire){auto pos=wire.find(',');CHECK(pos!=string::npos);return "{"+wire.substr(pos+1);};
 CHECK(rq("put_chunk2",string(4353,'X'),token).status==413);CHECK(rq("put_prepare2",string(1025,'X'),token).status==413);
 auto plan=rq("put_prepare2",clean(cmd),token);CHECK(plan.status==200&&has(plan.json,"RECEIVING")&&has(plan.json,R"("fast_chunk_bytes":3072)"));
 CHECK(!d.extendedReady());CHECK(has(rq("caps","{}").json,"BUSY"));
 CHECK(rq("put_chunk2",clean(putChunk(plan.json,0,b64(payload.substr(0,3072)))),string(32,'c')).status==403);
 CHECK(rq("put_chunk2",clean(putChunk(plan.json,1,b64(payload.substr(0,3072)))),token).status==400);
 size_t at=0;while(at<payload.size()){const auto piece=payload.substr(at,3072);auto r=rq("put_chunk2",clean(putChunk(plan.json,at,b64(piece))),token);CHECK(r.status==200);at+=piece.size();CHECK(has(r.json,at==payload.size()?"READY":"RECEIVING"));}
 CHECK(originalSame(m,base)&&(replace?m.im.files.at(edit)==base.im.files.at(edit):!m.im.files.count(edit)));
 const auto committed=rq("commit",clean(Usb::commit(plan.json)),token);CHECK(committed.status==200&&has(committed.json,"DONE"));CHECK(sig.changed==1&&m.im.files.at(edit)==payload&&originalSame(m,base));
 const auto finished=m.im;auto status=rq("status",R"({"source_id":")"+source+R"(","op_id":")"+field(plan.json,"op_id")+R"(","digest":")"+field(plan.json,"digest")+R"("})",token);CHECK(status.status==200&&has(status.json,"DONE")&&finished==m.im);
 CHECK(!d.extendedReady());CHECK(d.select(dd::Surface::Cdc,2));CHECK(rq("put_caps","{}",token).status==403);
 std::puts("PASS mobile exact origin/session bounded PUT v2 -> unchanged original, exact EDIT and receipt; CDC separate");
}

#include "mylo/http_delete_body.hpp"
static void inputFence(){
 using namespace mylo::http_delete_input;
 size_t n=0;CHECK(bodyLimit("/api/v1/photos/put_chunk2")==4352);
 for(auto p:{"/api/v1/photos/put_prepare2","/api/v1/photos/commit","/api/v1/photos/prepare","/api/v1/photos/put_chunk2?x=1","/api/v1/photos/put_chunk2/"})CHECK(bodyLimit(p)==1024);
 CHECK(!length("1025",n)&&length("4352",n,4352)&&n==4352&&!length("4353",n,4352)&&!length("0435",n,4352)&&!length("-1",n,4352)&&!length("2000",n,2000));
 struct Bytes{size_t remaining;int available(){return remaining?1:0;}int read(){--remaining;return 'X';}};
 Bytes b{4352};std::array<char,4353> out{};uint32_t ticks=0;auto clock=[&](){return ticks;};auto pause=[&](){++ticks;};
 CHECK(body(b,out.data(),4352,0,clock,pause,4352)&&!b.remaining&&out[4352]==0);
 Bytes c{4352};CHECK(!body(c,out.data(),4352,0,clock,pause)&&c.remaining==4352);
 HeaderFence f;CHECK(f.accept("Content-Length")&&!f.accept("content-length"));
 std::puts("PASS exact HTTP path bounded before allocation, strict body and duplicate header fence");
}
static string httpCutOnce(Media& m,const string& bytes){
 BenchEngine e(m);BenchSignal sig{m};dd::Dispatcher<BenchEngine,BenchSignal> d(e,sig);CHECK(d.select(dd::Surface::Http,1));
 auto cap=d.http({"caps","{}","",true,true,true});if(!has(cap.json,R"("photo_mutations":1)"))return cap.json;
 const auto lease=field(cap.json,"session_id");auto req=[&](const string& op,const string& body){return d.http({op,body,lease,true,true,true}).json;};
 auto pc=req("put_caps","{}");if(!has(pc,R"("photo_put":1)"))return pc;
 auto info=req("inspect",R"({"source_id":")"+source+R"(","number":31})");if(!has(info,"READY"))return info;
 const auto clean=[](const string& w){return "{"+w.substr(w.find(',')+1);};
 auto plan=req("put_prepare2",clean(putPrepare(e.u,m,bytes,info)));if(!has(plan,"RECEIVING"))return plan;
 for(size_t at=0;at<bytes.size();){auto n=std::min<size_t>(3072,bytes.size()-at);auto ack=req("put_chunk2",clean(putChunk(plan,at,b64(bytes.substr(at,n)))));if(!has(ack,R"("ok":true)"))return ack;at+=n;CHECK(has(ack,"\"next_offset\":"+std::to_string(at)));}
 return req("commit",clean(Usb::commit(plan)));
}
int main(){inputFence();httpMobilePut(false);httpMobilePut(true);fastGuards();routeCutMatrix(fastCutOnce,"CDC v2");routeCutMatrix(httpCutOnce,"HTTP v2");return 0;}

