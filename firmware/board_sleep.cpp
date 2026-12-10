#include "board_sleep.h"
#include "board_pins.h"
#include "board_diagnostics.h"
#include <Arduino.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include <esp_system.h>

namespace mylo::board {
namespace {
constexpr std::uint32_t magic=0x4d594c53,version=1;
struct Retained {std::uint32_t tag,revision,flags,sequence,ir_level,check;};
RTC_DATA_ATTR Retained retained{};
// Ordinary software restart initializes .rtc.data, so abort evidence needs
// no-init storage and is accepted only for SW reset with matching checksum.
struct AbortRecord {std::uint32_t tag,reason,check;};
RTC_NOINIT_ATTR AbortRecord abort_record;
std::uint32_t sequence=0;
bool holds_enabled=false;
constexpr gpio_num_t pins[]{GPIO_NUM_4,GPIO_NUM_18,GPIO_NUM_46,GPIO_NUM_16,GPIO_NUM_21,GPIO_NUM_36};
std::uint32_t checksum(const Retained& r) {
    return r.tag^r.revision^r.flags^r.sequence^r.ir_level^0xa57cf019;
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
SleepWake sleep_restore() {
    SleepWake result;
    result.reset_reason=esp_reset_reason();result.wakeup_cause=esp_sleep_get_wakeup_cause();
    if(result.reset_reason==ESP_RST_SW && abort_record.tag==0x41424f52 &&
       abort_record.reason>0 && abort_record.reason<=2 &&
       abort_record.check==(abort_record.tag^abort_record.reason^0x956a017e))
        result.abort_reason=static_cast<SleepAbort>(abort_record.reason);
    abort_record.tag=0;
    const bool valid=result.reset_reason==ESP_RST_DEEPSLEEP &&
        result.wakeup_cause==ESP_SLEEP_WAKEUP_EXT0 && retained.tag==magic &&
        retained.revision==version && retained.ir_level<=1 &&
        retained.flags<=3 && retained.check==checksum(retained);
    if(valid) {
        result.boot_wakeup=true;result.clock_valid=retained.flags&1;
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
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    const auto init=rtc_gpio_init(GPIO_NUM_0);
    const auto dir=rtc_gpio_set_direction(GPIO_NUM_0,RTC_GPIO_MODE_INPUT_ONLY);
    const auto up=rtc_gpio_pullup_en(GPIO_NUM_0);
    const auto down=rtc_gpio_pulldown_dis(GPIO_NUM_0);
    if(init!=ESP_OK||dir!=ESP_OK||up!=ESP_OK||down!=ESP_OK||
       esp_sleep_enable_ext0_wakeup(GPIO_NUM_0,0)!=ESP_OK || rtc_gpio_get_level(GPIO_NUM_0)==0) {
        sleep_cancel_boot();return false;
    }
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
