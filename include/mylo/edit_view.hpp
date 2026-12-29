#pragma once
#include "mylo/photo_revision.hpp"

namespace mylo::revision {
// Only M02-bound edits are safe to associate automatically. Legacy copies
// remain available to Studio for manual selection. Caller owns the SD lock.
template<class FS> bool edit_candidate(Transaction<FS>& tx){
    auto& fs=tx.fs;
    if(!tx.id||tx.id>999999||fs.has(tx.txn)||!fs.has(tx.base+".JPG")||!fs.has(tx.jpg))return false;
    auto key=fs.text(identity);
    if(!valid_hex(key,32))return false;
    auto prefix="{\"version\":1,\"source_id\":\""+key+"\",\"number\":"+std::to_string(tx.id)+
        ",\"original_sha256\":\"";
    auto record=fs.text(tx.meta);
    return record.find(prefix)==0&&!record.empty()&&record.back()=='}';
}
// Read-only display hint. Do not hash JPEGs while listing a card; strong
// association/recovery still uses verify_edit(). Explicit JPEG EXIF wins.
template<class FS> bool raw_sensor_edit_hint(Transaction<FS>& tx){
    auto& fs=tx.fs;
    if(!tx.id||tx.id>999999||fs.has(tx.txn)||!fs.has(tx.meta)||!fs.has(tx.base+".JPG"))return false;
    const auto record=fs.text(tx.meta), key=fs.text(identity);
    if(!valid_hex(key,32))return false;
    const auto prefix="{\"version\":1,\"source_id\":\""+key+"\",\"number\":"+std::to_string(tx.id)+
        ",\"original_sha256\":\"";
    constexpr auto separator="\",\"edit_sha256\":\"";
    const size_t second=prefix.size()+64+sizeof("\",\"edit_sha256\":\"")-1;
    const auto tail="\",\"recipe\":"+recipe(Effects{},0,true)+"}";
    if(record.size()!=second+64+tail.size()||record.compare(0,prefix.size(),prefix)||
       record.compare(prefix.size()+64,second-prefix.size()-64,separator)||record.compare(second+64,tail.size(),tail))return false;
    return valid_hex(record.substr(prefix.size(),64),64)&&valid_hex(record.substr(second,64),64);
}
template<class FS> bool verify_edit(Transaction<FS>& tx,const uint8_t* bytes,size_t n,bool& raw){
    auto& fs=tx.fs;
    if(n<4||!edit_candidate(tx)||fs.conflict(tx.id))return false;
    auto original=fs.hash(tx.base+".JPG"),edited=fs.digest(bytes,n);
    if(!valid_hex(original,64)||!valid_hex(edited,64))return false;
    auto record=fs.text(tx.meta);
    auto hashes="\"original_sha256\":\""+original+"\",\"edit_sha256\":\""+edited+"\",\"recipe\":";
    if(record.find(hashes)==string::npos)return false;
    // Only the lossless sensor-column correction keeps raw orientation.
    // Studio sends upright pixels without EXIF; on-device renders carry EXIF 1.
    raw=record.find(hashes+recipe(Effects{},0,true)+"}")!=string::npos;
    return true;
}
}
