#pragma once
#include "medium_binding.hpp"

// Single serialized owner. Callbacks enqueue completion IDs, never call
// the arbiter concurrently. A lease cannot fence a physical bus by itself.
namespace mylo::medium::volume {
enum class Mode { Detached, ProbeRO, SharedRO, Drain, Exclusive, MSC, Sleep, Blocked };
enum class Reason { None, Lost, Timeout, Exhausted, Invalid };
struct MediumId {
    Id boot{},mount{},source{};
    Digest cid{};
    bool valid() const {return boot!=Id{}&&mount!=Id{}&&source!=Id{}&&cid!=Digest{};}
    bool operator==(const MediumId& b)const{
        return boot==b.boot&&mount==b.mount&&source==b.source&&cid==b.cid;
    }
};
class Arbiter;
struct Token {
    const Arbiter* owner=nullptr;
    MediumId card{};
    uint64_t serial=0, client=0;
    Id operation{};
    Mode mode=Mode::Detached;
    bool operator==(const Token& b)const{
        return owner==b.owner&&card==b.card&&serial==b.serial&&client==b.client&&
               operation==b.operation&&mode==b.mode;
    }
};
struct Transfer {Token token{};uint64_t serial=0;bool write=false;};
class Arbiter {
    Mode phase=Mode::Detached,target=Mode::Detached;
    Reason cause=Reason::None;
    MediumId media{};
    Token held[4]{};
    Transfer flight{};
    bool issued=false;
    uint64_t seq,deadline=0,until=0;
    bool occupied()const{
        for(const auto& t:held)if(t.serial)return true;
        return false;
    }
    uint64_t next(){
        if(seq==UINT64_MAX){revoke(Reason::Exhausted);return 0;}
        return ++seq;
    }
    bool owns(const Token& t)const{
        if(!t.serial||t.owner!=this||!(t.card==media))return false;
        for(const auto& e:held)if(e==t)return true;
        return false;
    }
public:
    explicit Arbiter(uint64_t last=0):seq(last){}
    Arbiter(const Arbiter&)=delete;
    Arbiter& operator=(const Arbiter&)=delete;
    Mode mode()const{return phase;}
    Reason reason()const{return cause;}
    bool busy()const{return flight.serial!=0;}
    void revoke(Reason r=Reason::Lost){
        phase=Mode::Blocked;cause=r;
        for(auto& t:held)t={};
        // Only matching driver completion can clear an outstanding DMA.
    }
    bool attach(const MediumId& m,bool driverReset){
        if(!driverReset||!m.valid()||busy()||occupied()||seq==UINT64_MAX||
           (phase!=Mode::Detached&&phase!=Mode::Blocked&&phase!=Mode::Sleep)||
           (m.boot==media.boot&&m.mount==media.mount))return false;
        media=m;phase=Mode::ProbeRO;cause=Reason::None;return true;
    }
    bool admit(bool clean){
        if(phase!=Mode::ProbeRO||occupied()||busy())return false;
        if(!clean){revoke(Reason::Invalid);return false;}
        phase=Mode::SharedRO;return true;
    }
    void tick(uint64_t now){
        if(phase!=Mode::Blocked&&((phase==Mode::Drain&&now>=deadline)||(busy()&&now>=until)))
            revoke(Reason::Timeout);
    }
    bool drain(Mode to,uint64_t now,uint64_t end,bool verifiedRecovery=false){
        tick(now);
        const bool legal=(phase==Mode::SharedRO&&(to==Mode::Exclusive||to==Mode::MSC||to==Mode::Sleep))||
            (phase==Mode::ProbeRO&&verifiedRecovery&&to==Mode::Exclusive)||
            (phase==Mode::Exclusive&&to==Mode::ProbeRO)||
            (phase==Mode::MSC&&to==Mode::Detached);
        if(!legal||now>=end)return false;
        deadline=end;target=to;phase=Mode::Drain;return true;
    }
    bool finishDrain(uint64_t now,bool handlesClosed){
        tick(now);
        if(phase!=Mode::Drain||occupied()||busy()||!handlesClosed)return false;
        phase=target;issued=false;return true;
    }
    bool acquire(Mode requested,uint64_t client,const Id& operation,Token& out){
        if((phase==Mode::Exclusive&&issued)||!client||requested!=phase||out.serial||
           (phase!=Mode::SharedRO&&phase!=Mode::Exclusive&&phase!=Mode::ProbeRO&&phase!=Mode::MSC)||
           (phase!=Mode::SharedRO&&occupied())||
           ((phase==Mode::Exclusive)!=(operation!=Id{})))return false;
        for(const auto& e:held)if(e.client==client)return false;
        for(auto& e:held)if(!e.serial){
            auto n=next();if(!n)return false;
            if(phase==Mode::Exclusive)issued=true;
            e={this,media,n,client,operation,phase};out=e;return true;
        }
        return false;
    }
    bool pin(const Token& t,const MediumId& observed) {
        if(!owns(t)||phase!=t.mode)return false;
        if(!(media==observed)){revoke();return false;}
        return true;
    }
    bool begin(const Token& t,const MediumId& observed,bool write,uint64_t now,uint64_t end,Transfer& out){
        tick(now);
        if(busy()||out.serial||now>=end||(write&&phase!=Mode::Exclusive)||!pin(t,observed))return false;
        auto n=next();if(!n)return false;
        until=end;flight={t,n,write};out=flight;return true;
    }
    bool complete(const Transfer& x,const MediumId& observed,uint64_t now,bool ok){
        tick(now);
        if(!busy()||x.serial!=flight.serial||!(x.token==flight.token)||x.write!=flight.write)return false;
        flight={};
        if(phase==Mode::Blocked)return false;
        if(!ok||!(observed==media)){revoke();return false;}
        return owns(x.token);
    }
    bool release(const Token& t){
        if(!owns(t)||(busy()&&flight.token==t))return false;
        for(auto& e:held)if(e==t){e={};return true;}
        return false;
    }
};
}
