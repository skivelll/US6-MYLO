#include "mylo/usb_charging.hpp"
#include <cstring>
namespace mylo {
void UsbCharging::begin(std::uint32_t now,bool cold_power_on) {
    origin_=cold_power_on?Origin::WaitingBattery:Origin::Denied;
    awake_ready_=false;origin_record_=RechargeRecord::StoreError;
    origin_generation_=origin_sample_at_=origin_edge_at_=0;battery_sample_seen_=false;
    state_=UsbChargeState::Waiting;latched_=usb_candidate_=absence_candidate_=diagnostic_=false;
    work_depth_=0;work_resume_=false;budget_running_=false;
    last_completion_automatic_=false;absence_confirmed_=false;session_=0;
    recharge_initialized_=false;proof_epoch_=proof_high_water_=proof_generation_=0;
    if(recharge_)recharge_->cancel_cycle();
    control_.begin(now);
    read_recharge_record_if_held();
    if(recharge_)observe_origin(now,control_.status(now));
}
void UsbCharging::read_recharge_record_if_held() {
    // Defer even a read while the physical inhibit cannot be verified.
    if(recharge_&&control_.hold_verified()){
        if(!recharge_initialized_){recharge_->begin();recharge_initialized_=true;}
        recharge_->persist_fault_if_held(true);
    }
}
std::uint32_t UsbCharging::qualified_epoch() const {
    return evidence_?evidence_->qualified_epoch():0;
}
void UsbCharging::sync_evidence(std::uint32_t now) {
    if(!recharge_)return;
    auto current=qualified_epoch();
    if(current==proof_epoch_)return;
    const auto delta=std::uint32_t(current-proof_high_water_);
    if(current&&proof_high_water_&&(!delta||delta>=0x80000000u))current=0;
    if(current==proof_epoch_)return;
    if(current)proof_high_water_=current;
    proof_epoch_=current;proof_generation_=control_.adc_generation();
    recharge_->interrupt_measurements();
    usb_candidate_=false;
    if(recharge_->same_cycle()) {
        recharge_->cancel_cycle();work_resume_=false;latched_=true;
        state_=UsbChargeState::Paused;
    }
    // Abandon a conversion that started before the new evidence epoch;
    // PowerControl will wait for that conversion then request its own.
    if(!control_.prepare_work_hold(now)) {
        recharge_->fault(control_.hold_verified());
        latched_=true;state_=UsbChargeState::Fault;
    }
}
RechargeSample UsbCharging::held_sample(const PowerStatus& s,std::uint32_t now) const {
    const auto raw=control_.registers(now);
    const auto& v=raw.values;
    return {control_.adc_generation(),control_.adc_sample_ms(),s.bat_mv,
        s.available&&s.adc_valid&&s.battery_voltage_valid,
        s.source==PowerSource::Usb&&s.usb_voltage_valid&&(v[0x11]&0x80)&&
            (v[0x0b]&4)&&!(v[3]&0x20)&&(v[0x0b]>>5)!=7,
        control_.hold_verified()&&s.charge_inhibited&&!s.charging_active&&s.charge==ChargeState::Held,
        !work_depth_&&!diagnostic_&&!(v[0x13]&0xc0),
        s.faults_valid&&!s.fault_current&&!s.control_error&&!s.thermal_regulation,
        // First ADC generation must have completed AFTER proof changed.
        proof_epoch_&&control_.adc_generation()!=proof_generation_};
}
bool UsbCharging::origin_history_ok() const {
    if(!evidence_)return false;
    const auto history=evidence_->discharge_history();
    if(origin_record_==RechargeRecord::FullHold)return history==DischargeHistory::HealthyAfterFull;
    return origin_record_==RechargeRecord::ReadyFirstCycle&&
        (history==DischargeHistory::Healthy||history==DischargeHistory::HealthyAfterFull);
}
void UsbCharging::observe_origin(std::uint32_t now,const PowerStatus& s) {
    if(!recharge_||origin_==Origin::Denied)return;
    const auto raw=control_.registers(now);
    const auto& v=raw.values;
    const bool bus=v[0x11]&0x80,pg=v[0x0b]&4;
    const unsigned source=v[0x0b]>>5;
    const bool external=bus||pg||source!=0;
    const bool usb_confirmed=bus&&pg&&source>=1&&source<=6;
    // Unknown history cannot be manufactured from BAT node after a power cut.
    if(!raw.valid||!s.available||s.control_error||!s.faults_valid||s.fault_current||
       s.thermal_regulation||(v[3]&0x20)||source==7||
       (evidence_&&evidence_->discharge_history()==DischargeHistory::Critical)) {
        origin_=Origin::Denied;return;
    }
    if(origin_==Origin::Attached){
        // A genuine detach ends attachment permission. A completed cycle may
        // later qualify from new battery evidence, never while USB remains present.
        if(!external){
            if(recharge_->record()!=RechargeRecord::FullHold||recharge_->same_cycle()){
                origin_=Origin::Denied;return;
            }
            origin_=Origin::WaitingBattery;origin_record_=RechargeRecord::FullHold;
            battery_sample_seen_=false;
        }else{
            if(!usb_confirmed||!origin_history_ok())origin_=Origin::Denied;
            return;
        }
    }
    if(origin_==Origin::UsbPending){
        if(!external||!origin_history_ok()||std::uint32_t(now-origin_edge_at_)>5000){origin_=Origin::Denied;return;}
        if(!s.adc_valid)return; // bounded wait for new, post-edge conversion
        if(!usb_confirmed||s.source!=PowerSource::Usb||!s.usb_voltage_valid||
           !s.battery_voltage_valid||control_.adc_generation()==origin_generation_){
            origin_=Origin::Denied;return;
        }
        origin_=Origin::Attached;return;
    }
    if(external||s.source==PowerSource::Usb){
        // An insertion before full awake battery qualification (including boot
        // or reset with a cable attached) cannot be reclassified on this boot.
        if(origin_!=Origin::BatteryReady||!awake_ready_||!origin_history_ok()||
           std::uint32_t(now-origin_sample_at_)>5000){origin_=Origin::Denied;return;}
        origin_=Origin::UsbPending;origin_edge_at_=now;
        // The PowerControl transition invalidates pre-edge ADC even if BUS_GD
        // appears mid-poll. Do not reuse the battery generation as USB proof.
        return;
    }
    if(s.adc_valid&&s.source==PowerSource::Battery&&s.battery_voltage_valid&&s.bat_mv<3200){
        origin_=Origin::Denied;return;
    }
    if(origin_record_!=recharge_->record()){
        origin_record_=recharge_->record();battery_sample_seen_=false;origin_=Origin::WaitingBattery;
    }
    if(!awake_ready_||!origin_history_ok()||!s.adc_valid||s.source!=PowerSource::Battery||
       !s.voltage_is_battery||!s.battery_voltage_valid||!s.system_voltage_valid||
       !control_.hold_verified()||!control_.adc_generation()){
        origin_=Origin::WaitingBattery;battery_sample_seen_=false;return;
    }
    const auto generation=control_.adc_generation(), at=control_.adc_sample_ms();
    if(generation==origin_generation_&&battery_sample_seen_)return;
    const bool continuous=battery_sample_seen_&&generation!=origin_generation_&&
        std::uint32_t(at-origin_sample_at_)<=5000 && at!=origin_sample_at_;
    origin_generation_=generation;origin_sample_at_=at;battery_sample_seen_=true;
    origin_=continuous?Origin::BatteryReady:Origin::WaitingBattery;
}
bool UsbCharging::permit_enable(std::uint32_t now) const {
    return recharge_ && origin_ready() && proof_epoch_ && !work_depth_ && !diagnostic_ &&
        recharge_->reserved_sample_ok(now,held_sample(control_.status(now),now),budget_running_) &&
        qualified_epoch()==proof_epoch_;
}
void UsbCharging::tick(std::uint32_t now) {
    sync_evidence(now);
    const bool was_active=control_.charging_active();
    control_.tick(now);
    read_recharge_record_if_held();
    auto s=control_.status(now);
    const bool absent=s.available&&s.adc_valid&&s.source==PowerSource::Battery;
    if(absent) {
        usb_candidate_=false;
        if(!absence_candidate_) {absence_candidate_=true;absence_since_=now;}
        if(std::uint32_t(now-absence_since_)>=300) {
            if(!absence_confirmed_) {
                ++session_;absence_confirmed_=true;
                if(recharge_)recharge_->cancel_cycle();
            }
            latched_=false;diagnostic_=false;state_=UsbChargeState::Waiting;
            last_completion_automatic_=false;
            if(work_depth_)work_resume_=false;
            budget_running_=false;
        }
    } else {
        absence_candidate_=false;
        if(s.available&&s.adc_valid&&s.source==PowerSource::Usb)absence_confirmed_=false;
    }
    if(was_active&&!control_.charging_active()) {
        latched_=true;last_completion_automatic_=!diagnostic_;
        diagnostic_=false;
        switch(s.charge_test_result) {
            case ChargeTestResult::Completed:
                state_=UsbChargeState::Complete;
                if(recharge_&&last_completion_automatic_) {
                    if(recharge_->normal_completed(control_.saved_charge_end(),control_.hold_verified()))
                        budget_running_=false; // only verified normal completion ends the old budget
                    else {
                        recharge_->fault(control_.hold_verified());state_=UsbChargeState::Fault;
                    }
                }
                break;
            case ChargeTestResult::Expired:
                if(recharge_)recharge_->cancel_cycle();
                state_=UsbChargeState::TimedOut;break;
            case ChargeTestResult::UsbLost:
                if(recharge_)recharge_->cancel_cycle();
                state_=UsbChargeState::Waiting;break;
            case ChargeTestResult::UserStopped:
                if(recharge_)recharge_->cancel_cycle();
                state_=UsbChargeState::Paused;break;
            default:
                if(recharge_)recharge_->fault(control_.hold_verified());
                state_=UsbChargeState::Fault;break;
        }
    }
    observe_origin(now,s);
    if(recharge_&&!origin_ready()&&control_.charging_active()){
        // Losing independent origin/history during an active cycle also stops it;
        // do not hide a PMU terminal outcome which was handled above.
        pause(now);return;
    }
    if(control_.charging_active()) {state_=UsbChargeState::Charging;return;}
    if(s.control_error||(s.faults_valid&&s.fault_current)) {
        if(recharge_)recharge_->fault(control_.hold_verified());
        work_resume_=false;
        latched_=true;state_=UsbChargeState::Fault;usb_candidate_=false;return;
    }
    const char* error=control_.error();
    if(std::strcmp(error,"none")&&std::strcmp(error,"adc_busy")&&std::strcmp(error,"input_detection")) {
        if(recharge_)recharge_->fault(control_.hold_verified());
        work_resume_=false;
        latched_=true;state_=UsbChargeState::Fault;usb_candidate_=false;return;
    }
    const bool usb=s.available&&s.adc_valid&&s.source==PowerSource::Usb&&s.usb_voltage_valid;
    if(budget_running_&&state_==UsbChargeState::Preparing&&
       std::uint32_t(now-budget_started_)>=PowerControl::usb_charge_duration_ms) {
        if(recharge_)recharge_->cancel_cycle();
        work_resume_=false;latched_=true;state_=UsbChargeState::TimedOut;return;
    }
    const auto sample=recharge_?held_sample(s,now):RechargeSample{};
    const bool ready=recharge_&&origin_ready()&&recharge_->observe(now,sample);
    if(recharge_&&!origin_ready())recharge_->interrupt_measurements();
    if(work_depth_) {usb_candidate_=false;return;}
    if(!usb) {
        usb_candidate_=false;
        if(!latched_)state_=recharge_&&absent?UsbChargeState::RechargeHold:UsbChargeState::Waiting;
        return;
    }
    // No maintenance/rearm on the same USB connection after completion.
    if(latched_)return;
    if(recharge_&&!origin_ready()){
        usb_candidate_=false;
        if(recharge_->same_cycle())recharge_->cancel_cycle();
        state_=recharge_->record()==RechargeRecord::FaultLock?UsbChargeState::Fault:UsbChargeState::RechargeHold;
        return;
    }
    const bool resume_same_cycle=recharge_&&recharge_->same_cycle()&&sample.generation&&
        sample.adc_valid&&sample.usb_valid&&sample.verified_hold&&sample.quiet&&
        sample.fault_free&&sample.pack_confirmed;
    if(recharge_&&!ready&&!resume_same_cycle){
        usb_candidate_=false;
        state_=recharge_->record()==RechargeRecord::FaultLock?UsbChargeState::Fault:UsbChargeState::RechargeHold;
        return;
    }
    // Never consume durable commissioning state for a prohibited start.
    if(control_.inhibit_only()) {usb_candidate_=false;state_=UsbChargeState::RechargeHold;return;}
    if(latched_)latched_=false;
    state_=UsbChargeState::Preparing;
    if(!usb_candidate_) {usb_candidate_=true;usb_since_=now;return;}
    if(std::uint32_t(now-usb_since_)<1000)return;
    latched_=true;usb_candidate_=false;
    const auto remaining=budget_running_?PowerControl::usb_charge_duration_ms-std::uint32_t(now-budget_started_):PowerControl::usb_charge_duration_ms;
    if(recharge_&&!recharge_->same_cycle()){
        if(!proof_epoch_ || qualified_epoch()!=proof_epoch_ || !recharge_->reserve_cycle(now,sample)){
            state_=UsbChargeState::RechargeHold;return;
        }
        // NVS can block. Never consume a conversion begun before its readback.
        // Leave the reservation durable across any reset or witness loss.
        if(qualified_epoch()!=proof_epoch_){
            recharge_->cancel_cycle();state_=UsbChargeState::Paused;return;
        }
        if(!control_.prepare_work_hold(now)){
            recharge_->fault(control_.hold_verified());state_=UsbChargeState::Fault;return;
        }
        latched_=false;return;
    }
    if(recharge_&&!permit_enable(now)){
        recharge_->cancel_cycle();state_=UsbChargeState::RechargeHold;return;
    }
    if(control_.start_usb_charge(now,remaining,recharge_?this:nullptr)) {
        if(!budget_running_){budget_running_=true;budget_started_=now;}
        state_=UsbChargeState::Charging;
    }
    else {
        if(recharge_)recharge_->fault(control_.hold_verified());
        state_=UsbChargeState::Fault;
    }
}
bool UsbCharging::pause(std::uint32_t now) {
    if(recharge_)recharge_->cancel_cycle();
    work_resume_=false;
    latched_=true;usb_candidate_=false;diagnostic_=false;
    const bool ok=control_.stop_charge_test(now);
    if(!ok&&recharge_)recharge_->fault(control_.hold_verified());
    state_=ok?UsbChargeState::Paused:UsbChargeState::Fault;return ok;
}
bool UsbCharging::resume(std::uint32_t now) {
    // The existing Resume button is not a calibrated recharge override.
    if(recharge_||work_depth_)return false;
    if(control_.charging_active())return false;
    const auto s=control_.status(now);
    if(s.control_error||!s.available||!s.adc_valid||s.source!=PowerSource::Usb||
       !s.faults_valid||s.fault_current)return false;
    diagnostic_=false;latched_=false;usb_candidate_=false;budget_running_=false;state_=UsbChargeState::Preparing;
    return true;
}
bool UsbCharging::begin_diagnostic(std::uint32_t now) {
    // Service charging is legacy-only, never a permit for a managed cycle.
    if(recharge_||work_depth_)return false;
    if(control_.charging_active())return false;
    latched_=true;usb_candidate_=false;budget_running_=false;
    const bool ok=control_.start_charge_test(now);diagnostic_=ok;
    state_=ok?UsbChargeState::Charging:UsbChargeState::Fault;return ok;
}
bool UsbCharging::finish_diagnostic(std::uint32_t now) {return pause(now);}
bool UsbCharging::begin_work(std::uint32_t now) {
    if(diagnostic_||control_.charge_test_active())return false;
    if(work_depth_) {if(work_depth_==~0u)return false;++work_depth_;return true;}
    if(recharge_)recharge_->interrupt_measurements();
    const bool wanted=state_==UsbChargeState::Preparing||
        (state_==UsbChargeState::Charging&&control_.usb_charge_active());
    if(!control_.prepare_work_hold(now)) {
        if(recharge_)recharge_->fault(control_.hold_verified());
        work_resume_=false;latched_=true;usb_candidate_=false;state_=UsbChargeState::Fault;return false;
    }
    work_depth_=1;work_resume_=wanted;usb_candidate_=false;
    if(wanted){latched_=true;state_=UsbChargeState::Preparing;}
    return true;
}
void UsbCharging::end_work(std::uint32_t now) {
    if(!work_depth_)return;
    if(--work_depth_)return;
    // Re-poll while charging is inhibited. ADC may still require a new sample;
    // ordinary tick must obtain it and debounce USB before any enable write.
    sync_evidence(now);
    const bool wanted=work_resume_;work_resume_=false;
    if(!control_.prepare_work_hold(now)) {
        if(recharge_)recharge_->fault(control_.hold_verified());
        latched_=true;state_=UsbChargeState::Fault;usb_candidate_=false;return;
    }
    control_.tick(now);
    const auto s=control_.status(now);
    if(s.control_error||(s.faults_valid&&s.fault_current)) {
        if(recharge_)recharge_->fault(control_.hold_verified());
        latched_=true;state_=UsbChargeState::Fault;usb_candidate_=false;return;
    }
    if(wanted) {
        usb_candidate_=false;
        if(budget_running_&&std::uint32_t(now-budget_started_)>=PowerControl::usb_charge_duration_ms) {
            if(recharge_)recharge_->cancel_cycle();
            latched_=true;state_=UsbChargeState::TimedOut;return;
        }
        if(s.available&&s.source==PowerSource::Usb&&s.faults_valid&&control_.hold_verified()) {
            latched_=false;state_=UsbChargeState::Preparing;
        } else {
            if(recharge_)recharge_->cancel_cycle();
            latched_=true;state_=UsbChargeState::Waiting;
        }
    }
}
ChargeBlockReason UsbCharging::block_reason(const PowerStatus& s,std::uint32_t now) const {
    using B=ChargeBlockReason;
    if(!recharge_)return B::None;
    if(s.control_error)return B::HoldUnverified;
    if(s.faults_valid&&s.fault_current)return B::ControllerFault;
    if(recharge_->fault_pending()||recharge_->record()==RechargeRecord::FaultLock)return B::FaultLock;
    if(state_==UsbChargeState::TimedOut)return B::Timeout;
    if(work_depth_)return B::WorkPause;
    if(state_==UsbChargeState::Paused)return B::Paused;
    if(s.charging_active)return B::None;
    if(!s.available||!s.adc_valid)return B::MissingAdc;
    if(s.thermal_regulation)return B::Thermal;
    const auto record=recharge_->record();
    if(!recharge_initialized_||record==RechargeRecord::StoreError)return B::Storage;
    if(record==RechargeRecord::UnconfirmedCycle&&!recharge_->same_cycle())return B::UnconfirmedCycle;
    if(s.source!=PowerSource::Usb)return B::NoUsb;
    const auto sample=held_sample(s,now);
    if(!sample.usb_valid||!sample.adc_valid||!sample.verified_hold||
        !sample.quiet||!sample.fault_free)return B::Prerequisites;
    if(!recharge_->profile_valid())return B::ProfileUnverified;
    if(!origin_ready()||!sample.pack_confirmed || qualified_epoch()!=proof_epoch_)return B::PackUnverified;
    if(record==RechargeRecord::Missing)return B::CommissioningMissing;
    if(state_==UsbChargeState::Preparing)return B::Qualifying;
    if(record==RechargeRecord::FullHold)return B::FullHold;
    return B::Qualifying;
}
PowerStatus UsbCharging::status(std::uint32_t now) const {
    auto s=control_.status(now);
    s.managed_charge=recharge_!=nullptr;
    // Reports capability only, not permission or a claim about the PMU.
    s.automatic_charge_enabled=!control_.inhibit_only()&&!diagnostic_&&
        (!recharge_||(origin_ready()&&recharge_->profile_valid()&&proof_epoch_&&qualified_epoch()==proof_epoch_));
    s.usb_charge_automatic=state_==UsbChargeState::Complete?
        last_completion_automatic_:s.automatic_charge_enabled;
    s.charge_block=block_reason(s,now);
    s.usb_charge_session=session_;
    s.usb_charge_state=state_;return s;
}
}
