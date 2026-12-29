#pragma once
// Isolated B1 prototype. No default instance or startup hook.
#include "mylo/medium_binding.hpp"
#include <nvs.h>
#include <mbedtls/sha256.h>

namespace mylo::medium::esp32 {
inline constexpr bool physicalRecoveryEnabled=false;

template<class SelectedSpi> bool fingerprint(SelectedSpi& bus,Digest& out){
    out={};
    Cid cid{};
    if(!readCid(bus,cid))return false;
    std::array<Byte,24> input{'M','Y','L','O','C','I','D','1'};
    std::copy(cid.begin(),cid.end(),input.begin()+8);
    Digest value{};
    if(mbedtls_sha256_ret(input.data(),input.size(),value.data(),0)!=0)return false;
    out=value;
    return true;
}

// Missing namespace is an error. Provisioning is deliberately outside
// this prototype. Never initialize/erase NVS on a read or recovery path.
class NvsStore {
    static const char* name(unsigned i){return i?"p1":"p0";}
public:
    Read read(unsigned i,Blob& out)const{
        if(i>1)return Read::Error;
        nvs_handle_t h{};
        if(nvs_open("mylo_mut",NVS_READONLY,&h)!=ESP_OK)return Read::Error;
        std::size_t n=out.size();
        const auto rc=nvs_get_blob(h,name(i),out.data(),&n);
        nvs_close(h);
        if(rc==ESP_ERR_NVS_NOT_FOUND)return Read::Missing;
        return rc==ESP_OK&&n==out.size()?Read::Ok:Read::Error;
    }
    bool write(unsigned i,const Blob& bytes){
        if(i>1)return false;
        nvs_handle_t h{};
        if(nvs_open("mylo_mut",NVS_READWRITE,&h)!=ESP_OK)return false;
        const bool ok=nvs_set_blob(h,name(i),bytes.data(),bytes.size())==ESP_OK&&nvs_commit(h)==ESP_OK;
        nvs_close(h);
        Blob check{};
        return ok&&read(i,check)==Read::Ok&&check==bytes;
    }
};
using NvsLedger=Ledger<NvsStore>;
}
