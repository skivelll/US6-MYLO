#include "board_sleep.h"
#include "board_power.h"
#include "sleep_power.hpp"
#include "board_pins.h"
#include "board_diagnostics.h"
#include "mylo/sleep_diagnostics.hpp"
#include <Arduino.h>
#include <Wire.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <soc/rtc_cntl_reg.h>
#include <soc/rtc_io_reg.h>
#include <soc/rtc_io_channel.h>
#include <soc/rtc.h>
#include <cstdio>
#if MYLO_SLEEP_R9_TRACE
#include "mylo/sleep_wake_trace.hpp"
#include "mylo/sleep_wake_export.hpp"
#include <cstring>
#endif

namespace mylo::board {
namespace {
constexpr std::uint32_t magic=0x4d594c53,version=1;
struct Retained {std::uint32_t tag,revision,flags,sequence,ir_level,check;};
RTC_DATA_ATTR Retained retained{};
RTC_DATA_ATTR mylo::sleepdiag::Record diagnostic_record{};
RTC_DATA_ATTR powertrace::Record power_trace{};
bool trace_cycle_valid=false;
using mylo::sleepdiag::Counters;
using mylo::sleepdiag::Exit;
void note_probe(Exit e) { Counters c(diagnostic_record); c.probe(e); diagnostic_record=c.record(); }
void note_sleep_returned() { Counters c(diagnostic_record); c.sleep_returned(); diagnostic_record=c.record(); }
void note_probe_snapshot(const powertrace::Snapshot& probe) {
    if(powertrace::valid(power_trace)&&power_trace.cycle==retained.sequence) {
        power_trace.b=probe;
        powertrace::seal(power_trace);
    }
}
// Ordinary software restart initializes .rtc.data, so abort evidence needs
// no-init storage and is accepted only for SW reset with matching checksum.
struct AbortRecord {std::uint32_t tag,reason,check;};
RTC_NOINIT_ATTR AbortRecord abort_record;
std::uint32_t sequence=0;
bool holds_enabled=false;
bool timer_usb_confirmed=false;
std::uint64_t timer_buttons_pending=0;
bool timer_ext1_latched=false;
constexpr gpio_num_t boot_pin=GPIO_NUM_0,foto_pin=static_cast<gpio_num_t>(KEY1);
constexpr std::uint64_t boot_mask=1ULL<<boot_pin,foto_mask=1ULL<<foto_pin;
#if MYLO_SLEEP_R9_TRACE
namespace trace=mylo::wake_trace;
static_assert(boot_pin==0&&foto_pin==17 && sizeof(trace::Ring)<=2048);
RTC_NOINIT_ATTR trace::Ring wake_archive;
trace::Event observation{};
std::size_t wake_slot=wake_archive.size();
bool tracing_probe=false;
unsigned sample_stage=0;
std::uint32_t trace_stamp() { return static_cast<std::uint32_t>(esp_timer_get_time()); }
void trace_save() {
    if(wake_slot==wake_archive.size()) {
        if(observation[trace::Reset]==ESP_RST_POWERON||observation[trace::Reset]==ESP_RST_UNKNOWN)
            wake_archive={};
        wake_slot=trace::append_slot(wake_archive,observation);
    }
    trace::store(wake_archive,wake_slot,observation);
}
void trace_end(trace::Path exit) {
    observation[trace::Exit]=static_cast<unsigned>(exit);
    observation[trace::ProbeUs]=trace_stamp();
    tracing_probe=false;
}
#endif
constexpr std::uint64_t wake_mask=boot_mask|foto_mask;
constexpr std::uint64_t usb_probe_interval_us=10ULL*1000ULL*1000ULL;
constexpr gpio_num_t pins[]{GPIO_NUM_4,GPIO_NUM_18,GPIO_NUM_46,GPIO_NUM_16,GPIO_NUM_21,GPIO_NUM_36};
std::uint32_t checksum(const Retained& r) {
    return r.tag^r.revision^r.flags^r.sequence^r.ir_level^0xa57cf019;
}
bool valid_retained() {
    return retained.tag==magic&&retained.revision==version&&retained.ir_level<=1&&
        retained.flags<=3&&retained.check==checksum(retained);
}
std::uint64_t wake_buttons_down() {
    const auto mask=(rtc_gpio_get_level(boot_pin)==0?boot_mask:0)|
        (rtc_gpio_get_level(foto_pin)==0?foto_mask:0);
#if MYLO_SLEEP_R9_TRACE
    if(tracing_probe&&sample_stage<4) {
        observation[trace::Samples]|=(8u|((mask&boot_mask)?1u:0u)|((mask&foto_mask)?2u:0u))<<(4*sample_stage);
        ++sample_stage;
    }
#endif
    return mask;
}
bool ready_wake_pin(gpio_num_t pin) {
    return rtc_gpio_init(pin)==ESP_OK&&rtc_gpio_set_direction(pin,RTC_GPIO_MODE_INPUT_ONLY)==ESP_OK&&
        rtc_gpio_pullup_en(pin)==ESP_OK&&rtc_gpio_pulldown_dis(pin)==ESP_OK;
}
// RTC_IO register state may reset on deep wake. The input latch is not a
// digital GPIO reading until MUX_SEL/FUN_IE are restored. Check the two
// dedicated wake pads only; never release any peripheral-output holds.
bool rtc_wake_inputs_valid() {
    constexpr auto boot_required=RTC_IO_TOUCH_PAD0_MUX_SEL|RTC_IO_TOUCH_PAD0_FUN_IE|RTC_IO_TOUCH_PAD0_RUE;
    constexpr auto photo_required=RTC_IO_PDAC1_MUX_SEL|RTC_IO_PDAC1_FUN_IE|RTC_IO_PDAC1_RUE;
    const auto boot=REG_READ(RTC_IO_TOUCH_PAD0_REG),photo=REG_READ(RTC_IO_PAD_DAC1_REG);
    return (boot&(boot_required|RTC_IO_TOUCH_PAD0_FUN_SEL_M|RTC_IO_TOUCH_PAD0_RDE))==boot_required &&
        (photo&(photo_required|RTC_IO_PDAC1_FUN_SEL_M|RTC_IO_PDAC1_RDE))==photo_required &&
        !(REG_READ(RTC_CNTL_PAD_HOLD_REG)&(RTC_CNTL_TOUCH_PAD0_HOLD|RTC_CNTL_PDAC1_HOLD));
}
void release_wake_pins() {
    // EXT1 leaves the pins in RTC mode. Neither is driven or held by the app.
    rtc_gpio_deinit(boot_pin);pinMode(boot_pin,INPUT_PULLUP);
    rtc_gpio_deinit(foto_pin);pinMode(foto_pin,INPUT_PULLUP);
}
bool arm_wake_sources(std::uint64_t* detected_buttons=nullptr) {
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    // V1.2 R10/R14 pull BOOT/FOTO to 3.3 V even if RTC_PERIPH powers off.
    const bool configured=ready_wake_pin(boot_pin)&&ready_wake_pin(foto_pin)&&
        (!detected_buttons||rtc_wake_inputs_valid())&&
        esp_sleep_enable_ext1_wakeup(wake_mask,ESP_EXT1_WAKEUP_ANY_LOW)==ESP_OK&&
        esp_sleep_enable_timer_wakeup(usb_probe_interval_us)==ESP_OK;
    bool ok=false;
    if(configured) {
        const auto pressed=wake_buttons_down();
        // Preserve a real press seen at the re-arm checkpoint even if it is
        // released again before the final test.
        if(detected_buttons)*detected_buttons|=pressed;
        ok=!pressed;
    }
    if(!ok)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    return ok;
}
bool probe_read(std::uint8_t reg,std::uint8_t& value) {
    Wire.beginTransmission(SY6970_ADDRESS);Wire.write(reg);
    const auto tx=Wire.endTransmission(false);
    const auto count=tx==0?Wire.requestFrom(static_cast<std::uint8_t>(SY6970_ADDRESS),static_cast<std::uint8_t>(1)):0xffu;
    const auto rx=count==1?Wire.read():-1;
#if MYLO_SLEEP_R9_TRACE
    trace::observe_read(observation,reg,tx,count&0xffu,static_cast<std::uint8_t>(rx));
#endif
    if(tx!=0||count!=1)return false;
    value=static_cast<std::uint8_t>(rx);return true;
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
    timer_usb_confirmed=false;timer_buttons_pending=0;timer_ext1_latched=false;
    const auto reset_reason=esp_reset_reason();
    const auto wake_reason=esp_sleep_get_wakeup_cause();
    const bool timer=reset_reason==ESP_RST_DEEPSLEEP&&wake_reason==ESP_SLEEP_WAKEUP_TIMER;
    const auto raw_wake=timer?REG_READ(RTC_CNTL_SLP_WAKEUP_CAUSE_REG):0u;
    const auto raw_ext1=timer?REG_READ(RTC_CNTL_EXT_WAKEUP1_STATUS_REG):0u;
    // IDF 4.4.6 reports TIMER before EXT1 when both are set, and its
    // esp_sleep_get_ext1_wakeup_status() consequently returns 0. Use the
    // actual latched EXT1 bit/status for these two identity-mapped RTC IOs.
    static_assert(boot_pin==0&&foto_pin==17&&RTCIO_GPIO0_CHANNEL==0&&RTCIO_GPIO17_CHANNEL==17);
    if(timer&&(raw_wake&RTC_CNTL_WAKEUP_CAUSE_M&RTC_EXT1_TRIG_EN)) {
        timer_ext1_latched=true;
        timer_buttons_pending=raw_ext1&RTC_CNTL_EXT_WAKEUP1_STATUS_M&wake_mask;
    }
#if MYLO_SLEEP_R9_TRACE
    observation={};wake_slot=wake_archive.size();tracing_probe=false;sample_stage=0;
    observation[trace::StartUs]=trace_stamp();
    observation[trace::Reset]=reset_reason;
    observation[trace::Wake]=wake_reason;
    observation[trace::RawWake]=timer?raw_wake:REG_READ(RTC_CNTL_SLP_WAKEUP_CAUSE_REG);
    observation[trace::Ext1]=timer?raw_ext1:REG_READ(RTC_CNTL_EXT_WAKEUP1_STATUS_REG);
    observation[trace::Seq]=retained.sequence;
    observation[trace::RetainedState]=valid_retained();
    observation[trace::RetainedTag]=retained.tag;
    observation[trace::RetainedRevision]=retained.revision;
    observation[trace::RetainedFlags]=retained.flags;
    observation[trace::RetainedIr]=retained.ir_level;
    observation[trace::RetainedCheck]=retained.check;
    observation[trace::BootPad]=REG_READ(RTC_IO_TOUCH_PAD0_REG);
    observation[trace::PhotoPad]=REG_READ(RTC_IO_PAD_DAC1_REG);
    observation[trace::PadHold]=REG_READ(RTC_CNTL_PAD_HOLD_REG);
    observation[trace::RtcPower]=REG_READ(RTC_CNTL_PWC_REG);
    observation[trace::WireUs]=observation[trace::PowerUs]=observation[trace::EnterUs]=
        observation[trace::DisplayUs]=trace::no_time;
    if(!timer){
        trace_end(trace::Path::NotTimer);return false;
    }
    if(!observation[trace::RetainedState]){trace_end(trace::Path::BadRetained);return false;}
    tracing_probe=true;
#else
    if(!timer||!valid_retained())return false;
#endif
    if(!mylo::sleepdiag::valid(diagnostic_record)){ Counters recovered(diagnostic_record); diagnostic_record=recovered.record(); note_probe(Exit::InvalidRecord); }
    // Keep all peripheral output holds intact until normal setup is chosen.
    if(timer_ext1_latched){
        note_probe(Exit::Button);
#if MYLO_SLEEP_R9_TRACE
        trace_end(trace::Path::Button);
#endif
        return false;
    }
    // Restore the two RTC input modes before trusting any level. Actual
    // df199eb0 TIMER trace had MUX_SEL=0 and FUN_IE=0 on both at entry.
    if(!ready_wake_pin(boot_pin)||!ready_wake_pin(foto_pin)||!rtc_wake_inputs_valid()){
        note_probe(Exit::WakeArmFailed);
#if MYLO_SLEEP_R9_TRACE
        observation[trace::Arm]=1;
        trace_end(trace::Path::ArmFailed);
#endif
        return false;
    }
    if((timer_buttons_pending=wake_buttons_down())){
        note_probe(Exit::Button);
#if MYLO_SLEEP_R9_TRACE
        trace_end(trace::Path::Button);
#endif
        return false;
    }
    powertrace::Snapshot snapshot{};
    snapshot.phase=powertrace::Phase::TimerPreWrite;snapshot.us=esp_timer_get_time();
    const bool wire_ok=Wire.begin(IIC_SDA,IIC_SCL,100000);
#if MYLO_SLEEP_R9_TRACE
    observation[trace::WireFlags]=wire_ok?3u:1u;
#endif
    if(!wire_ok){
        snapshot.outcome=7;note_probe_snapshot(snapshot);
        note_probe(Exit::PmuReadFailed);
#if MYLO_SLEEP_R9_TRACE
        trace_end(trace::Path::ReadFailed);
#endif
        return false;
    }
    Wire.setTimeOut(50);
    const auto probe=sleep_power::inspect(probe_read,&snapshot,true);
    snapshot.outcome=static_cast<std::uint8_t>(probe)+1;
#if MYLO_SLEEP_R9_TRACE
    observation[trace::WireFlags]|=Wire.end()?12u:4u;
    observation[trace::WireUs]=trace_stamp();
#else
    Wire.end();
#endif
    using sleep_power::Result;
    if(probe!=Result::Battery)note_probe_snapshot(snapshot);
    if((timer_buttons_pending=wake_buttons_down())){
        note_probe(Exit::Button);
#if MYLO_SLEEP_R9_TRACE
        trace_end(trace::Path::Button);
#endif
        return false;
    }
    if(probe==Result::ReadError){
        note_probe(Exit::PmuReadFailed);
#if MYLO_SLEEP_R9_TRACE
        trace_end(trace::Path::ReadFailed);
#endif
        return false;
    }
    if(probe==Result::Usb){
        note_probe(Exit::UsbConfirmed);timer_usb_confirmed=true;
#if MYLO_SLEEP_R9_TRACE
        trace_end(trace::Path::UsbDark);
#endif
        return true;
    }
    if(probe!=Result::Battery){
        note_probe(Exit::PmuUnexpected);
#if MYLO_SLEEP_R9_TRACE
        trace_end(trace::Path::Unexpected);
#endif
        return false;
    }
    const bool armed=arm_wake_sources(&timer_buttons_pending);
#if MYLO_SLEEP_R9_TRACE
    observation[trace::Arm]=armed?2u:1u;
#endif
    if(armed)timer_buttons_pending|=wake_buttons_down();
    if(!armed||timer_buttons_pending) {
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
        note_probe(timer_buttons_pending?Exit::Button:Exit::WakeArmFailed);
#if MYLO_SLEEP_R9_TRACE
        trace_end(timer_buttons_pending?trace::Path::Button:trace::Path::ArmFailed);
#endif
        return false;
    }
    // No hold release, sequence increment, retained flag consumption or app
    // peripheral initialization on the periodic absence path.
    note_probe(Exit::NoUsbSleep);
#if MYLO_SLEEP_R9_TRACE
    trace_end(trace::Path::Resleep);
    observation[trace::EnterUs]=trace_stamp();observation[trace::EnterSeq]=retained.sequence;
    trace_save();
#endif
    esp_deep_sleep_start();
    note_sleep_returned();
#if MYLO_SLEEP_R9_TRACE
    trace_end(trace::Path::SleepReturned);trace_save();
#endif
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
       abort_record.reason>0 && abort_record.reason<=static_cast<std::uint32_t>(SleepAbort::PowerChanged) &&
       abort_record.check==(abort_record.tag^abort_record.reason^0x956a017e))
        result.abort_reason=static_cast<SleepAbort>(abort_record.reason);
    abort_record.tag=0;
    const bool deep=result.reset_reason==ESP_RST_DEEPSLEEP;
    const bool ext0=deep&&result.wakeup_cause==ESP_SLEEP_WAKEUP_EXT0;
    const bool ext1=deep&&result.wakeup_cause==ESP_SLEEP_WAKEUP_EXT1;
    const bool timer=deep&&result.wakeup_cause==ESP_SLEEP_WAKEUP_TIMER;
    const auto buttons=ext1 ? esp_sleep_get_ext1_wakeup_status() :
        ext0 ? boot_mask : timer ? timer_buttons_pending : 0;
    // Consume a key wake even if retained application flags are invalid or
    // an EXT1 status bit was missed during simultaneous button edges.
    result.button_wakeup=ext0||ext1||(timer&&timer_ext1_latched)||buttons!=0;
    const bool valid=(ext0||ext1||timer)&&valid_retained();
    trace_cycle_valid=valid&&powertrace::valid(power_trace)&&power_trace.cycle==retained.sequence;
    if(!trace_cycle_valid)power_trace={};
    if(valid) {
        result.boot_wakeup=(buttons&boot_mask)!=0;
        result.foto_wakeup=(buttons&foto_mask)!=0;
        result.timer_wakeup=timer&&timer_usb_confirmed&&!timer_ext1_latched&&!timer_buttons_pending;
        result.clock_valid=retained.flags&1;
        result.date_needs_setting=retained.flags&2;result.sequence=retained.sequence;
    }
    release_holds(valid?retained.ir_level:0);
    release_wake_pins();
    sequence=result.sequence;retained.tag=0; // consumed; cold/reset never trusts flags
    return result;
}
bool sleep_arm_boot() {
    if(digitalRead(boot_pin)==LOW||digitalRead(foto_pin)==LOW)return false;
    if(!arm_wake_sources()){sleep_cancel_boot();return false;}
    return true;
}
void sleep_cancel_boot() {
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    release_wake_pins();
    if(holds_enabled)release_holds(digitalRead(AP1511B_FBC)==HIGH?1:0);
    holds_enabled=false;retained.tag=0;
}
SleepAbort sleep_enter(bool clock_valid,bool date_needs_setting) {
    if(wake_buttons_down())return SleepAbort::WakeButtonHeld;
    const unsigned ir_level=digitalRead(AP1511B_FBC)==HIGH?1:0;
    safe_outputs(ir_level);
    for(auto pin:pins) {
        if(gpio_hold_en(pin)!=ESP_OK) {sleep_cancel_boot();return SleepAbort::PinHold;}
        holds_enabled=true;
    }
    gpio_deep_sleep_hold_en();
    if(wake_buttons_down())return SleepAbort::WakeButtonHeld;
    // Last checked snapshot, after all peripheral teardown. A changed power
    // profile follows the existing visible restart path; never try a repair here.
    powertrace::Snapshot a{};
    if(!power_verify_sleep_hold(&a))return SleepAbort::PowerChanged;
    if(wake_buttons_down())return SleepAbort::WakeButtonHeld;
    retained={magic,version,std::uint32_t((clock_valid?1:0)|(date_needs_setting?2:0)),++sequence,ir_level,0};
    retained.check=checksum(retained);
    const auto boot=power_trace.boot;
    power_trace={};power_trace.a=a;power_trace.cycle=sequence;power_trace.sleep_boot=boot;
    powertrace::seal(power_trace);
#if MYLO_SLEEP_R9_TRACE
    observation[trace::EnterUs]=trace_stamp();observation[trace::EnterSeq]=retained.sequence;
    trace_save();
#endif
    esp_deep_sleep_start();
    return SleepAbort::PinHold;
}
bool sleep_power_trace_has_timer_sample() {
    return trace_cycle_valid&&power_trace.b.phase==powertrace::Phase::TimerPreWrite;
}
void sleep_power_trace_finish(std::uint32_t boot,const powertrace::Snapshot& passive,const powertrace::Snapshot& initialized) {
    if(!trace_cycle_valid)power_trace={};
    if(!sleep_power_trace_has_timer_sample())power_trace.b=passive;
    power_trace.c=initialized;power_trace.boot=boot;powertrace::seal(power_trace);
}
void sleep_power_trace_log() {
    if(!powertrace::valid(power_trace)){Diagnostics.println("POWER_SLEEP_TRACE valid=0");return;}
    const powertrace::Snapshot* entries[]{&power_trace.a,&power_trace.b,&power_trace.c};
    for(unsigned i=0;i<3;++i) {
        const auto& s=*entries[i];
        const char* source="unknown";
        if(s.has(0x11)&&s.has(0x0b)){
            const auto code=s.regs[0x0b]>>5;
            if((s.regs[0x11]&0x80)&&(s.regs[0x0b]&4)&&code>=1&&code<=6)source="usb_hint";
            if(!(s.regs[0x11]&0x80)&&!(s.regs[0x0b]&0x1c)&&!code)source="battery_hint";
        }
        char line[320];
        const int n=std::snprintf(line,sizeof line,
            "POWER_SLEEP_TRACE stage=%c cycle=%lu boot=%08lx phase=%u uptime_us=%llu mask=%06lx complete=%d outcome=%u i2c_error_reg=%02x"
            " source=%s watchdog=%d fault_valid=%d fault_history=%02x fault_current=%02x"
            " 03=%02x 04=%02x 05=%02x 06=%02x 07=%02x 08=%02x 0b=%02x 11=%02x 14=%02x\n",
            'A'+i,(unsigned long)power_trace.cycle,(unsigned long)(i?power_trace.boot:power_trace.sleep_boot),unsigned(s.phase),
            (unsigned long long)s.us,(unsigned long)s.observed,s.complete(),unsigned(s.outcome),unsigned(s.read_error),
            source,s.has(7)?int((s.regs[7]>>4)&3):-1,s.fault_valid,unsigned(s.fault_history),unsigned(s.fault_current),
            unsigned(s.regs[3]),unsigned(s.regs[4]),unsigned(s.regs[5]),unsigned(s.regs[6]),unsigned(s.regs[7]),
            unsigned(s.regs[8]),unsigned(s.regs[11]),unsigned(s.regs[17]),unsigned(s.regs[20]));
        if(n>0&&unsigned(n)<sizeof line)Diagnostics.write(reinterpret_cast<const uint8_t*>(line),n);
    }
}
#if MYLO_SLEEP_R9_TRACE
void sleep_trace_after_power(bool dark) {
    // The full/error path reaches this only after the normal power owner.
    observation[trace::PowerUs]=trace_stamp();
    observation[trace::Display]=dark?trace::SetupDark:trace::SetupVisible;
    trace_save();
}
void sleep_trace_display(const char* reason,bool touch) {
    unsigned code=trace::Other;
    if(reason) {
        if(!std::strcmp(reason,"boot_press"))code=trace::Boot;
        else if(!std::strcmp(reason,"foto_press"))code=trace::Photo;
        else if(!std::strcmp(reason,"idle_policy_input"))code=touch?trace::TouchPolicy:trace::IdleInput;
        else if(!std::strcmp(reason,"power_error"))code=trace::PowerError;
        else if(!std::strcmp(reason,"source_unverified"))code=trace::SourceUnverified;
        else if(!std::strcmp(reason,"battery_sleep_rejected"))code=trace::BatterySleepRejected;
        else if(!std::strcmp(reason,"idle_sleep_rejected"))code=trace::IdleSleepRejected;
        else if(!std::strcmp(reason,"battery_warning"))code=trace::BatteryWarning;
        else if(!std::strcmp(reason,"idle_policy"))code=trace::IdlePolicy;
    }
    // Preserve the first transition to a lit screen following this boot.
    if(observation[trace::DisplayUs]!=trace::no_time)return;
    observation[trace::Display]=code;observation[trace::DisplayUs]=trace_stamp();
    observation[trace::Touch]=touch;trace_save();
}
void sleep_trace_print() {
    mylo::wake_export::print(wake_archive,Diagnostics);
}
#if MYLO_DIAGNOSTICS && MYLO_SLEEP_R9_WIFI_EXPORT
std::size_t sleep_trace_text(char* out,std::size_t capacity) {
    return mylo::wake_export::render(wake_archive,out,capacity);
}
#endif
#endif
void sleep_note_abort(SleepAbort reason) {
    abort_record={0x41424f52,static_cast<std::uint32_t>(reason),0};
    abort_record.check=abort_record.tag^abort_record.reason^0x956a017e;
}
}
