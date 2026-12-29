#pragma once
#include "mylo/photo_service.hpp"
#include "mylo/transfer.hpp"
#include <array>
#include <initializer_list>
#include <string_view>
#include <type_traits>

namespace mylo::delete_usb {
using namespace mutations;
using std::string_view;

// This physical adapter deliberately has no storage access. Attaching a
// ServiceAccess is permissible only after the B2/CP01 physical release gate.
struct Unavailable { static constexpr bool supported=false; };
template<class T,class=void> struct PutAccess:std::false_type{};
template<class T> struct PutAccess<T,std::void_t<decltype(T::supportsPut)>>:std::bool_constant<T::supportsPut>{};

// One per verified, pinned PhotoService, used on its single serialized worker.
// The caller supplies the active transport owner, never a client-provided id.
template<class Storage> class ServiceAccess {
    PhotoService<Storage>& service;
    Plan ticket;
    string source;
    uint64_t owner=0;
public:
    static constexpr bool supported=true;
    static constexpr bool supportsPut=PutAccess<Storage>::value;
    explicit ServiceAccess(PhotoService<Storage>& svc):service(svc){}
    Code identify(string& out){return service.identify(out);}
    Code inspect(const string& card,unsigned n,Key& key,Inspection& info){
        string current;
        auto rc=identify(current);
        if(rc!=Code::Ok)return rc;
        if(card!=current)return Code::WrongCard;
        return service.inspect(n,key,&info);
    }
    Code prepare(uint64_t session,const Key& key,Action action,Plan& out){
        if(action!=Action::DeleteEdit&&action!=Action::DeletePhoto)return Code::Invalid;
        auto rc=service.plan(session,key,action,{},{},out);
        if(rc==Code::Ok){ticket=out;source=key.source;owner=session;}
        return rc;
    }
    Code putPrepare(uint64_t session,const Key& selected,uint64_t originalSize,const Fact& expectedEdit,const Fact& jpeg,Plan& out){
        if constexpr(!supportsPut)return Code::Forbidden;else{
            // Re-read the exact original/edit binding. The Core performs its
            // own snapshot compare under the durable prepare lease again.
            Key fresh;Inspection info;
            auto c=inspect(selected.source,selected.number,fresh,info);
            if(c!=Code::Ok)return c;
            if(fresh.source!=selected.source||fresh.mount!=selected.mount||fresh.original!=selected.original||
               fresh.revision!=selected.revision||fresh.number!=selected.number||info.original.size!=originalSize||
               info.edit!=expectedEdit)return Code::Stale;
            auto rc=service.plan(session,selected,Action::Put,jpeg,{},out);
            if(rc==Code::Ok){ticket=out;source=selected.source;owner=session;}
            return rc;
        }
    }
    Code putChunk(uint64_t session,const string& id,const string& digest,const string& token,uint64_t offset,const string& data,Status& out,bool fast=false){
        if constexpr(!supportsPut)return Code::Forbidden;else{
            if(!session||session!=owner||token!=ticket.token)return Code::Forbidden;
            if(id!=ticket.id)return Code::Unknown;if(digest!=ticket.digest)return Code::Mismatch;
            auto rc=service.upload(session,ticket,false,offset,data,fast?PutChunkFast:PutChunkLegacy);if(rc!=Code::Ok)return rc;
            return service.status(session,source,id,digest,out);
        }
    }
    Code finish(uint64_t session,const string& id,const string& digest,const string& token,
                bool confirm,Status& out){
        if(!session||session!=owner)return Code::Forbidden;
        if(id!=ticket.id)return Code::Unknown;
        if(digest!=ticket.digest)return Code::Mismatch;
        if(token!=ticket.token)return Code::Forbidden;
        auto rc=service.finish(session,ticket,confirm);
        if(rc!=Code::Ok)return rc;
        rc=service.status(session,source,id,digest,out);
        if(rc==Code::Ok&&out.phase!=(confirm?Phase::Done:Phase::Aborted))return Code::Recovery;
        return rc;
    }
    Code status(uint64_t session,const string& card,const string& id,const string& digest,Status& out){
        return service.status(session,card,id,digest,out);
    }
    Code leave(uint64_t session){
        if(session&&session==owner){
            // READY delete is volatile. Revoking it never executes the delete.
            // A completed/ambiguous transaction is not retried or rolled back.
            const auto rc=service.finish(session,ticket,false);
            ticket={};source.clear();owner=0;
            return rc==Code::TooLate||rc==Code::Expired?Code::Ok:rc;
        }
        return Code::Ok;
    }
    Code poll(){return service.poll();}
};

namespace protocol {
// Deliberately narrow flat JSON grammar: no path, nesting, null, escapes or
// arbitrary strings reach a storage operation. Identifiers are ASCII hex.
// Parse the exact framed bytes so duplicate/malformed fields can't be hidden
// by generic JSON coercion (e.g. escaped keys, 031 or a rounded double).
inline constexpr size_t fastRequest=4352;
enum class Type { Text, UInt, Bool };
struct Field{string_view name,value;Type type=Type::Text;};
class Fields {
    string_view input;
    size_t pos=0,count=0,limit=1024;
    std::array<Field,12> fields{};
    void space(){while(pos<input.size()&&(input[pos]==' '||input[pos]=='\t'||input[pos]=='\n'||input[pos]=='\r'))++pos;}
    char peek(){space();return pos<input.size()?input[pos]:'\0';}
    bool take(char c){if(peek()!=c)return false;++pos;return true;}
    bool word(string_view& out){
        if(!take('"'))return false;
        const auto first=pos;
        while(pos<input.size()&&input[pos]!='"'){
            const auto ch=static_cast<unsigned char>(input[pos++]);
            if(ch<0x20||ch>0x7e||ch=='\\')return false;
        }
        if(pos==input.size())return false;
        out=input.substr(first,pos-first);++pos;return true;
    }
    bool atom(Field& f){
        char c=peek();
        if(c=='"'){f.type=Type::Text;return word(f.value);}
        const auto first=pos;
        if(c>='0'&&c<='9'){
            ++pos;
            while(pos<input.size()&&input[pos]>='0'&&input[pos]<='9')++pos;
            f.type=Type::UInt;f.value=input.substr(first,pos-first);
            return pos-first<=8&&(pos-first==1||c!='0');
        }
        const auto flag=c=='t'?string_view("true"):string_view("false");
        if(input.substr(first,flag.size())!=flag)return false;
        f.type=Type::Bool;f.value=flag;pos+=flag.size();return true;
    }
public:
    explicit Fields(string_view text,size_t max=1024):input(text),limit(max){}
    bool parse(){
        if(input.empty()||input.size()>limit||!take('{')||peek()=='}')return false;
        do {
            if(count==fields.size())return false;
            auto& f=fields[count];
            if(!word(f.name)||f.name.empty()||!take(':')||!atom(f))return false;
            for(size_t i=0;i<count;++i)if(fields[i].name==f.name)return false;
            ++count;
        }while(take(','));
        if(!take('}'))return false;
        space();return pos==input.size();
    }
    string_view get(string_view key,Type type=Type::Text)const{
        for(size_t i=0;i<count;++i)if(fields[i].name==key&&fields[i].type==type)return fields[i].value;
        return {};
    }
    bool has(std::initializer_list<string_view> keys)const{
        if(keys.size()!=count)return false;
        for(auto k:keys){bool found=false;for(size_t i=0;i<count;++i)found|=fields[i].name==k;if(!found)return false;}
        return true;
    }
    uint64_t uintValue(string_view name,uint64_t max)const{
        const auto text=get(name,Type::UInt);if(text.empty())return UINT64_MAX;
        uint64_t v=0;for(char c:text)v=v*10+unsigned(c-'0');return v<=max?v:UINT64_MAX;
    }
    unsigned number()const{const auto n=uintValue("number",999999);return n==UINT64_MAX?0:unsigned(n);}

};
inline string wire_string(string_view safe){return "\""+string(safe)+"\"";}
inline string begin(const char* state){
    return string("{\"version\":1,\"ok\":true,\"state\":")+wire_string(state);
}
inline const char* name(Code c){
    switch(c){
    case Code::Busy:return "BUSY";case Code::NotFound:return "NOT_FOUND";case Code::Conflict:return "CONFLICT";
    case Code::WrongCard:return "WRONG_CARD";case Code::Stale:return "STALE";case Code::Mismatch:return "OP_MISMATCH";
    case Code::Unknown:return "UNKNOWN_OP";case Code::Invalid:return "INVALID";case Code::Forbidden:return "FORBIDDEN";
    case Code::NoSpace:return "NO_SPACE";case Code::Offset:return "BAD_OFFSET";case Code::Expired:return "EXPIRED";
    case Code::TooLate:return "TOO_LATE";case Code::Io:return "IO_ERROR";case Code::BadHash:return "BAD_HASH";
    case Code::BadJpeg:return "BAD_JPEG";case Code::BadRecipe:return "BAD_RECIPE";case Code::Recovery:return "RECOVERY_REQUIRED";
    case Code::Ok:break;
    }
    return "IO_ERROR";
}
inline string error(const char* code,const char* state="ERROR"){
    return string("{\"version\":1,\"ok\":false,\"code\":")+wire_string(code)+",\"state\":"+wire_string(state)+"}";
}
inline string failure(Code c){return error(name(c),c==Code::Recovery?"UNAVAILABLE":"ERROR");}
inline string disabled(const char* why){
    return begin("UNAVAILABLE")+",\"photo_mutations\":0,\"code\":"+wire_string(why)+",\"actions\":[]}";
}
inline bool hex(const string& s,size_t n){return valid_hex(s,n)&&s.find_first_not_of('0')!=string::npos;}
inline bool photo_name(const string& name,unsigned number,bool edit){
    auto ref=parse_photo_filename(name);
    return ref&&ref->number==number&&bool(ref->edit)==edit;
}
// Exact RFC4648 canonical base64; MYL1 checks framed CRC32 before this
// decoder. No escapes, alternate alphabet, whitespace or hidden trailing bits.
inline bool decodeChunk(string_view text,string& bytes,size_t max=PutChunkLegacy){
    bytes.clear();if((max!=PutChunkLegacy&&max!=PutChunkFast)||text.empty()||text.size()>((max+2)/3)*4||text.size()%4)return false;
    auto code=[](char c)->int{if(c>='A'&&c<='Z')return c-'A';if(c>='a'&&c<='z')return c-'a'+26;
        if(c>='0'&&c<='9')return c-'0'+52;return c=='+'?62:c=='/'?63:-1;};
    bytes.reserve(text.size()/4*3);
    for(size_t i=0;i<text.size();i+=4){
        const int a=code(text[i]),b=code(text[i+1]),c=code(text[i+2]),d=code(text[i+3]);
        const bool end=i+4==text.size();if(a<0||b<0)return false;
        if(text[i+2]=='='){
            if(!end||text[i+3]!='='||(b&15))return false;
            bytes+=char((a<<2)|(b>>4));
        }else if(text[i+3]=='='){
            if(!end||c<0||(c&3))return false;
            bytes+=char((a<<2)|(b>>4));bytes+=char((b<<4)|(c>>2));
        }else{
            if(c<0||d<0)return false;
            bytes+=char((a<<2)|(b>>4));bytes+=char((b<<4)|(c>>2));bytes+=char((c<<6)|d);
        }
    }
    return !bytes.empty()&&bytes.size()<=max;
}
inline string putDisabled(const char* why){return begin("UNAVAILABLE")+",\"photo_put\":0,\"code\":"+wire_string(why)+"}";}
inline string result(const string& id,const Status& value){
    const char* state=nullptr;
    switch(value.phase){
    case Phase::Receiving:state="RECEIVING";break;
    case Phase::Ready:state="READY";break;
    case Phase::Applying:case Phase::Committed:state="APPLYING";break;
    case Phase::Done:state="DONE";break;
    case Phase::Aborted:state="ABORTED";break;
    default:return failure(Code::Recovery);
    }
    return begin(state)+",\"op_id\":"+wire_string(id)+",\"generation\":"+std::to_string(value.generation)+
        ((value.phase==Phase::Receiving||(value.phase==Phase::Ready&&value.jpegOffset))?
            ",\"next_offset\":"+std::to_string(value.jpegOffset):string{})+"}";
}
}

inline bool handles(string_view op){
    return op=="photo_caps"||op=="photo_inspect"||op=="photo_prepare"||
        op=="photo_commit"||op=="photo_status"||op=="photo_abort"||
        op=="photo_put_caps"||op=="photo_put_prepare"||op=="photo_put_prepare2"||op=="photo_put_chunk"||op=="photo_put_chunk2";
}
template<class Access> class Port {
    Access& access;
    uint64_t owner=0;
    bool negotiated=false,putNegotiated=false,fastPlan=false;
public:
    explicit Port(Access& f):access(f){}
    // Z arms each exchange; it is not an ownership boundary. Caller drops the
    // owner on DTR/unmount, transfer-mode/link loss, malformed frame or timeout.
    Code set_session(uint64_t session){
        if(session==owner)return Code::Ok;
        if constexpr(Access::supported){if(owner){
            const auto rc=access.leave(owner);
            if(rc!=Code::Ok){owner=0;negotiated=putNegotiated=fastPlan=false;return rc;}
        }}
        owner=session;negotiated=putNegotiated=fastPlan=false;return Code::Ok;
    }
    Code poll(){if constexpr(Access::supported)return access.poll();else return Code::Ok;}
    string request(uint64_t session,string_view bytes){
        using namespace protocol;
        if(set_session(session)!=Code::Ok)return failure(Code::Recovery);
        Fields f(bytes,fastPlan?fastRequest:1024);
        if(!f.parse())return failure(Code::Invalid);
        const auto op=f.get("op");
        if(bytes.size()>1024&&op!="photo_put_chunk2")return failure(Code::Invalid);
        if(!handles(op))return failure(Code::Invalid);
        if(!owner)return failure(Code::Forbidden);
        if((op=="photo_caps"||op=="photo_put_caps")&&!f.has({"op"}))return failure(Code::Invalid);
        if constexpr(!Access::supported){
            return op=="photo_caps"?disabled("RECOVERY_REQUIRED"):op=="photo_put_caps"?putDisabled("RECOVERY_REQUIRED"):failure(Code::Recovery);
        }else{
            if(op=="photo_caps"){
                string source;
                auto rc=access.identify(source);
                negotiated=rc==Code::Ok&&hex(source,32);
                return negotiated?begin("READY")+",\"photo_mutations\":1,\"source_id\":"+wire_string(source)+
                    ",\"actions\":[\"delete_edit\",\"delete_photo\"]}":disabled(rc==Code::Ok?"WRONG_CARD":name(rc));
            }
            if(op=="photo_put_caps"){
                if constexpr(!PutAccess<Access>::value)return putDisabled("UPGRADE_REQUIRED");else{
                    string source;auto rc=access.identify(source);putNegotiated=rc==Code::Ok&&hex(source,32);
                    return putNegotiated?begin("READY")+",\"photo_put\":1,\"source_id\":"+wire_string(source)+
                        ",\"max_bytes\":16777216,\"chunk_bytes\":480,\"fast_chunk_bytes\":3072,\"fast_request_bytes\":4352,\"fast_protocol\":\"put-json-v2\"}":putDisabled(rc==Code::Ok?"WRONG_CARD":name(rc));
                }
            }
            const string id(f.get("op_id")),digest(f.get("digest")),token(f.get("token")),
                card(f.get("source_id")),mount(f.get("mount_id")),sha(f.get("original_sha256")),rev(f.get("revision"));
            const auto n=f.number();
            if(op=="photo_status"){
                if(!f.has({"op","source_id","op_id","digest"})||!hex(card,32)||!hex(id,32)||!hex(digest,64))
                    return failure(Code::Invalid);
                Status out;const auto rc=access.status(owner,card,id,digest,out);
                return rc==Code::Ok?result(id,out):failure(rc);
            }
            if(!negotiated)return error("UPGRADE_REQUIRED");
            if(op=="photo_inspect"){
                if(!f.has({"op","source_id","number"})||!hex(card,32)||!n)return failure(Code::Invalid);
                Key key;Inspection info;const auto rc=access.inspect(card,n,key,info);
                if(rc!=Code::Ok)return failure(rc);
                const auto valid=[](const Fact& v){return v.size&&v.size<=16777216&&hex(v.sha,64);};
                if(key.source!=card||key.number!=n||!hex(key.mount,32)||!hex(key.revision,64)||
                   key.original!=info.original.sha||!valid(info.original)||!photo_name(info.originalName,n,false)||
                   (info.edit&&(!valid(info.edit)||!photo_name(info.editName,n,true))))return failure(Code::Conflict);
                return begin("READY")+",\"source_id\":"+wire_string(card)+",\"mount_id\":"+wire_string(key.mount)+
                    ",\"number\":"+std::to_string(n)+",\"original_sha256\":"+wire_string(key.original)+
                    ",\"revision\":"+wire_string(key.revision)+",\"original_name\":"+wire_string(info.originalName)+
                    ",\"original_size\":"+std::to_string(info.original.size)+",\"edit_name\":"+(info.edit?wire_string(info.editName):"null")+
                    ",\"edit_sha256\":"+(info.edit?wire_string(info.edit.sha):"null")+
                    ",\"edit_size\":"+(info.edit?std::to_string(info.edit.size):"null")+
                    ",\"actions\":"+(info.edit?"[\"delete_edit\",\"delete_photo\"]":"[\"delete_photo\"]")+"}";
            }
            if(op=="photo_put_prepare"||op=="photo_put_prepare2"||op=="photo_put_chunk"||op=="photo_put_chunk2"){
                if constexpr(!PutAccess<Access>::value)return failure(Code::Forbidden);else{
                    if(!putNegotiated)return error("UPGRADE_REQUIRED");
                    if(op=="photo_put_prepare"||op=="photo_put_prepare2"){
                        const string prior(f.get("expected_edit_sha256")),jpeg(f.get("jpeg_sha256"));
                        const auto originalSize=f.uintValue("original_size",16777216),priorSize=f.uintValue("expected_edit_size",16777216),
                            jpegSize=f.uintValue("jpeg_size",16777216);
                        if(!f.has({"op","source_id","number","mount_id","revision","original_sha256","original_size","expected_edit_sha256","expected_edit_size","jpeg_sha256","jpeg_size"})||
                           !n||!hex(card,32)||!hex(mount,32)||!hex(sha,64)||!hex(rev,64)||!hex(jpeg,64)||
                           !originalSize||originalSize==UINT64_MAX||jpegSize<4||jpegSize==UINT64_MAX||priorSize==UINT64_MAX||
                           (priorSize?!hex(prior,64):prior!="none"))return failure(Code::Invalid);
                        Plan p;const Fact expected=priorSize?Fact{priorSize,prior}:Fact{};
                        const auto rc=access.putPrepare(owner,{n,card,mount,sha,rev},originalSize,expected,{jpegSize,jpeg},p);
                        if(rc!=Code::Ok)return failure(rc);
                        if(!hex(p.id,32)||!hex(p.token,32)||!hex(p.digest,64)||p.jpegs!=unsigned(bool(expected))||p.sidecars>2){
                            access.leave(owner);negotiated=putNegotiated=false;return failure(Code::Recovery);
                        }
                        fastPlan=op=="photo_put_prepare2";
                        return begin("RECEIVING")+",\"op_id\":"+wire_string(p.id)+",\"digest\":"+wire_string(p.digest)+
                            ",\"token\":"+wire_string(p.token)+",\"expires_in\":120,\"next_offset\":0,\"replace\":"+(expected?"true":"false")+
                            (fastPlan?",\"fast_chunk_bytes\":3072,\"fast_request_bytes\":4352}":"}");
                    }
                    const bool fast=op=="photo_put_chunk2";
                    if(fast!=fastPlan)return failure(Code::Forbidden);
                    const auto offset=f.uintValue("offset",16777216);string data;
                    if(!f.has({"op","op_id","digest","token","offset","data_b64"})||!hex(id,32)||!hex(digest,64)||!hex(token,32)||
                       offset==UINT64_MAX||!decodeChunk(f.get("data_b64"),data,fast?PutChunkFast:PutChunkLegacy)||data.size()>16777216-offset)return failure(Code::Invalid);
                    Status out;const auto rc=access.putChunk(owner,id,digest,token,offset,data,out,fast);
                    if(rc!=Code::Ok){if(rc==Code::BadHash||rc==Code::BadJpeg||rc==Code::BadRecipe||rc==Code::Io||rc==Code::Expired||rc==Code::Recovery)fastPlan=false;return failure(rc);}
                    if(out.phase!=Phase::Receiving&&out.phase!=Phase::Ready)return failure(Code::Recovery);
                    return result(id,out);
                }
            }
            if(op=="photo_prepare"){
                const auto a=f.get("action");
                if(!f.has({"op","source_id","number","mount_id","revision","original_sha256","action"})||!n||
                   !hex(card,32)||!hex(mount,32)||!hex(sha,64)||!hex(rev,64)||
                   (a!="delete_edit"&&a!="delete_photo"))return failure(Code::Invalid);
                Plan p;const auto rc=access.prepare(owner,{n,card,mount,sha,rev},
                    a=="delete_edit"?Action::DeleteEdit:Action::DeletePhoto,p);
                if(rc!=Code::Ok)return failure(rc);
                if(!hex(p.id,32)||!hex(p.token,32)||!hex(p.digest,64)||
                   p.jpegs<1||p.jpegs>(a=="delete_edit"?1u:2u)||p.sidecars>(a=="delete_edit"?2u:3u)){
                    access.leave(owner);negotiated=false;return failure(Code::Recovery);
                }
                fastPlan=false;
                return begin("READY")+",\"op_id\":"+wire_string(p.id)+",\"digest\":"+wire_string(p.digest)+
                    ",\"token\":"+wire_string(p.token)+",\"expires_in\":120,\"delete_jpegs\":"+std::to_string(p.jpegs)+
                    ",\"delete_sidecars\":"+std::to_string(p.sidecars)+",\"replace\":false,\"next_offset\":0}";
            }
            const bool commit=op=="photo_commit";
            const auto confirm=f.get("confirmed",Type::Bool);
            if(!(commit?f.has({"op","op_id","digest","token","confirmed"}):
                        f.has({"op","op_id","digest","token"}))||
               !hex(id,32)||!hex(digest,64)||!hex(token,32)||(commit&&confirm.empty()))return failure(Code::Invalid);
            if(commit&&confirm!="true")return failure(Code::Forbidden);
            Status out;const auto rc=access.finish(owner,id,digest,token,commit,out);
            if((rc==Code::Ok&&(out.phase==Phase::Done||out.phase==Phase::Aborted))||rc==Code::Expired||rc==Code::Recovery)fastPlan=false;
            return rc==Code::Ok?result(id,out):failure(rc);
        }
    }
};
}
