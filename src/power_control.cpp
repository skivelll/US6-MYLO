#include "mylo/power_control.hpp"

namespace mylo {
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
bool PowerControl::hold() {
    std::uint8_t identity=0,config=0,timer=0;
    if(!read(0x14,identity)) return false;
    if((identity&0x38)!=0x08) {fail("chip_identity");return false;}
    if(!read(0x03,config)||!read(0x07,timer)) return false;
    bool changed=false;
    if(config&0x10) {
        // Never echo the self-clearing WD_RST bit as a new command.
        config=static_cast<std::uint8_t>(config&~0x50);
        if(!update(0x03,config)) return false;
        changed=true;
    }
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
    if(changed) {sampled_=false;pending_=false;attempted_=false;}
    raw_.values[0x14]=identity;raw_.values[0x03]=config;raw_.values[0x07]=timer;
    hold_verified_=true;return true;
}
void PowerControl::begin(std::uint32_t now) {
    raw_={};hold_verified_=pending_=sampled_=attempted_=false;
    last_poll_=now-250;error_="not_started";tick(now);
}
void PowerControl::tick(std::uint32_t now) {
    if(std::uint32_t(now-last_poll_)<250) return;
    last_poll_=now;
    if(!hold()) return;
    constexpr std::uint8_t config_regs[]{0x00,0x04,0x06,0x0b,0x13};
    for(const auto reg:config_regs) if(!read(reg,raw_.values[reg])) return;
    std::uint8_t bus=0;
    if(!read(0x11,bus)) return;
    const bool external_before=(raw_.values[0x11]&0x80)!=0;
    const bool external_now=(bus&0x80)!=0;
    if(external_before!=external_now) {sampled_=false;pending_=false;attempted_=false;}
    // Keep the previous completed voltage until a fresh conversion is ready;
    // BUS_GD itself is asynchronous and must track USB removal immediately.
    raw_.values[0x11]=static_cast<std::uint8_t>((raw_.values[0x11]&0x7f)|(bus&0x80));
    std::uint8_t history=0,current=0;
    if(!read(0x0c,history)||!read(0x0c,current)) return;
    raw_.fault_history=static_cast<std::uint8_t>(raw_.fault_history|history);
    raw_.fault_current=current;raw_.faults_valid=true;raw_.valid=true;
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
            raw_.values[0x02]=adc;sampled_=true;last_sample_=now;pending_=false;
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
    result.control_error=!hold_verified_;
    return result;
}
}
