#include "mylo/power_control.hpp"
#include <cstring>
#include <initializer_list>

namespace mylo {
namespace {
ChargeEndCause default_cause(ChargeTestResult result) {
    switch(result) {
        case ChargeTestResult::Completed:return ChargeEndCause::Completed;
        case ChargeTestResult::UserStopped:return ChargeEndCause::UserStop;
        case ChargeTestResult::Expired:return ChargeEndCause::Timeout;
        case ChargeTestResult::IoError:return ChargeEndCause::IoError;
        case ChargeTestResult::ConfigChanged:return ChargeEndCause::ConfigChanged;
        case ChargeTestResult::UsbLost:return ChargeEndCause::UsbLost;
        case ChargeTestResult::Fault:return ChargeEndCause::ControllerFault;
        case ChargeTestResult::Stale:return ChargeEndCause::StaleAdc;
        case ChargeTestResult::AdcTimeout:return ChargeEndCause::AdcTimeout;
        default:return ChargeEndCause::Unspecified;
    }
}
}
void PowerControl::fail(const char* reason) {
    raw_.valid=false;raw_.adc_fresh=false;sampled_=false;pending_=false;
    hold_verified_=false;error_=reason;
}
bool PowerControl::read(std::uint8_t reg,std::uint8_t& value) {
    if(bus_.read(reg,value)) return true;
    fail("i2c_read");return false;
}
bool PowerControl::update(std::uint8_t reg,std::uint8_t value) {
    if(!bus_.write(reg,value)) {fail("i2c_write");return false;}
    std::uint8_t actual=0;
    if(!read(reg,actual)) return false;
    // CONV_START may self-clear if conversion already completed. Other bits
    // must match exactly; all non-ADC configuration is preserved.
    const auto mask=reg==0x02?0x7f:0xff;
    if((actual&mask)!=(value&mask)) {fail("write_verify");return false;}
    return true;
}
// Only after identity, CHG inhibit and watchdog disable have been read back.
// Do not touch input power, compensation, safety timers or VRECHG/BATLOWV.
bool PowerControl::inhibited_limits(bool& changed) {
    std::uint8_t before[3]{};
    for(unsigned i=0;i<3;++i)if(!read(4+i,before[i]))return false;
    const std::uint8_t desired[]{2,0,static_cast<std::uint8_t>(0x40|(before[2]&3))};
    for(unsigned i=0;i<3;++i) {
        if(before[i]==desired[i])continue;
        std::uint8_t cfg=0;
        if(!read(3,cfg))return false;
        if(cfg&0xb0){fail("limit_interlock");return false;}
        if(!update(4+i,desired[i]))return false;
        changed=true;
    }
    for(unsigned i=0;i<3;++i){
        std::uint8_t actual=0;
        if(!read(4+i,actual))return false;
        if(actual!=desired[i]){fail("limit_verify");return false;}
        raw_.values[4+i]=actual;
    }
    return true;
}
bool PowerControl::hold() {
    std::uint8_t identity=0,config=0,timer=0;
    if(!read(0x14,identity)) return false;
    if((identity&0x38)!=0x08) {fail("chip_identity");return false;}
    if(!read(0x03,config)) return false;
    bool changed=false;
    if(config&0x10) {
        // Never echo the self-clearing WD_RST bit as a new command.
        config=static_cast<std::uint8_t>(config&~0x50);
        if(!update(0x03,config)) return false;
        changed=true;
    }
    // Inhibit a known active charger before the independent timer read.
    // Timer failure still prevents any claim of a verified hold.
    if(!read(0x07,timer)) return false;
    if(timer&0x30) {
        timer=static_cast<std::uint8_t>(timer&~0x30);
        if(!update(0x07,timer)) {
            // If the watchdog could not be disabled, keep CHG=0 and kick it
            // while the caller reports a hold failure and requests physical
            // disconnection. This fallback never counts as a verified hold.
            std::uint8_t current=0;
            if(bus_.read(0x03,current) && !(current&0x10))
                (void)bus_.write(0x03,static_cast<std::uint8_t>((current&~0x10)|0x40));
            return false;
        }
        changed=true;
    }
    // Recheck together: no ADC or voltage indication until both parts of the
    // hold are confirmed. EN_TIMER and the charge safety timer remain intact.
    if(!read(0x03,config)||!read(0x07,timer)) return false;
    if((config&0x10)||(timer&0x30)) {fail("hold_verify");return false;}
    if(mode_==Mode::InhibitedDiagnostic){
        if((config&0xa0)!=0){fail("limit_interlock");return false;}
        if(!inhibited_limits(changed))return false;
        std::uint8_t c=0,t=0,id=0;
        if(!read(3,c)||!read(7,t)||!read(0x14,id))return false;
        if(c!=config||t!=timer||id!=identity){fail("limit_hold_verify");return false;}
    }
    if(changed) {sampled_=false;pending_=false;attempted_=false;}
    raw_.values[0x14]=identity;raw_.values[0x03]=config;raw_.values[0x07]=timer;
    hold_verified_=true;return true;
}
void PowerControl::begin(std::uint32_t now) {
    end_current_=false;adc_generation_=0;
    trial_end_={};usb_session_=false;session_duration_ms_=charge_test_duration_ms;
    trial_active_=trial_verified_=false;trial_result_=ChargeTestResult::None;
    raw_={};hold_verified_=pending_=sampled_=attempted_=false;
    last_poll_=now-250;error_="not_started";tick(now);
}
void PowerControl::tick(std::uint32_t now) {
    if(trial_active_&&std::uint32_t(now-trial_started_)>=session_duration_ms_) {finish_trial(ChargeTestResult::Expired,now);return;}
    if(trial_active_&&((!sampled_&&std::uint32_t(now-trial_started_)>5000)||(sampled_&&std::uint32_t(now-last_sample_)>5000))) {finish_trial(ChargeTestResult::Stale,now);return;}
    if(std::uint32_t(now-last_poll_)<250) return;
    last_poll_=now;
    if(trial_active_) {
        const auto verified=verify_trial();
        if(verified!=ChargeTestResult::Running) {finish_trial(verified,now);return;}
    }
    poll(now);
    if(trial_active_) {
        if(!raw_.valid) {finish_trial(ChargeTestResult::IoError,now);return;}
        if(!(raw_.values[0x11]&0x80)||!(raw_.values[0x0b]&4)||(raw_.values[0x0b]>>5)==0||(raw_.values[0x0b]>>5)==7) {finish_trial(ChargeTestResult::UsbLost,now);return;}
        if(raw_.fault_current) {finish_trial(ChargeTestResult::Fault,now,ChargeEndCause::ControllerFault);return;}
        if(raw_.values[0x0e]&0x80) {finish_trial(ChargeTestResult::Fault,now,ChargeEndCause::ThermalRegulation);return;}
        // A diagnostic early-stop margin above the4096mV trial target,
        // not a calibrated or independent hardware overvoltage protection.
        if(sampled_&&(raw_.values[0x0e]&0x7f)>=92) {finish_trial(ChargeTestResult::Fault,now,ChargeEndCause::VoltageCeiling);return;}
        const bool startup_wait=!sampled_&&std::uint32_t(now-trial_started_)<=5000&&
            (std::strcmp(error_,"adc_busy")==0||std::strcmp(error_,"input_detection")==0);
        if(std::strcmp(error_,"none")!=0&&!startup_wait) {finish_trial(ChargeTestResult::AdcTimeout,now);return;}
        if((!sampled_&&std::uint32_t(now-trial_started_)>5000)||(sampled_&&std::uint32_t(now-last_sample_)>5000)) {finish_trial(ChargeTestResult::Stale,now);return;}
        if(sampled_) {
            const auto sample=decode_power(registers(now));
            if(!sample.adc_valid||!sample.battery_voltage_valid||!sample.usb_voltage_valid||sample.source!=PowerSource::Usb) {
                finish_trial(ChargeTestResult::Stale,now);return;
            }
        }
        if(((raw_.values[0x0b]>>3)&3)==3) {finish_trial(ChargeTestResult::Completed,now);return;}
    }
}
void PowerControl::poll(std::uint32_t now) {
    if(!trial_active_&&!hold()) return;
    constexpr std::uint8_t config_regs[]{0x00,0x04,0x05,0x06,0x08,0x0b,0x13};
    for(const auto reg:config_regs) if(!read(reg,raw_.values[reg])) return;
    if(mode_==Mode::InhibitedDiagnostic &&
       (raw_.values[4]!=2||raw_.values[5]!=0||(raw_.values[6]&0xfc)!=0x40)){
        fail("limit_drift");return;
    }
    std::uint8_t bus=0;
    if(!read(0x11,bus)) return;
    const bool external_before=(raw_.values[0x11]&0x80)!=0;
    const bool external_now=(bus&0x80)!=0;
    if(external_before!=external_now) {sampled_=false;pending_=false;attempted_=false;}
    // Keep the previous completed voltage until a fresh conversion is ready;
    // BUS_GD itself is asynchronous and must track USB removal immediately.
    raw_.values[0x11]=static_cast<std::uint8_t>((raw_.values[0x11]&0x7f)|(bus&0x80));
    std::uint8_t history=0,current=0;
    raw_.faults_valid=false;
    if(!read(0x0c,history)) return;
    // The first read consumes the latched history; keep it even on NACK.
    raw_.fault_history=static_cast<std::uint8_t>(raw_.fault_history|history);
    if(!read(0x0c,current)) return;
    raw_.fault_current=current;raw_.faults_valid=true;raw_.valid=true;
    // A fresh latched fault during USB charge wins over simultaneous DONE.
    // Keep the second read as current. Never act on accumulated boot history.
    if(trial_active_ && usb_session_ && (history || current)) {
        finish_trial(ChargeTestResult::Fault,now,ChargeEndCause::ControllerFault);
        return;
    }
    error_="none";
    std::uint8_t adc=0;
    if(!read(0x02,adc)) return;
    if(adc&0x40) {
        sampled_=false;pending_=false;error_="adc_continuous_unsupported";return;
    }
    if(pending_) {
        if((adc&0xc0)==0) {
            constexpr std::uint8_t adc_regs[]{0x0e,0x0f,0x11,0x12};
            for(const auto reg:adc_regs) if(!read(reg,raw_.values[reg])) return;
            // BUS_GD is asynchronous even inside one register sweep.
            // Never publish the old conversion under a newly observed source.
            if(((raw_.values[0x11]^bus)&0x80)!=0) {
                sampled_=pending_=attempted_=false;
                error_="source_changed";return;
            }
            raw_.values[0x02]=adc;sampled_=true;last_sample_=now;pending_=false;
            ++adc_generation_;
        } else if(std::uint32_t(now-started_)>2500) {
            sampled_=false;pending_=false;error_="adc_timeout";
        }
    }
    if(!pending_ && (!attempted_||std::uint32_t(now-last_attempt_)>=3000)) {
        // A source transition may abandon a conversion started before it.
        // Writing START while busy is not documented to restart that sample.
        // Wait for it to finish, then request our own post-transition sample.
        if(adc&0x80) {error_="adc_busy";return;}
        // FORCE_DPDM is self-clearing. Wait rather than echoing a detection
        // command while requesting an ADC conversion.
        if(adc&0x02) {error_="input_detection";return;}
        const auto request=static_cast<std::uint8_t>((adc&0x3f)|0x80);
        if(!update(0x02,request)) return;
        pending_=attempted_=true;started_=last_attempt_=now;
    }
}
PowerRegisters PowerControl::registers(std::uint32_t now) const {
    auto result=raw_;
    if(std::uint32_t(now-last_poll_)>3000) result.valid=false;
    result.adc_fresh=result.valid&&sampled_&&std::uint32_t(now-last_sample_)<=5000;
    return result;
}
PowerStatus PowerControl::status(std::uint32_t now) const {
    auto result=decode_power(registers(now));
    result.control_error=!verified_control();
    result.charging_active=trial_active_;
    result.charge_test_active=trial_active_&&!usb_session_;
    result.charge_test_result=trial_result_;
    if(trial_active_) {
        const auto elapsed=std::uint32_t(now-trial_started_);
        result.charge_test_remaining_ms=elapsed>=session_duration_ms_?0:session_duration_ms_-elapsed;
    }
    return result;
}
ChargeTestResult PowerControl::verify_trial() {
    constexpr std::uint8_t registers[]{0x00,0x03,0x04,0x05,0x06,0x07,0x08,0x14};
    for(const auto reg:registers) {
        std::uint8_t value=0;if(!read(reg,value)) return ChargeTestResult::IoError;
        raw_.values[reg]=value;
        if(reg==0x14) {if((value&0x38)!=0x08)return ChargeTestResult::ConfigChanged;}
        else if(reg==0x03) {if((value&0xbf)!=(trial_profile_[reg]&0xbf))return ChargeTestResult::ConfigChanged;}
        else if(value!=trial_profile_[reg])return ChargeTestResult::ConfigChanged;
    }
    trial_verified_=true;return ChargeTestResult::Running;
}
bool PowerControl::finish_trial(ChargeTestResult reason,std::uint32_t now,ChargeEndCause cause) {
    // Capture the reason and live register generation before inhibition.
    // Later held-state polling must not erase evidence of CHRG_STAT=11.
    end_current_=trial_active_;
    if(trial_active_) {
        trial_end_={true,reason,std::uint32_t(now-trial_started_),registers(now),++trial_end_sequence_};
        trial_end_.ended_ms=now;trial_end_.usb=usb_session_;
        trial_end_.cause=cause==ChargeEndCause::Unspecified?default_cause(reason):cause;
        trial_end_.adc_sampled=sampled_;
        if(sampled_) {
            trial_end_.adc_generation=adc_generation_;
            trial_end_.adc_age_ms=now-last_sample_;
        }
    }
    const bool keep_sample=reason==ChargeTestResult::UserStopped&&raw_.valid&&sampled_;
    trial_active_=trial_verified_=false;trial_result_=reason;hold_verified_=false;
    // Attempt CHG=0 even after a read NACK, using the last known configuration.
    // A failed write/readback is never reported as a verified stop.
    std::uint8_t config=raw_.values[3],timer=raw_.values[7];
    (void)bus_.read(3,config);config=static_cast<std::uint8_t>(config&~0x50);
    bool ok=bus_.write(3,config);std::uint8_t actual=0;
    ok=bus_.read(3,actual)&&!(actual&0x10)&&ok;
    (void)bus_.read(7,timer);
    if(timer&0x30) ok=bus_.write(7,static_cast<std::uint8_t>(timer&~0x30))&&ok;
    std::uint8_t verified_timer=0;
    ok=bus_.read(7,verified_timer)&&!(verified_timer&0x30)&&ok;
    // Check CHG once more after watchdog changes, and retain the chip check.
    ok=bus_.read(3,actual)&&!(actual&0x10)&&ok;
    std::uint8_t identity=0;
    ok=bus_.read(0x14,identity)&&(identity&0x38)==0x08&&ok;
    sampled_=keep_sample;pending_=attempted_=false;raw_.adc_fresh=false;
    if(end_current_)trial_end_.verified_hold=ok;
    if(!ok) {fail("test_stop_unverified");return false;}
    raw_.values[3]=actual;raw_.values[7]=verified_timer;
    hold_verified_=true;error_="none";return true;
}
bool PowerControl::stop_charge_test(std::uint32_t now) {
    (void)now;
    if(!trial_active_) return hold();
    return finish_trial(ChargeTestResult::UserStopped,now);
}
bool PowerControl::prepare_work_hold(std::uint32_t now) {
    if(!stop_charge_test(now))return false;
    sampled_=pending_=attempted_=false;raw_.adc_fresh=false;
    return true;
}
bool PowerControl::start_charge_test(std::uint32_t now) {return start_session(now,false,charge_test_duration_ms);}
bool PowerControl::start_usb_charge(std::uint32_t now) {return start_usb_charge(now,usb_charge_duration_ms);}
bool PowerControl::start_usb_charge(std::uint32_t now,std::uint32_t remaining_ms,const EnableCheck* check) {
    end_current_=false;
    if(!remaining_ms||remaining_ms>usb_charge_duration_ms)return false;
    return start_session(now,true,remaining_ms,check);
}
bool PowerControl::start_session(std::uint32_t now,bool usb,std::uint32_t duration,const EnableCheck* check) {
    end_current_=false;
    if(mode_==Mode::InhibitedDiagnostic||trial_active_)return false;
    const auto s=status(now);
    if(!hold_verified_||!s.available||!s.adc_valid||s.control_error||s.source!=PowerSource::Usb||
       !s.usb_voltage_valid||s.usb_mv<4500||s.usb_mv>5500||!s.battery_voltage_valid||s.bat_mv<3200||s.bat_mv>4104||
       !s.faults_valid||s.fault_current||s.thermal_regulation||!(raw_.values[0x0b]&4)||
       (raw_.values[3]&0xa0)||(raw_.values[0]&0xbf)!=8) {
        trial_result_=ChargeTestResult::Prerequisite;return false;
    }
    if(!hold()) {finish_trial(ChargeTestResult::IoError,now);return false;}
    std::uint8_t timer=0,voltage=0;
    if(!read(7,timer)||!read(6,voltage)) {finish_trial(ChargeTestResult::IoError,now);return false;}
    const std::uint8_t profile_regs[]{4,5,6,7,8};
    const std::uint8_t values[]{2,0,static_cast<std::uint8_t>((voltage&3)|0x40),static_cast<std::uint8_t>((timer&~0x36)|0x8c),0};
    trial_profile_=raw_.values;
    for(unsigned i=0;i<5;++i) {
        if(!update(profile_regs[i],values[i])) {finish_trial(ChargeTestResult::IoError,now);return false;}
        trial_profile_[profile_regs[i]]=values[i];
    }
    trial_profile_[3]=static_cast<std::uint8_t>((raw_.values[3]&~0x40)|0x10);
    // Validate the entire profile together while charge is still inhibited.
    for(const auto reg:{0,3,4,5,6,7,8,0x14}) {
        std::uint8_t value=0;if(!read(static_cast<std::uint8_t>(reg),value)) {finish_trial(ChargeTestResult::IoError,now);return false;}
        const bool matches=reg==0x14?(value&0x38)==0x08:reg==3?(value&0xbf)==(trial_profile_[3]&0xaf):value==trial_profile_[reg];
        if(!matches) {finish_trial(ChargeTestResult::ConfigChanged,now);return false;}
    }
    std::uint8_t source=0,status=0,history=0,fault=0;
    if(!read(0x11,source)||!read(0x0b,status)) {finish_trial(ChargeTestResult::IoError,now);return false;}
    raw_.faults_valid=false;
    if(!read(0x0c,history)) {finish_trial(ChargeTestResult::IoError,now);return false;}
    raw_.fault_history=static_cast<std::uint8_t>(raw_.fault_history|history);
    if(!read(0x0c,fault)) {finish_trial(ChargeTestResult::IoError,now);return false;}
    if(!(source&0x80)||!(status&4)||(status>>5)==0||(status>>5)==7) {finish_trial(ChargeTestResult::UsbLost,now);return false;}
    raw_.fault_current=fault;raw_.faults_valid=true;
    if(fault) {finish_trial(ChargeTestResult::Fault,now);return false;}
    if(check){
        std::uint8_t dpm=0;
        if(!read(0x13,dpm)){finish_trial(ChargeTestResult::IoError,now);return false;}
        const auto at=bus_.clock_ms(now);
        if(history||(dpm&0xc0)||std::uint32_t(at-now)>=duration||!check->permit_enable(at)){
            finish_trial(ChargeTestResult::Prerequisite,at);return false;
        }
    }
    trial_profile_[0x0b]=status;
    if(!update(3,trial_profile_[3])) {finish_trial(ChargeTestResult::IoError,now);return false;}
    trial_end_={};
    raw_.values=trial_profile_;hold_verified_=false;
    sampled_=pending_=attempted_=false;
    usb_session_=usb;session_duration_ms_=duration;
    trial_active_=trial_verified_=true;trial_result_=ChargeTestResult::Running;trial_started_=now;
    error_="none";return true;
}
}
