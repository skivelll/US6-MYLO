#pragma once
#include "mylo/images.hpp"
#include <string>
#include <cstdio>

namespace mylo::revision {
using std::string;
inline string hex(const uint8_t* p,size_t n) {
    constexpr char alphabet[]="0123456789abcdef";
    string out;
    for(size_t i=0;i<n;++i){out+=alphabet[p[i]>>4];out+=alphabet[p[i]&15];}
    return out;
}
inline bool valid_hex(const string& value,size_t size){
    return value.size()==size && value.find_first_not_of("0123456789abcdef")==string::npos;
}
inline string recipe(const Effects& e,unsigned turns,bool bands){
    char text[200];
    auto d=e.date_stamp?e.date.value_or(CivilDate{}):CivilDate{};
    snprintf(text,sizeof(text),
        "{\"bands\":%s,\"filter\":%u,\"turns\":%u,\"shakal\":%u,\"stamp\":%d}",
        bands?"true":"false",unsigned(e.filter),turns%4,unsigned(e.shakal),d.year*10000+d.month*100+d.day);
    if(unsigned(e.filter)>=6&&unsigned(e.filter)<10){
        const auto& r=recipe_bank().slots[unsigned(e.filter)-6];
        char custom[96];
        snprintf(custom,sizeof(custom),R"(,"base":%u,"p":[%d,%d,%d,%d]})",
                 unsigned(r.base),int(r.p[0]),int(r.p[1]),int(r.p[2]),int(r.p[3]));
        string result=text;result.pop_back();return result+custom;
    }
    return text;
}
enum class Result { Saved, Conflict, Failed, RecoveryRequired };
constexpr auto directory="/DCIM/100MYLO/";
constexpr auto identity="/MYLO.ID";

// Exclusive writer. Publish a verified intent by rename, then commit by
// removing it. Until commit, even a fully installed pair is rolled back.
template<class FS> struct Transaction {
    FS& fs;
    string base,jpg,meta,txn;
    unsigned id;
    Transaction(FS& storage,unsigned number):fs(storage),id(number){
        char path[64];
        snprintf(path,sizeof(path),"%sMYLO_%06u",directory,id);
        base=path;jpg=base+"_EDIT_0001.JPG";meta=base+".M02";txn=base+".TXN";
    }
    string sum(const string& text){
        return fs.digest(reinterpret_cast<const uint8_t*>(text.data()),text.size());
    }
    string intent(const string& flag){
        auto key=fs.text(identity);
        if(!valid_hex(key,32))return {};
        auto chk=sum(key+base+flag);
        return valid_hex(chk,64)?flag+chk:string{};
    }
    bool restore(const string& path,bool existed){
        if(!existed)return fs.drop(path);
        if(!fs.has(path+".OLD"))return fs.has(path);
        return fs.drop(path)&&fs.move(path+".OLD",path);
    }
    bool recover(){
        if(!id||id>999999)return false;
        if(fs.has(txn)){
            auto marker=fs.text(txn);
            auto flag=marker.substr(0,5);
            if(marker.size()!=69||marker!=intent(flag))return false;
            if(flag!="M02:0"&&flag!="M02:1"&&flag!="M02:3")return false;
            if(!restore(jpg,flag!="M02:0")||!restore(meta,flag=="M02:3")||!fs.drop(txn))return false;
        }
        if(fs.has(jpg+".OLD")||fs.has(meta+".OLD")){
            auto current=fs.hash(jpg);
            if(!valid_hex(current,64)||fs.text(meta).find("\"edit_sha256\":\""+current+"\"")==string::npos||
               !fs.drop(jpg+".OLD")||!fs.drop(meta+".OLD"))return false;
        }
        return fs.drop(jpg+".NEW")&&fs.drop(meta+".NEW")&&fs.drop(txn+".NEW");
    }
    string source(){
        if(!fs.has(identity)){
            auto key=fs.key();
            if(!valid_hex(key,32)||!fs.drop(string(identity)+".NEW")||
               !stage(string(identity)+".NEW",key)||!fs.move(string(identity)+".NEW",identity))return {};
        }
        auto key=fs.text(identity);
        return valid_hex(key,32)?key:string{};
    }
    bool stage(const string& path,const string& data){
        return fs.put(path,reinterpret_cast<const uint8_t*>(data.data()),data.size())&&fs.text(path)==data;
    }
    Result save(const uint8_t* data,size_t n,const string& settings,const string& expected){
        if(!recover())return Result::RecoveryRequired;
        if(!data||n<4||data[0]!=255||data[1]!=216||data[n-2]!=255||data[n-1]!=217||
           !valid_hex(expected,64)||fs.hash(base+".JPG")!=expected)return Result::Failed;
        if(fs.conflict(id)||fs.has(jpg+".TMP"))return Result::Conflict;
        bool old=fs.has(jpg),side=fs.has(meta);
        auto key=source();
        if(key.empty())return Result::Failed;
        string prefix="{\"version\":1,\"source_id\":\""+key+"\",\"number\":"+std::to_string(id)+
            ",\"original_sha256\":\""+expected+"\",\"edit_sha256\":\"";
        if(side){
            auto prior=fs.hash(jpg);
            if(!old||!valid_hex(prior,64)||fs.text(meta).find(prefix+prior+"\",")!=0)return Result::Conflict;
        }
        auto sha=fs.digest(data,n);
        if(!valid_hex(sha,64))return Result::Failed;
        auto record=prefix+sha+"\",\"recipe\":"+settings+"}";
        auto marker=intent(side?"M02:3":old?"M02:1":"M02:0");
        if(marker.empty())return Result::Failed;
        if(!fs.put(jpg+".NEW",data,n)||fs.hash(jpg+".NEW")!=sha||
           !stage(meta+".NEW",record)||!stage(txn+".NEW",marker)||!fs.move(txn+".NEW",txn)||
           (old&&!fs.move(jpg,jpg+".OLD"))||(side&&!fs.move(meta,meta+".OLD"))||
           !fs.move(jpg+".NEW",jpg)||!fs.move(meta+".NEW",meta)||
           fs.hash(jpg)!=sha||fs.text(meta)!=record||!fs.drop(txn))
            return recover()?Result::Failed:Result::RecoveryRequired;
        // Both final files were just verified. Failure to reclaim the old
        // pair cannot invalidate the commit; retry cleanup on next mount.
        fs.drop(jpg+".OLD");fs.drop(meta+".OLD");
        return Result::Saved;
    }
};
}
