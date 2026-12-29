#pragma once
#include "mylo/power_control.hpp"

namespace mylo {
// Only the durable adapter distinguishes virgin storage from I/O/corruption.
// Both inhibit normal charging; absence is not evidence that
// the previous charge did not finish (NVS can be erased during Arduino boot).
// ReadyFirstCycle is a separately commissioned state, never inferred from
// an empty store, UI percentage, software upgrade, or low BAT-node reading.
enum class RechargeRecord { Missing, StoreError, UnconfirmedCycle, FullHold, FaultLock, ReadyFirstCycle };
class RechargeStore {
public:
    virtual ~RechargeStore()=default;
    virtual RechargeRecord load()=0;
    virtual bool save(RechargeRecord record)=0; // success requires durable commit
};

constexpr std::uint32_t encode_recharge_record(RechargeRecord record) {
    switch(record){
        case RechargeRecord::UnconfirmedCycle:return 0x4d5111eeu;
        case RechargeRecord::FullHold:return 0x4d5122ddu;
        case RechargeRecord::FaultLock:return 0x4d5144bbu;
        case RechargeRecord::ReadyFirstCycle:return 0x4d518877u;
        default:return 0;
    }
}
constexpr RechargeRecord decode_recharge_record(std::uint32_t value) {
    switch(value){
        case 0x4d5111eeu:return RechargeRecord::UnconfirmedCycle;
        case 0x4d5122ddu:return RechargeRecord::FullHold;
        case 0x4d5144bbu:return RechargeRecord::FaultLock;
        case 0x4d518877u:return RechargeRecord::ReadyFirstCycle;
        default:return RechargeRecord::StoreError;
    }
}

struct RechargeProfile {
    bool calibrated=false;
    std::uint16_t restart_below_mv=0; // no provisioned production value
    std::uint32_t settle_ms=0,below_ms=0,max_age_ms=0,max_gap_ms=0;
    constexpr bool valid() const {
        // Additional permission only. The existing PowerControl start gate
        // still checks its own voltage, charger, timeout and fault limits.
        return calibrated && restart_below_mv>3200 &&
            restart_below_mv<PowerControl::charge_test_target_mv &&
            max_age_ms && max_age_ms<=5000 && max_gap_ms>=max_age_ms &&
            settle_ms>=max_gap_ms && below_ms>=max_gap_ms &&
            settle_ms<0x80000000u && below_ms<0x80000000u;
    }
};
struct RechargeSample {
    std::uint32_t generation=0,sampled_at_ms=0;
    std::uint16_t bat_mv=0;
    bool adc_valid=false,usb_valid=false,verified_hold=false,quiet=false,
        fault_free=false,pack_confirmed=false;
};

class RechargeHold {
public:
    explicit RechargeHold(RechargeStore& store,RechargeProfile profile={})
        :RechargeHold(store,profile,profile) {}
    // Commissioning and rearming have independent calibration. Missing is
    // never ReadyFirstCycle, and an empty restart profile keeps FullHold.
    RechargeHold(RechargeStore& store,RechargeProfile first,RechargeProfile restart)
        :store_(store),first_(first),restart_(restart) {}
    void begin() {
        record_=store_.load();cycle_=false;
        generation_seen_=false;break_window();
    }
    RechargeRecord record() const {return record_;}
    bool profile_valid() const {return selected().valid();}
    bool same_cycle() const {return cycle_;}
    bool reserved_sample_ok(std::uint32_t now,const RechargeSample& s,bool resuming) const {
        const auto& profile=selected();
        return cycle_ && record_==RechargeRecord::UnconfirmedCycle && !fault_pending_ &&
            profile.valid() && s.generation && s.adc_valid && s.usb_valid && s.verified_hold &&
            s.quiet && s.fault_free && s.pack_confirmed && s.bat_mv>=3200 &&
            (resuming||s.bat_mv<profile.restart_below_mv) &&
            std::uint32_t(now-s.sampled_at_ms)<=profile.max_age_ms;
    }
    bool fault_pending() const {return fault_pending_;}
    void interrupt_measurements(){break_window();}
    void cancel_cycle(){cycle_=false;break_window();}

