#include "mylo/usb_charging.hpp"
#include <cstring>
namespace mylo {
void UsbCharging::begin(std::uint32_t now) {
    state_=UsbChargeState::Waiting;latched_=usb_candidate_=absence_candidate_=diagnostic_=false;
    work_depth_=0;work_resume_=false;budget_running_=false;
    last_completion_automatic_=false;absence_confirmed_=false;session_=0;
    control_.begin(now);
}
void UsbCharging::tick(std::uint32_t now) {
    const bool was_active=control_.charging_active();
    control_.tick(now);
    auto s=control_.status(now);
    const bool absent=s.available&&s.adc_valid&&s.source==PowerSource::Battery;
    if(absent) {
        usb_candidate_=false;
        if(!absence_candidate_) {absence_candidate_=true;absence_since_=now;}
        if(std::uint32_t(now-absence_since_)>=300) {
            if(!absence_confirmed_) {++session_;absence_confirmed_=true;}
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
            case ChargeTestResult::Completed:state_=UsbChargeState::Complete;break;
            case ChargeTestResult::Expired:state_=UsbChargeState::TimedOut;break;
            case ChargeTestResult::UsbLost:state_=UsbChargeState::Waiting;break;
            case ChargeTestResult::UserStopped:state_=UsbChargeState::Paused;break;
            default:state_=UsbChargeState::Fault;break;
        }
    }
    if(control_.charging_active()) {state_=UsbChargeState::Charging;return;}
    if(s.control_error||(s.faults_valid&&s.fault_current)) {
        work_resume_=false;
        latched_=true;state_=UsbChargeState::Fault;usb_candidate_=false;return;
    }
    const char* error=control_.error();
    if(std::strcmp(error,"none")&&std::strcmp(error,"adc_busy")&&std::strcmp(error,"input_detection")) {
        work_resume_=false;
        latched_=true;state_=UsbChargeState::Fault;usb_candidate_=false;return;
    }
    const bool usb=s.available&&s.adc_valid&&s.source==PowerSource::Usb&&s.usb_voltage_valid;
    if(budget_running_&&state_==UsbChargeState::Preparing&&
       std::uint32_t(now-budget_started_)>=PowerControl::usb_charge_duration_ms) {
        work_resume_=false;latched_=true;state_=UsbChargeState::TimedOut;return;
    }
    if(work_depth_) {usb_candidate_=false;return;}
    if(!usb) {usb_candidate_=false;if(!latched_)state_=UsbChargeState::Waiting;return;}
    if(latched_)return;
    state_=UsbChargeState::Preparing;
    if(!usb_candidate_) {usb_candidate_=true;usb_since_=now;return;}
    if(std::uint32_t(now-usb_since_)<1000)return;
    latched_=true;usb_candidate_=false;
    const auto remaining=budget_running_?PowerControl::usb_charge_duration_ms-std::uint32_t(now-budget_started_):PowerControl::usb_charge_duration_ms;
    if(control_.start_usb_charge(now,remaining)) {
        if(!budget_running_){budget_running_=true;budget_started_=now;}
        state_=UsbChargeState::Charging;
    }
    else state_=UsbChargeState::Fault;
}
bool UsbCharging::pause(std::uint32_t now) {
    work_resume_=false;
    latched_=true;usb_candidate_=false;diagnostic_=false;
    const bool ok=control_.stop_charge_test(now);
    state_=ok?UsbChargeState::Paused:UsbChargeState::Fault;return ok;
}
bool UsbCharging::resume(std::uint32_t now) {
    if(work_depth_)return false;
    if(control_.charging_active())return false;
    const auto s=control_.status(now);
    if(s.control_error||!s.available||!s.adc_valid||s.source!=PowerSource::Usb||
       !s.faults_valid||s.fault_current)return false;
    diagnostic_=false;latched_=false;usb_candidate_=false;budget_running_=false;state_=UsbChargeState::Preparing;
    return true;
}
bool UsbCharging::begin_diagnostic(std::uint32_t now) {
    if(work_depth_)return false;
    if(control_.charging_active())return false;
    latched_=true;usb_candidate_=false;budget_running_=false;
    const bool ok=control_.start_charge_test(now);diagnostic_=ok;
    state_=ok?UsbChargeState::Charging:UsbChargeState::Fault;return ok;
}
bool UsbCharging::finish_diagnostic(std::uint32_t now) {return pause(now);}
bool UsbCharging::begin_work(std::uint32_t now) {
    if(diagnostic_||control_.charge_test_active())return false;
    if(work_depth_) {if(work_depth_==~0u)return false;++work_depth_;return true;}
    const bool wanted=state_==UsbChargeState::Preparing||
        (state_==UsbChargeState::Charging&&control_.usb_charge_active());
    if(!control_.prepare_work_hold(now)) {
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
    const bool wanted=work_resume_;work_resume_=false;
    if(!control_.prepare_work_hold(now)) {
        latched_=true;state_=UsbChargeState::Fault;usb_candidate_=false;return;
    }
    control_.tick(now);
    const auto s=control_.status(now);
    if(s.control_error||(s.faults_valid&&s.fault_current)) {
        latched_=true;state_=UsbChargeState::Fault;usb_candidate_=false;return;
    }
    if(wanted) {
        usb_candidate_=false;
        if(budget_running_&&std::uint32_t(now-budget_started_)>=PowerControl::usb_charge_duration_ms) {
            latched_=true;state_=UsbChargeState::TimedOut;return;
        }
        if(s.available&&s.source==PowerSource::Usb&&s.faults_valid&&control_.hold_verified()) {
            latched_=false;state_=UsbChargeState::Preparing;
        } else {latched_=true;state_=UsbChargeState::Waiting;}
    }
}
PowerStatus UsbCharging::status(std::uint32_t now) const {
    auto s=control_.status(now);
    s.automatic_charge_enabled=!diagnostic_;
    s.usb_charge_automatic=state_==UsbChargeState::Complete?
        last_completion_automatic_:!diagnostic_;
    s.usb_charge_session=session_;
    s.usb_charge_state=state_;return s;
}
}
