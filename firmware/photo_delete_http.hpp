#pragma once
#include "photo_delete_usb.hpp"

namespace mylo::delete_http {
using std::string;
using std::string_view;
namespace proto=delete_usb::protocol;

// Production has no worker/lease attached. Merely adding the HTTP path must
// not enable card mutations, even when the synthetic client negotiates them.
struct Unavailable { static constexpr bool supported=false; };
struct Lease { uint64_t owner=0; string token; };
struct Request {
    string_view action,body,session;
    bool post,same_origin,json;
};
struct Reply { int status; string json; };

inline string_view trim(string_view value){
    auto first=value.find_first_not_of(" \t\r\n");
    if(first==string_view::npos)return {};
    return value.substr(first,value.find_last_not_of(" \t\r\n")-first+1);
}
inline Reply error(int status,const char* code){return {status,proto::error(code)};}
inline bool has(string_view json,const char* fragment){return json.find(fragment)!=string_view::npos;}
inline Reply translate(string json){
    int status=200;
    if(has(json,"\"state\":\"APPLYING\""))status=202;
    if(has(json,"\"ok\":false")){
        using Entry=std::pair<const char*,int>;
        constexpr Entry codes[]={
            {"INVALID",400},{"BAD_OFFSET",400},{"FORBIDDEN",403},{"NOT_FOUND",404},{"UNKNOWN_OP",404},
            {"WRONG_CARD",409},{"STALE",409},{"CONFLICT",409},{"OP_MISMATCH",409},{"TOO_LATE",409},
            {"EXPIRED",410},{"BAD_HASH",422},{"BAD_JPEG",422},{"BAD_RECIPE",422},{"BUSY",423},{"MSC_ACTIVE",423},
            {"UPGRADE_REQUIRED",426},{"NO_SPACE",507},{"IO_ERROR",503},{"RECOVERY_REQUIRED",503}
        };
        status=503;
        for(const auto& item:codes){
            if(json.find("\"code\":"+proto::wire_string(item.first))!=string::npos){status=item.second;break;}
        }
    }
    return {status,std::move(json)};
}

// Endpoint must delegate wire() to the same serialized storage worker as USB.
// It supplies an authenticated volatile same-AP owner lease, invalidated on
// transfer-mode stop; no transport or browser chooses a storage owner number.
// No component of this adapter mounts SD, owns FatFs, or enables mutations.
template<class Endpoint> Reply route(Endpoint& endpoint,const Request& request){
    if(!request.post)return error(405,"METHOD_NOT_ALLOWED");
    if(!request.same_origin)return error(403,"FORBIDDEN");
    if(!request.json)return error(415,"UNSUPPORTED_MEDIA_TYPE");
    const auto a=request.action;
    if(a!="caps"&&a!="inspect"&&a!="prepare"&&a!="commit"&&a!="status"&&a!="abort"&&
       a!="put_caps"&&a!="put_prepare2"&&a!="put_chunk2")
        return error(404,"NOT_FOUND");
    const auto limit=a=="put_chunk2"?proto::fastRequest:size_t(1024);
    if(request.body.size()>limit)return error(413,"TOO_LARGE");
    const auto body=trim(request.body);
    if(body.size()<2||body.front()!='{'||body.back()!='}')return error(400,"INVALID");
    const auto fields=trim(body.substr(1,body.size()-2));
    if(a=="caps"&&(!fields.empty()||!request.session.empty()))return error(400,"INVALID");
    if constexpr(!Endpoint::supported){
        (void)endpoint;
        if(a=="put_caps")return {200,proto::putDisabled("RECOVERY_REQUIRED")};
        return a=="caps"?Reply{200,proto::disabled("RECOVERY_REQUIRED")}:
            translate(proto::failure(mutations::Code::Recovery));
    }else{
        const string wire="{\"op\":\"photo_"+string(a)+"\""+(fields.empty()?"":","+string(fields))+"}";
        if(wire.size()>limit)return error(413,"TOO_LARGE");
        if(a=="caps"){
            auto lease=endpoint.acquire();
            if(!lease.owner||!proto::hex(lease.token,32))return {200,proto::disabled("BUSY")};
            auto out=translate(endpoint.wire(lease.owner,wire));
            if(out.status==200&&has(out.json,"\"photo_mutations\":1")&&!out.json.empty()&&out.json.back()=='}'){
                out.json.pop_back();
                out.json+=",\"session_id\":"+proto::wire_string(lease.token)+"}";
            }
            return out;
        }
        if(!proto::hex(string(request.session),32))return error(403,"FORBIDDEN");
        const auto owner=endpoint.identify(request.session);
        if(!owner)return error(403,"FORBIDDEN");
        return translate(endpoint.wire(owner,wire));
    }
}
}
