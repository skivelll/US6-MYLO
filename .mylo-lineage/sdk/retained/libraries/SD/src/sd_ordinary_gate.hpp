#pragma once
#include <array>
#include <cstdint>
// Experimental ordinary-camera driver fence (not part of stock product).
// One worker; user does not remove a powered SD. Observed mismatch/transport
// failure poisons the driver until cold boot, including stale VFS descriptors.
// No guarantee of invisible removal between physical samples.
namespace mylo_sd_ordinary {
using Cid=std::array<uint8_t,16>;
enum class Mode:uint8_t {Idle,Probe,Internal,ExternalRead,ExternalWrite,Dead};
class Gate {
    uintptr_t owner=0;
    uint64_t gen=0;
    Mode mode=Mode::Dead;
    Cid observed{};
    bool initialized=false,initializing=false,bound=false,op=false,write=false;
    bool worker(uintptr_t who)const{return who&&who==owner&&mode!=Mode::Dead;}
public:
    bool start(uintptr_t who){
        if(!who||owner||gen)return false;
        owner=who;gen=1;mode=Mode::Probe;return true;
    }
    bool dead()const{return mode==Mode::Dead;}
    void poison(){if(mode!=Mode::Dead&&gen!=UINT64_MAX)++gen;mode=Mode::Dead;op=write=false;}
    bool ownerIs(uintptr_t who)const{return worker(who);}
    bool hasCid()const{return bound;}
    const Cid& cid()const{return observed;}
    uint64_t generation()const{return gen;}
    Mode current()const{return mode;}
    bool startInit(uintptr_t who){
        if(!worker(who)||mode!=Mode::Probe||initialized||initializing)return false;
        initializing=true;return true;
    }
    bool finishInit(uintptr_t who,bool good){
        if(!worker(who)||!initializing||!good){poison();return false;}
        initializing=false;initialized=true;return true;
    }
    bool bind(uintptr_t who,const Cid& c){
        if(!worker(who)||!initialized||mode!=Mode::Probe||c==Cid{})return false;
        if(bound)return match(who,c,gen);
        observed=c;bound=true;return true;
    }
    bool match(uintptr_t who,const Cid& c,uint64_t n){
        if(!worker(who)||!bound||!initialized||!n||n!=gen||c!=observed){poison();return false;}
        return true;
    }
    bool beginProbe(uintptr_t who){
        if(!worker(who)||(mode!=Mode::Probe&&mode!=Mode::Idle))return false;
        mode=Mode::Probe;return true;
    }
    bool endProbe(uintptr_t who){
        if(!worker(who)||mode!=Mode::Probe||!bound)return false;
        mode=Mode::Idle;return true;
    }
    bool allow(uintptr_t who,bool wantsWrite)const{
        if(!worker(who))return false;
        switch(mode){
        case Mode::Probe:return !wantsWrite;
        case Mode::Internal:return op&&(!wantsWrite||write);
        case Mode::ExternalRead:return !wantsWrite;
        case Mode::ExternalWrite:return true;
        default:return false;
        }
    }
    bool acquire(uintptr_t who,const Cid& c,uint64_t n,Mode m){
        if(mode!=Mode::Idle||(m!=Mode::Internal&&m!=Mode::ExternalRead&&m!=Mode::ExternalWrite)||!match(who,c,n))return false;
        mode=m;return true;
    }
    bool beginOne(uintptr_t who,const Cid& c,uint64_t n,bool w){
        if(mode!=Mode::Internal||op||!match(who,c,n))return false;
        op=true;write=w;return true;
    }
    bool endOne(uintptr_t who,const Cid& c,uint64_t n){
        if(mode!=Mode::Internal||!op||!match(who,c,n))return false;
        op=write=false;return true;
    }
    bool release(uintptr_t who,const Cid& c,uint64_t n,Mode m){
        if(mode!=m||op||!match(who,c,n))return false;
        mode=Mode::Idle;return true;
    }
};
}
