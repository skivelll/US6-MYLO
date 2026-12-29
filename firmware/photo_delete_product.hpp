#pragma once
#include "mylo/product_admission.hpp"
#include "photo_delete_ordinary.hpp"
#include <esp_partition.h>

// Product uses its own NVS namespace, never the disposable test journal.
// The only grant is an existing canonical permit plus the exact existing OJR;
// missing/invalid/foreign or partial records are NOT a provisioning request.
namespace mylo::product_sd {
struct Nv {
    static constexpr bool poisonOnError=true;
    static constexpr const char* partition="nvs";
    static constexpr const char* ns="mylo_sd_prod";
private:
    inline static bool enabled=false,attempted=false;
    inline static Grant accepted{};
    inline static Probe observed{};
    static bool layout(){
        auto* p=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_DATA_NVS,partition);
        return p&&p->address==0x9000&&p->size==0x5000;
    }
    static esp_err_t raw(nvs_open_mode_t mode,nvs_handle_t* n){
        return layout()?nvs_open_from_partition(partition,ns,mode,n):ESP_FAIL;
    }
    static bool load(Grant& g,JournalRecord& j){
        nvs_handle_t n{};
        if(raw(NVS_READONLY,&n)!=ESP_OK)return false;
        struct Close{nvs_handle_t n;~Close(){nvs_close(n);}} close{n};
        const auto read=[&](const char* k,auto& b){size_t size=b.size();return nvs_get_blob(n,k,b.data(),&size)==ESP_OK&&size==b.size();};
        GrantBytes permit{};ordinary_delete::JournalBytes journal{};
        return read("permit",permit)&&decode(permit,g)&&read("ord_authority",journal)&&ordinary_delete::decode(journal,j);
    }
public:
    // setup only. No wire command may re-arm an observed failure.
    static void freeze(){enabled=false;attempted=false;accepted={};observed={};}
    static void revoke(){enabled=false;attempted=true;}
    static esp_err_t stats(nvs_stats_t* s){return layout()?nvs_get_stats(partition,s):ESP_FAIL;}
    static bool authorize(const Probe& p){
        if(attempted)return false;
        attempted=true;
        nvs_stats_t s{};Grant g;JournalRecord j;
        if(stats(&s)!=ESP_OK||!load(g,j)||!admit(g,j,p,s.free_entries,s.total_entries))return false;
        accepted=g;observed=p;enabled=true;return true;
    }
    static bool writesAllowed(){
        if(!enabled)return false;
        Grant g;JournalRecord j;
        // Reserve checks for new work occur separately; never consume more
        // headroom mid-transaction just to validate the immutable permit.
        if(!load(g,j)||!(g==accepted)||!matches(g,j,observed)){revoke();return false;}
        return true;
    }
    static esp_err_t open(nvs_open_mode_t mode,nvs_handle_t* n){
        // Existing read-only lookup first: no accidental namespace creation.
        return mode==NVS_READONLY?raw(mode,n):writesAllowed()?raw(mode,n):ESP_FAIL;
    }
};
}

