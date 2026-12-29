#include "medium_fixture.hpp"
#include "mylo/photo_service.hpp"
#include "../firmware/direct_wire.hpp"
#include "../firmware/photo_delete_usb.hpp"
#include <string_view>
#include <vector>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

namespace api = mylo::delete_usb;
struct NamedDisk:Disk<3>{
    using Disk<3>::Disk;
    bool unexpected_name=false;
    string name(int i){
        constexpr const char* names[]={"MYLO_000031.JPG","MYLO_000031_EDIT_0001.JPG","MYLO_000031.M02",
            "MYLO_000031.JPG.date","MYLO_000031_EDIT_0001.JPG.date"};
        return unexpected_name? string("../unsafe.JPG"):string(names[i]);
    }
};
using Service=mu::PhotoService<NamedDisk>;
using Access=api::ServiceAccess<NamedDisk>;
using Port=api::Port<Access>;

struct Sink {
    std::vector<uint8_t> response;
    unsigned availableForWrite(){return 64;}
    size_t write(const uint8_t* p,size_t n){response.insert(response.end(),p,p+n);return n;}
};
static void le(std::vector<uint8_t>& out,uint32_t n){for(int i=0;i<4;++i){out.push_back(uint8_t(n));n>>=8;}}
static uint32_t from_le(const uint8_t* p){
    return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);
}
template<class T> string wire(T& port,uint64_t session,const string& json,bool corrupt=false){
    constexpr uint32_t sequence=42;
    mylo::direct::Wire pipe;
    std::vector<uint8_t> bytes{'M','Y','L','1'};
    le(bytes,sequence);le(bytes,json.size());
    le(bytes,pipe.crc32(json.data(),json.size())^uint32_t(corrupt));
    bytes.insert(bytes.end(),json.begin(),json.end());
    unsigned seen=0;
    string response;
    for(auto byte:bytes)if(pipe.feed(byte,1)){
        ++seen;response=port.request(session,{pipe.request(),pipe.request_size()});
    }
    if(corrupt){CHECK(!seen);return {};}
    CHECK(seen==1&&pipe.sequence()==sequence&&pipe.send(sequence,response.data(),response.size(),2));
    Sink sink;
    while(pipe.busy())CHECK(pipe.pump(sink,3,13)>0);
    CHECK(sink.response.size()==16+response.size());
    CHECK(string(sink.response.begin(),sink.response.begin()+4)=="MYL1");
    CHECK(from_le(sink.response.data()+4)==sequence);
    CHECK(from_le(sink.response.data()+8)==response.size());
    CHECK(from_le(sink.response.data()+12)==pipe.crc32(response.data(),response.size()));
    CHECK(string(sink.response.begin()+16,sink.response.end())==response);
    return response;
}
static string q(const string& x){return "\""+x+"\"";}
static string attr(const string& json,const char* key){
    const auto marker=q(key)+":\"";
    const auto start=json.find(marker);
    CHECK(start!=string::npos);
    auto from=start+marker.size();auto to=json.find('"',from);CHECK(to!=string::npos);
    return json.substr(from,to-from);
}
static bool has(const string& json,const string& s){return json.find(s)!=string::npos;}
static void state(const string& json,const char* expected){
    CHECK(has(json,"\"version\":1"));
    CHECK(has(json,"\"ok\":true"));
    CHECK(attr(json,"state")==expected);
}
static void err(const string& json,const char* expected){
    CHECK(has(json,"\"version\":1"));
    CHECK(has(json,"\"ok\":false"));
    CHECK(attr(json,"code")==expected);
}
static const string caps=R"({"op":"photo_caps"})";
static string inspect(const string& source){
    return R"({"op":"photo_inspect","number":31,"source_id":)"+q(source)+"}";
}
static string prepare(const string& view,const char* action){
    return R"({"op":"photo_prepare","action":)"+q(action)+R"(,"number":31,"source_id":)"
        +q(attr(view,"source_id"))+R"(,"mount_id":)"+q(attr(view,"mount_id"))
        +R"(,"original_sha256":)"+q(attr(view,"original_sha256"))+R"(,"revision":)"
        +q(attr(view,"revision"))+"}";
}
static string follow(const char* op,const string& plan,const string& last){
    return R"({"op":)"+q(op)+R"(,"op_id":)"+q(attr(plan,"op_id"))
        +R"(,"digest":)"+q(attr(plan,"digest"))+last;
}
static string commit(const string& plan,const string& confirmed="true"){
    return follow("photo_commit",plan,",\"token\":"+q(attr(plan,"token"))+",\"confirmed\":"+confirmed+"}");
}
static string cancel(const string& plan){
    return follow("photo_abort",plan,",\"token\":"+q(attr(plan,"token"))+"}");
}
static string status(const string& source,const string& plan){
    return follow("photo_status",plan,",\"source_id\":"+q(source)+"}");
}

