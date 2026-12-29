#pragma once
#include "photo_delete_product.hpp"
#include <ff.h>
#if defined(ESP_PLATFORM)
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

namespace mylo::product_sd {
// Only called inside SdkDriver::observeChecked's physically read-only
// probe and sole BusLock. No write-capable FAT primitives in this file.
inline bool scanDir(unsigned drive,const std::string& parent,Probe& p){
    const auto path=std::string(1,char('0'+drive))+":"+parent;
    FF_DIR d{};
    if(f_opendir(&d,path.c_str())!=FR_OK)return false;
    bool id=false,dcim=false,album=false,end=false;
    for(unsigned i=0;i<65536;++i){
        FILINFO info{};
        // No stale f_closedir on uncertain driver I/O.
        if(f_readdir(&d,&info)!=FR_OK)return false;
        if(!info.fname[0]){end=true;break;}
        const std::string name=info.fname,alias=info.altname;
        const bool dir=bool(info.fattrib&AM_DIR);
        if(dir&&(name=="."||name==".."))continue;
        const auto e=readOnlyName(name,alias,parent,dir);
        if(!e.ok)return false;
        const auto fold=delete_preflight::fold(name),alt=delete_preflight::fold(alias);
        if(parent=="/"){
            if(fold=="MYLO.ID"||alt=="MYLO.ID"){
                if(id||name!="MYLO.ID"||dir)return false;
                id=true;
            }
            if(fold=="DCIM"||alt=="DCIM"){
                if(dcim||name!="DCIM"||!dir)return false;
                dcim=true;
            }
            if(name==".MYLO"){
                if(p.privateRoot||!dir)return false;
                p.privateRoot=true;
            }
        }else if(parent=="/DCIM"){
            if(fold=="100MYLO"||alt=="100MYLO"){
                if(album||name!="100MYLO"||!dir)return false;
                album=true;
            }
        }else if(parent=="/DCIM/100MYLO"){
            if(e.highest&&dir)return false;
            p.highest=std::max(p.highest,e.highest);
        }else return false;
#if defined(ESP_PLATFORM)
        if(i%128==127)vTaskDelay(1);
#endif
    }
    if(!end||f_closedir(&d)!=FR_OK)return false;
    if(parent=="/")return id&&dcim;
    if(parent=="/DCIM")return album;
    return parent=="/DCIM/100MYLO";
}
template<class Driver>
bool probe(Driver& driver,unsigned drive,ordinary_delete::Observation& obs,Probe& out){
    out={};
    Probe p;
    if(!driver.observeChecked(drive,obs,[&](unsigned d,const medium::Id& id){
        p.id=id;
        return scanDir(d,"/",p)&&scanDir(d,"/DCIM",p)&&scanDir(d,"/DCIM/100MYLO",p);
    })||!obs.valid()||p.id!=obs.source)return false;
    p.cid=obs.cid;p.generation=obs.generation;p.complete=true;
    out=p;return true;
}
}
