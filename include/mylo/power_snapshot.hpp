#pragma once
#include "mylo/power.hpp"
#include <cstdint>
#include <initializer_list>

namespace mylo::powertrace {
enum class Phase : std::uint8_t { Missing, BeforeSleep, TimerPreWrite, StartPreWrite, AfterInhibitAttempt, AfterInit };
inline constexpr std::uint32_t profile_mask=0x1f8u|(1u<<0x0b)|(1u<<0x11)|(1u<<0x14);

struct Snapshot {
    std::uint64_t us=0; // ESP32 boot-relative; don't subtract across boots.
    std::uint32_t observed=0;
    std::uint8_t regs[21]{};
    Phase phase=Phase::Missing;
    std::uint8_t read_error=0xff, outcome=0, fault_history=0, fault_current=0;
    bool fault_valid=false;
    constexpr void set(std::uint8_t reg,std::uint8_t value) {
        if(reg>=21||!(profile_mask&(1u<<reg)))return;
        regs[reg]=value;observed|=1u<<reg;
    }
    constexpr bool has(std::uint8_t reg) const {return reg<21&&(observed&(1u<<reg))!=0;}
    constexpr bool complete() const {return observed==profile_mask&&read_error==0xff;}
    constexpr void error(std::uint8_t reg) {if(read_error==0xff)read_error=reg;}
};

class PassiveRead {
public:
    explicit PassiveRead(Snapshot* snapshot=nullptr):snapshot_(snapshot){}
    void read(std::uint8_t reg,bool ok,std::uint8_t value) {
        if(!snapshot_)return;
        if(!ok)snapshot_->error(reg);
        else if(!snapshot_->has(reg))snapshot_->set(reg,value);
    }
    void before_write() {snapshot_=nullptr;}
private:
    Snapshot* snapshot_;
};

inline Snapshot after_init(const PowerRegisters& raw,std::uint64_t us) {
    Snapshot s{};s.phase=Phase::AfterInit;s.us=us;
    s.fault_history=raw.fault_history;s.fault_current=raw.fault_current;s.fault_valid=raw.faults_valid;
    if(raw.valid)for(std::uint8_t reg=0;reg<21;++reg)s.set(reg,raw.values[reg]);
    // Only the owner above read the latch. Report validity separately.
    return s;
}

struct Record {
    std::uint32_t tag=0, cycle=0, boot=0, sleep_boot=0, checksum=0;
    Snapshot a{},b{},c{};
};
inline constexpr std::uint32_t tag=0x52375031; // R7P1, RTC layout/version
inline std::uint32_t checksum(const Record& r) {
    // Integrity against torn/garbled retention, not authenticity. Hash only
    // serialized fields, not platform padding or the seal itself.
    std::uint32_t v=2166136261u;
    const auto mix=[&](std::uint64_t value,unsigned n) {
        for(unsigned i=0;i<n;++i){v=(v^std::uint8_t(value))*16777619u;value>>=8;}
    };
    mix(r.tag,4);mix(r.cycle,4);mix(r.boot,4);mix(r.sleep_boot,4);
    for(const Snapshot* s:{&r.a,&r.b,&r.c}){
        mix(s->us,8);mix(s->observed,4);
        for(auto byte:s->regs)mix(byte,1);
        mix(static_cast<std::uint8_t>(s->phase),1);mix(s->read_error,1);mix(s->outcome,1);
        mix(s->fault_history,1);mix(s->fault_current,1);mix(s->fault_valid,1);
    }
    return v;
}
inline bool valid(const Record& r) {
    if(r.tag!=tag||r.checksum!=checksum(r))return false;
    for(const Snapshot* s:{&r.a,&r.b,&r.c})
        if((s->observed&~profile_mask)!=0||s->phase>Phase::AfterInit)return false;
    return true;
}
inline void seal(Record& r) {r.tag=tag;r.checksum=checksum(r);}
}