struct Fixture{
    Rig r;
    NamedDisk d;
    Service service;
    Access access;
    Port port;
    explicit Fixture(bool edit=true):r(seed<3>(edit)),d(r,2),service(d),access(service),port(access){
        CHECK(service.start()==C::Ok);
    }
    string call(const string& request,uint64_t session=7){return wire(port,session,request);}
    string list(uint64_t session=7){
        auto r=call(caps,session);state(r,"READY");
        CHECK(has(r,"\"photo_mutations\":1")&&attr(r,"source_id")==d.source);
        r=call(inspect(d.source),session);state(r,"READY");return r;
    }
    string plan(const char* action,uint64_t session=7){
        const string p=call(prepare(list(session),action),session);state(p,"READY");return p;
    }
};
// Optional binary stdio peer for cross-language protocol smoke. No serial port,
// filesystem backing or physical storage: the default sealed fixture is RAM.
static int stdio_peer(bool disabled){
#if defined(_WIN32)
    if(_setmode(_fileno(stdin),_O_BINARY)<0||_setmode(_fileno(stdout),_O_BINARY)<0)return 4;
#endif
    Fixture f;
    api::Unavailable blocked;
    api::Port<api::Unavailable> product(blocked);
    mylo::direct::Wire link;
    uint64_t session=7;
    bool armed=false;
    char c;
    while(std::cin.get(c)){
        if(!link.receiving()&&!armed&&c=='X'){
            f.port.set_session(0);product.set_session(0);++session;link.reset();continue;
        }
        if(!link.receiving()&&c=='Z'){
            link.reset();armed=true;std::cout<<"MYLO/2 READY\n"<<std::flush;continue;
        }
        if(!armed)continue;
        const auto errors=link.errors();
        if(!link.feed(uint8_t(c),1)){
            if(link.errors()!=errors){
                f.port.set_session(0);product.set_session(0);armed=false;
            }
            continue;
        }
        armed=false;
        const std::string_view req(link.request(),link.request_size());
        auto response=disabled?product.request(session,req):f.port.request(session,req);
        if(!link.send(link.sequence(),response.data(),response.size(),1))return 5;
        Sink sink;
        while(link.busy())if(!link.pump(sink,1))return 6;
        std::cout.write(reinterpret_cast<const char*>(sink.response.data()),sink.response.size());
        std::cout.flush();
        if(!std::cout)return 7;
    }
    return 0;
}
int main(int argc,char** argv){
    if(argc==2&&string(argv[1])=="--wire-stdio")return stdio_peer(false);
    if(argc==2&&string(argv[1])=="--wire-stdio-unavailable")return stdio_peer(true);
    if(argc!=1)return 2;
    test("Actual unqualified product adapter never advertises or performs SD writes",[]{
        api::Unavailable access;
        api::Port<api::Unavailable> port(access);
        auto r=wire(port,7,caps);state(r,"UNAVAILABLE");
        CHECK(has(r,"\"photo_mutations\":0")&&attr(r,"code")=="RECOVERY_REQUIRED");
        err(wire(port,7,inspect(string(32,'a'))),"RECOVERY_REQUIRED");
        err(wire(port,0,caps),"FORBIDDEN");
    });
    test("Capabilities and verified identities are mandatory, canonical exact names and digests",[]{
        Fixture f;auto before=f.r.img;auto writes=f.r.meter.writes();
        err(f.call(inspect(f.d.source)),"UPGRADE_REQUIRED");
        auto view=f.list();CHECK(attr(view,"original_name")=="MYLO_000031.JPG");
        CHECK(attr(view,"edit_name")=="MYLO_000031_EDIT_0001.JPG");
        CHECK(attr(view,"original_sha256")==hashOf(f.r.img.sd.files[mu::Original]));
        CHECK(attr(view,"edit_sha256")==hashOf(f.r.img.sd.files[mu::Edit]));
        CHECK(mu::valid_hex(attr(view,"revision"),64));
        err(f.call(inspect(string(32,'b'))),"WRONG_CARD");
        f.d.unexpected_name=true;
        err(f.call(inspect(f.d.source)),"CONFLICT");
        CHECK(f.r.img==before&&f.r.meter.writes()==writes);
    });
    test("Other operations, path injection, duplicate keys, hidden values, malformed scalars do not mutate",[]{
        Fixture f;auto view=f.list();auto before=f.r.img;auto writes=f.r.meter.writes();
        auto valid=prepare(view,"delete_edit");
        for(auto bad:{valid.substr(0,valid.size()-1)+R"(,"path":"../MYLO_000031.JPG"})",
                      valid.substr(0,valid.size()-1)+R"(,"number":32})",
                      valid.substr(0,valid.size()-1)+R"(,"revision":"")"+"}",
                      prepare(view,"put_edit"),string(R"({"op":"photo_caps","op":"photo_commit"})"),
                      string(R"({"op":"photo_inspect","number":[31],"source_id":"abc"})"),
                      string(R"({"op":"photo_caps",})"),string(R"({"op":"photo_unknown"})"),
                      string(R"({"op":"photo_caps"})")+"x",
                      string(R"({"op":"photo_caps","x":true})"),
                      string(R"({"op":"photo_caps","x":false})"),
                      string(1025,'a')})err(f.port.request(7,bad),"INVALID");
        string leading=valid;leading.replace(leading.find("\"number\":31")+9,2,"031");
        err(f.call(leading),"INVALID");
        CHECK(wire(f.port,7,valid,true).empty());
        CHECK(f.r.img==before&&f.r.meter.writes()==writes);
    });
    test("Delete only the selected edit with exact counts and commit confirmation",[]{
        Fixture f;auto before=f.r.img;auto writes=f.r.meter.writes();
        auto p=f.plan("delete_edit");CHECK(has(p,"\"delete_jpegs\":1")&&has(p,"\"delete_sidecars\":2"));
        CHECK(f.r.img==before&&f.r.meter.writes()==writes);
        err(f.call(commit(p,"false")),"FORBIDDEN");
        err(f.call(commit(p,"\"true\"")),"INVALID");
        auto wrong=commit(p);wrong.replace(wrong.find(attr(p,"token")),32,string(32,'b'));
        err(f.call(wrong),"FORBIDDEN");
        auto mismatch=commit(p);mismatch.replace(mismatch.find(attr(p,"digest")),64,string(64,'b'));
        err(f.call(mismatch),"OP_MISMATCH");
        CHECK(f.r.img==before&&f.r.meter.writes()==writes);
        state(f.call(commit(p)),"DONE");auto done=f.r.img;auto doneWrites=f.r.meter.writes();
        CHECK(done.sd.files[mu::Original]==before.sd.files[mu::Original]);
        CHECK(done.sd.files[mu::OriginalDate]==before.sd.files[mu::OriginalDate]);
        CHECK(done.sd.files[mu::Edit].empty()&&done.sd.files[mu::Meta].empty()&&done.sd.files[mu::EditDate].empty());
        state(f.call(commit(p)),"DONE");state(f.call(status(f.d.source,p)),"DONE");
        CHECK(f.r.img==done&&f.r.meter.writes()==doneWrites);
    });
    test("Delete-photo explicitly covers original and all verified group roles",[]{
        for(bool edit:{false,true}){
            Fixture f(edit);auto p=f.plan("delete_photo");
            CHECK(has(p,edit?"\"delete_jpegs\":2":"\"delete_jpegs\":1"));
            CHECK(has(p,edit?"\"delete_sidecars\":3":"\"delete_sidecars\":1"));
            auto call=f.call(commit(p));state(call,"DONE");CHECK(has(call,"\"generation\":1"));
            for(const auto& file:f.r.img.sd.files)CHECK(file.empty());
        }
    });
    test("Cancel, link disconnect and expiry invalidate unconfirmed intent without a write",[]{
        for(unsigned i=0;i<3;++i){
            Fixture f;auto p=f.plan("delete_photo");auto before=f.r.img;auto writes=f.r.meter.writes();
            if(i==0)state(f.call(cancel(p)),"ABORTED");
            if(i==1)f.port.set_session(0);
            if(i==2){f.d.now=120;f.port.poll();}
            CHECK(f.r.img==before&&f.r.meter.writes()==writes);
            state(f.call(caps,8),"READY");
            err(f.call(commit(p),8),"FORBIDDEN");
            state(f.call(status(f.d.source,p),8),"ABORTED");
            CHECK(f.r.img==before&&f.r.meter.writes()==writes);
        }
    });
    test("Changed original at equal length or changed epoch/mount refuses delete",[]{
        for(unsigned i=0;i<4;++i){
            Fixture f;auto view=f.list();auto p=f.call(prepare(view,"delete_photo"));state(p,"READY");
            if(i==0)f.r.img.sd.files[mu::Original]="new";
            if(i==1)f.d.epoch++;
            if(i==2)f.d.mount=string(32,'b');
            if(i==3)f.r.img.sd.files[mu::Edit]="bad";
            auto before=f.r.img;auto writes=f.r.meter.writes();
            err(f.call(commit(p)),i==2?"WRONG_CARD":"STALE");
            CHECK(f.r.img==before&&f.r.meter.writes()==writes);
            if(i<2)err(f.call(prepare(view,"delete_photo")),"BUSY");
        }
    });
    test("Fresh Z-shaped transactions on the same epoch survive human confirmation after six seconds",[]{
        Fixture f;auto p=f.plan("delete_edit");auto before=f.r.img;auto writes=f.r.meter.writes();
        f.d.now=15;f.port.poll();
        state(f.call(status(f.d.source,p)),"READY");
        CHECK(f.r.img==before&&f.r.meter.writes()==writes);
        state(f.call(commit(p)),"DONE");
    });
    test("Lost ACK plus reconnect/restart status resolves without retransmitting delete",[]{
        Fixture f;auto p=f.plan("delete_photo");
        (void)f.call(commit(p));auto before=f.r.img;auto writes=f.r.meter.writes();
        f.port.set_session(0);
        state(f.call(status(f.d.source,p),8),"DONE");
        state(f.call(caps,8),"READY");
        err(f.call(commit(p),8),"FORBIDDEN");
        CHECK(f.r.img==before&&f.r.meter.writes()==writes);
        NamedDisk after(f.r,3);Service svc(after);CHECK(svc.start()==C::Ok);
        Access access(svc);Port port(access);
        auto changes=f.r.meter.writes();
        state(wire(port,9,status(after.source,p)),"DONE");
        err(wire(port,9,status(string(32,'b'),p)),"WRONG_CARD");
        CHECK(f.r.img==before&&f.r.meter.writes()==changes);
    });
    test("Receipt not found and digest mismatch cannot be converted to new deletion",[]{
        Fixture f;auto p=f.plan("delete_edit");state(f.call(commit(p)),"DONE");
        auto before=f.r.img;auto writes=f.r.meter.writes();
        auto other=status(f.d.source,p);other.replace(other.find(attr(p,"op_id")),32,string(32,'b'));
        err(f.call(other),"UNKNOWN_OP");
        auto wrong=status(f.d.source,p);wrong.replace(wrong.find(attr(p,"digest")),64,string(64,'b'));
        err(f.call(wrong),"OP_MISMATCH");
        err(f.call(prepare(f.list(),"delete_edit")),"NOT_FOUND");
        CHECK(f.r.img==before&&f.r.meter.writes()==writes);
    });
    test("Recovery ambiguity blocks further mutations and never claims success",[]{
        Fixture f;auto p=f.plan("delete_photo");
        f.r.hook=[](Rig&,const string& s){return s!="move.after";};
        err(f.call(commit(p)),"RECOVERY_REQUIRED");auto before=f.r.img;auto writes=f.r.meter.writes();
        err(f.call(status(f.d.source,p)),"RECOVERY_REQUIRED");
        auto caps_result=f.call(caps);state(caps_result,"UNAVAILABLE");
        CHECK(f.r.img==before&&f.r.meter.writes()==writes);
    });
}

