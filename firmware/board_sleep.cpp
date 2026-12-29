#include "board_sleep.h"
#include "board_pins.h"
#include "board_diagnostics.h"
#include "mylo/sleep_diagnostics.hpp"
#include <Arduino.h>
#include <Wire.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include <esp_system.h>

namespace mylo::board {
namespace {
constexpr std::uint32_t magic=0x4d594c53,version=1;
struct Retained {std::uint32_t tag,revision,flags,sequence,ir_level,check;};
RTC_DATA_ATTR Retained retained{};
RTC_DATA_ATTR mylo::sleepdiag::Record diagnostic_record{};
using mylo::sleepdiag::Counters;
using mylo::sleepdiag::Exit;
void note_probe(Exit e) { Counters c(diagnostic_record); c.probe(e); diagnostic_record=c.record(); }
void note_sleep_returned() { Counters c(diagnostic_record); c.sleep_returned(); diagnostic_record=c.record(); }
// Ordinary software restart initializes .rtc.data, so abort evidence needs
// no-init storage and is accepted only for SW reset with matching checksum.
struct AbortRecord {std::uint32_t tag,reason,check;};
RTC_NOINIT_ATTR AbortRecord abort_record;
std::uint32_t sequence=0;
bool holds_enabled=false;
bool timer_usb_confirmed=false,timer_button_pending=false;
constexpr std::uint64_t usb_probe_interval_us=10ULL*1000ULL*1000ULL;
constexpr gpio_num_t pins[]{GPIO_NUM_4,GPIO_NUM_18,GPIO_NUM_46,GPIO_NUM_16,GPIO_NUM_21,GPIO_NUM_36};
std::uint32_t checksum(const Retained& r) {
    return r.tag^r.revision^r.flags^r.sequence^r.ir_level^0xa57cf019;
}
bool valid_retained() {
    return retained.tag==magic&&retained.revision==version&&retained.ir_level<=1&&
        retained.flags<=3&&retained.check==checksum(retained);
}
bool arm_wake_sources() {
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    const auto init=rtc_gpio_init(GPIO_NUM_0);
    const auto dir=rtc_gpio_set_direction(GPIO_NUM_0,RTC_GPIO_MODE_INPUT_ONLY);
    const auto up=rtc_gpio_pullup_en(GPIO_NUM_0);
    const auto down=rtc_gpio_pulldown_dis(GPIO_NUM_0);
    const bool ok=init==ESP_OK&&dir==ESP_OK&&up==ESP_OK&&down==ESP_OK&&
        esp_sleep_enable_ext0_wakeup(GPIO_NUM_0,0)==ESP_OK&&
        esp_sleep_enable_timer_wakeup(usb_probe_interval_us)==ESP_OK&&
        rtc_gpio_get_level(GPIO_NUM_0)!=0;
    if(!ok)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    return ok;
}
bool probe_read(std::uint8_t reg,std::uint8_t& value) {
    Wire.beginTransmission(SY6970_ADDRESS);Wire.write(reg);
    if(Wire.endTransmission(false)!=0||Wire.requestFrom(static_cast<std::uint8_t>(SY6970_ADDRESS),static_cast<std::uint8_t>(1))!=1)return false;
    value=static_cast<std::uint8_t>(Wire.read());return true;
}
void output(gpio_num_t pin,int level) {
    gpio_set_level(pin,level);
    gpio_config_t config{};config.pin_bit_mask=1ULL<<pin;config.mode=GPIO_MODE_OUTPUT;
    config.pull_up_en=GPIO_PULLUP_DISABLE;config.pull_down_en=GPIO_PULLDOWN_DISABLE;
    config.intr_type=GPIO_INTR_DISABLE;gpio_config(&config);
}
void safe_outputs(unsigned ir_level) {
    output(GPIO_NUM_4,1);output(GPIO_NUM_18,1);output(GPIO_NUM_46,0);
    output(GPIO_NUM_16,ir_level);output(GPIO_NUM_21,1);output(GPIO_NUM_36,1);
}
void release_holds(unsigned ir_level) {
    safe_outputs(ir_level);
    for(auto pin:pins) {
        gpio_hold_dis(pin);
        if(rtc_gpio_is_valid_gpio(pin))rtc_gpio_hold_dis(pin);
    }
    gpio_deep_sleep_hold_dis();
}
}
bool sleep_probe_usb() {
    timer_usb_confirmed=timer_button_pending=false;
    if(esp_reset_reason()!=ESP_RST_DEEPSLEEP||esp_sleep_get_wakeup_cause()!=ESP_SLEEP_WAKEUP_TIMER||!valid_retained())return false;
    if(!mylo::sleepdiag::valid(diagnostic_record)){ Counters recovered(diagnostic_record); diagnostic_record=recovered.record(); note_probe(Exit::InvalidRecord); }
    // Keep all peripheral output holds intact until normal setup is chosen.
    if(rtc_gpio_get_level(GPIO_NUM_0)==0){timer_button_pending=true;note_probe(Exit::Button);return false;}
    if(!Wire.begin(IIC_SDA,IIC_SCL,100000)){note_probe(Exit::PmuReadFailed);return false;}
    Wire.setTimeOut(50);
    std::uint8_t identity=0,bus=0,status=0,config=0,timer=0;
    const bool read_ok=probe_read(0x14,identity)&&probe_read(0x11,bus)&&
        probe_read(0x0b,status)&&probe_read(0x03,config)&&probe_read(0x07,timer);
    Wire.end();
    if(rtc_gpio_get_level(GPIO_NUM_0)==0){timer_button_pending=true;note_probe(Exit::Button);return false;}
    if(!read_ok){note_probe(Exit::PmuReadFailed);return false;}
    if((identity&0x38)!=0x08){note_probe(Exit::PmuUnexpected);return false;}
    const unsigned source=status>>5;
    if((bus&0x80)&&(status&4)&&source>=1&&source<=6&&!(config&0x20)) {
        note_probe(Exit::UsbConfirmed);timer_usb_confirmed=true;return true;
    }
    // Unknown source, PMU reset or an unverified hold must be handled awake.
    // Nothing here starts an ADC, changes a profile or enables charging.
    const bool absent=!(bus&0x80)&&!(status&4)&&source==0&&!(config&0x30)&&!(timer&0x30);
    if(!absent){note_probe(Exit::PmuUnexpected);return false;}
    if(!arm_wake_sources()) {
        note_probe(Exit::WakeArmFailed);
        if(rtc_gpio_get_level(GPIO_NUM_0)==0)timer_button_pending=true;
        return false;
    }
    // No hold release, sequence increment, retained flag consumption or app
    // peripheral initialization on the periodic absence path.
    note_probe(Exit::NoUsbSleep);
    esp_deep_sleep_start();
    note_sleep_returned();
    return false;
}
SleepDiagnostics sleep_diagnostics() {
    SleepDiagnostics r; r.valid=mylo::sleepdiag::valid(diagnostic_record);
    if(r.valid){r.probes=diagnostic_record.probes;r.no_usb_sleep=diagnostic_record.no_usb_sleep;r.usb=diagnostic_record.usb;r.errors=diagnostic_record.errors;r.last_exit=diagnostic_record.last_exit;}
    return r;
}
SleepWake sleep_restore() {
    SleepWake result;
    result.reset_reason=esp_reset_reason();result.wakeup_cause=esp_sleep_get_wakeup_cause();
    if(result.reset_reason==ESP_RST_SW && abort_record.tag==0x41424f52 &&
       abort_record.reason>0 && abort_record.reason<=2 &&
       abort_record.check==(abort_record.tag^abort_record.reason^0x956a017e))
        result.abort_reason=static_cast<SleepAbort>(abort_record.reason);
    abort_record.tag=0;
    const bool valid=result.reset_reason==ESP_RST_DEEPSLEEP &&
        (result.wakeup_cause==ESP_SLEEP_WAKEUP_EXT0||result.wakeup_cause==ESP_SLEEP_WAKEUP_TIMER)&&valid_retained();
    if(valid) {
        result.boot_wakeup=result.wakeup_cause==ESP_SLEEP_WAKEUP_EXT0||timer_button_pending;
        result.timer_wakeup=result.wakeup_cause==ESP_SLEEP_WAKEUP_TIMER&&timer_usb_confirmed&&!timer_button_pending;
        result.clock_valid=retained.flags&1;
        result.date_needs_setting=retained.flags&2;result.sequence=retained.sequence;
    }
    release_holds(valid?retained.ir_level:0);
    // EXT0 leaves the wake pin in RTC mode. Never hold or drive this pin.
    rtc_gpio_deinit(GPIO_NUM_0);pinMode(0,INPUT_PULLUP);
    sequence=result.sequence;retained.tag=0; // consumed; cold/reset never trusts flags
    return result;
}
bool sleep_arm_boot() {
    if(digitalRead(0)==LOW)return false;
    if(!arm_wake_sources()){sleep_cancel_boot();return false;}
    return true;
}
void sleep_cancel_boot() {
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    rtc_gpio_deinit(GPIO_NUM_0);pinMode(0,INPUT_PULLUP);
    if(holds_enabled)release_holds(digitalRead(AP1511B_FBC)==HIGH?1:0);
    holds_enabled=false;retained.tag=0;
}
bool sleep_enter(bool clock_valid,bool date_needs_setting) {
    const unsigned ir_level=digitalRead(AP1511B_FBC)==HIGH?1:0;
    safe_outputs(ir_level);
    for(auto pin:pins) {
        if(gpio_hold_en(pin)!=ESP_OK) {sleep_cancel_boot();return false;}
        holds_enabled=true;
    }
    gpio_deep_sleep_hold_en();
    retained={magic,version,std::uint32_t((clock_valid?1:0)|(date_needs_setting?2:0)),++sequence,ir_level,0};
    retained.check=checksum(retained);
    esp_deep_sleep_start();
    return false;
}
void sleep_note_abort(SleepAbort reason) {
    abort_record={0x41424f52,static_cast<std::uint32_t>(reason),0};
    abort_record.check=abort_record.tag^abort_record.reason^0x956a017e;
}
}