    bool observe(std::uint32_t now,const RechargeSample& s) {
        const auto& profile_=selected();
        const auto diff=std::uint32_t(s.generation-generation_);
        const bool newer=s.generation && (!generation_seen_ || (diff && diff<0x80000000u));
        const bool allowed_record=record_==RechargeRecord::FullHold||record_==RechargeRecord::ReadyFirstCycle;
        if(fault_pending_ || !allowed_record || !profile_.valid() || !s.generation ||
           !s.adc_valid || !s.usb_valid || !s.verified_hold || !s.quiet ||
           !s.fault_free || !s.pack_confirmed || s.bat_mv<3200 ||
           std::uint32_t(now-s.sampled_at_ms)>profile_.max_age_ms) {
            break_window();
            if(newer)remember(s);
            return false;
        }
        // A cached result can preserve, but cannot extend, a window. An
        // invalid/replayed/modified generation always breaks the evidence.
        if(!newer){
            if(quiet_ && s.generation==generation_ && s.sampled_at_ms==sample_ms_ &&
               s.bat_mv==sample_mv_)return eligible_;
            break_window();return false;
        }
        const auto gap=std::uint32_t(s.sampled_at_ms-sample_ms_);
        if(!quiet_ || !gap || gap>profile_.max_gap_ms){
            break_window();quiet_=true;quiet_since_=s.sampled_at_ms;
        }
        remember(s);
        if(std::uint32_t(sample_ms_-quiet_since_)<profile_.settle_ms || s.bat_mv>=profile_.restart_below_mv){
            low_=eligible_=false;return false;
        }
        if(!low_){low_=true;low_since_=sample_ms_;return false;}
        eligible_=std::uint32_t(sample_ms_-low_since_)>=profile_.below_ms;
        return eligible_;
    }
    bool reserve_cycle(std::uint32_t now,const RechargeSample& s) {
        if(!observe(now,s))return false;
        break_window();
        // Persist before returning permission, not only after PMU completion.
        // A reset or lost completion acknowledgement cannot reopen this cycle.
        reserved_first_=record_==RechargeRecord::ReadyFirstCycle;
        cycle_=commit(RechargeRecord::UnconfirmedCycle);return cycle_;
    }
    bool normal_completed(const ChargeTestEnd& end,bool held_now) {
        const bool ours=cycle_;cancel_cycle();
        if(!ours || record_!=RechargeRecord::UnconfirmedCycle ||
           !end.present || !end.usb || end.result!=ChargeTestResult::Completed ||
           !end.verified_hold || !held_now || !end.adc_sampled ||
           !end.adc_generation || end.adc_age_ms>5000)return false;
        const auto sampled=decode_power(end.registers);
        const auto& v=end.registers.values;
        if(!sampled.available || !sampled.adc_valid || !sampled.battery_voltage_valid ||
           !sampled.usb_voltage_valid || sampled.source!=PowerSource::Usb ||
           sampled.charge!=ChargeState::Complete || !sampled.faults_valid ||
           sampled.fault_current || sampled.thermal_regulation ||
           !(v[3]&0x10) || !(v[0x11]&0x80) || !(v[0x0b]&4))return false;
        // Never allow the captured pre-inhibit ADC generation as held evidence.
        generation_seen_=end.adc_generation!=0;generation_=end.adc_generation;
        return commit(RechargeRecord::FullHold);
    }
    void fault(bool verified_hold) {
        cancel_cycle();fault_pending_=record_!=RechargeRecord::FaultLock;
        persist_fault_if_held(verified_hold);
    }
    void persist_fault_if_held(bool verified_hold) {
        // Immediately block in RAM, but do not perform NVS I/O while an
        // emergency stop is not verified. Unknown already fails closed.
        if(verified_hold && fault_pending_ &&
           (record_==RechargeRecord::FullHold || record_==RechargeRecord::UnconfirmedCycle ||
            record_==RechargeRecord::ReadyFirstCycle)){
            if(commit(RechargeRecord::FaultLock))fault_pending_=false;
        }
    }
private:
    RechargeStore& store_;
    const RechargeProfile first_,restart_;
    bool reserved_first_=false;
    const RechargeProfile& selected() const {
        return (cycle_?reserved_first_:record_==RechargeRecord::ReadyFirstCycle)?first_:restart_;
    }
    RechargeRecord record_=RechargeRecord::StoreError;
    bool cycle_=false,generation_seen_=false,quiet_=false,low_=false,eligible_=false,fault_pending_=false;
    std::uint32_t generation_=0,sample_ms_=0,quiet_since_=0,low_since_=0;
    std::uint16_t sample_mv_=0;
    void break_window(){quiet_=low_=eligible_=false;}
    void remember(const RechargeSample& s) {
        generation_seen_=true;generation_=s.generation;sample_ms_=s.sampled_at_ms;sample_mv_=s.bat_mv;
    }
    bool commit(RechargeRecord next) {
        if(!store_.save(next) || store_.load()!=next){record_=RechargeRecord::StoreError;return false;}
        record_=next;return true;
    }
};
}