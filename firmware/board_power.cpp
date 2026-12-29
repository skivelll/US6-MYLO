#include "board_diagnostics.h"
#include "board_power.h"
#include "board_sleep.h"
#include "sleep_power.hpp"
#include "board_pins.h"
#include "mylo/power_control.hpp"
#include "mylo/usb_charging.hpp"
#include "mylo/battery_monitor.hpp"
#include <Arduino.h>
#include <Wire.h>
#include <esp_system.h>
#include <nvs.h>
#include <cstdio>
#if defined(MYLO_DIAGNOSTICS) && MYLO_DIAGNOSTICS
#include "board_audio.h"
#endif

namespace mylo::board {
namespace {
class WirePowerBus final:public PowerRegisterBus {
public:
    std::uint32_t clock_ms(std::uint32_t) const override {return millis();}
    bool read(std::uint8_t reg,std::uint8_t& value) override {
        Wire.beginTransmission(SY6970_ADDRESS);Wire.write(reg);
        const bool ok=Wire.endTransmission(false)==0 && Wire.requestFrom(static_cast<std::uint8_t>(SY6970_ADDRESS),static_cast<std::uint8_t>(1))==1;
        if(ok)value=static_cast<std::uint8_t>(Wire.read());
        if(observation_)observation_->read(reg,ok,ok?value:0);
        return ok;
    }
    bool write(std::uint8_t reg,std::uint8_t value) override {
        if(observation_)observation_->before_write();
        // Only the existing control/ADC fields and fixed limited trial
        // profile are writable. No arbitrary current/voltage, OTG or reset API.
        const bool control_reg=reg==0x02||reg==0x03||reg==0x07;
        const bool fixed_trial=(reg==0x04&&value==0x02)||(reg==0x05&&value==0)||
            (reg==0x06&&(value&0xfc)==0x40)||(reg==0x08&&value==0);
        if(!control_reg&&!fixed_trial)return false;
#if MYLO_USB_CHARGE_128
        if(reg==0x03&&(value&0x10)&&(value&0x60))return false;
#else
        if(reg==0x03&&(value&0x10))return false;
#endif
        Wire.beginTransmission(SY6970_ADDRESS);Wire.write(reg);Wire.write(value);
        const bool ok=Wire.endTransmission()==0;
        Diagnostics.printf("POWER_WRITE reg=%02x value=%02x ack=%d uptime_ms=%lu\n",reg,value,ok,(unsigned long)millis());
        return ok;
    }
private:
    // Only installed within power_begin. The early inhibit path is unchanged.
    powertrace::PassiveRead* observation_=nullptr;
public:
    void observe_init(powertrace::PassiveRead* observation) {observation_=observation;}
} wire_bus;
#if MYLO_USB_CHARGE_128
static_assert(PowerControl::charge_test_current_ma==128&&PowerControl::charge_test_target_mv==4096);
PowerControl control(wire_bus,PowerControl::Mode::Normal);
#else
PowerControl control(wire_bus,PowerControl::Mode::InhibitedDiagnostic);
#endif
std::uint32_t init_start_ms=0,init_end_ms=0;
bool init_verified=false;
class NvsRechargeStore final:public RechargeStore {
public:
    RechargeRecord load() override {
        nvs_handle_t handle{};
        auto err=nvs_open("mylo_recharge",NVS_READONLY,&handle);
        if(err==ESP_ERR_NVS_NOT_FOUND)return RechargeRecord::Missing;
        if(err!=ESP_OK)return RechargeRecord::StoreError;
        std::uint32_t value=0;
        err=nvs_get_u32(handle,"hold",&value);
        nvs_close(handle);
        if(err==ESP_ERR_NVS_NOT_FOUND)return RechargeRecord::Missing;
        if(err!=ESP_OK)return RechargeRecord::StoreError;
        return decode_recharge_record(value);
    }
    bool save(RechargeRecord record) override {
        const auto code=encode_recharge_record(record);nvs_handle_t handle{};
        if(!code||nvs_open("mylo_recharge",NVS_READWRITE,&handle)!=ESP_OK)return false;
        const bool ok=nvs_set_u32(handle,"hold",code)==ESP_OK&&nvs_commit(handle)==ESP_OK;
        nvs_close(handle);return ok;
    }
} recharge_store;
// V1.2 has no proven independent pack/terminal observer in the closed unit.
// Do not substitute the charger BAT node, switch report or battery UI.
class V12RechargeEvidence final:public RechargeEvidence {
public:
    std::uint32_t qualified_epoch() const override {return 0;}
};
const V12RechargeEvidence v12_evidence;
RechargeHold recharge_hold(recharge_store); // deliberately uncalibrated
#if MYLO_USB_CHARGE_128
UsbCharging usb_charging(control);
#else
UsbCharging usb_charging(control,&recharge_hold,&v12_evidence);
#endif
BatteryMonitor battery_monitor;
// Polling the UI must never advance a voltage debounce on cached data.
void observe_battery(const PowerStatus& s) {
    static std::uint32_t generation=0;
    if(!s.available||!s.adc_valid||s.control_error||s.charge==ChargeState::Fault||
       !s.battery_voltage_valid||(s.faults_valid&&s.fault_current)) {
        battery_monitor={};
    } else if(generation!=control.adc_generation()) {
        generation=control.adc_generation();
        battery_monitor.update(s,control.adc_sample_ms(),5000);
    }
}
PowerStatus last_battery{};
std::uint32_t last_battery_seen=0;
bool saw_battery=false;
std::uint32_t boot_id=0;
#if defined(MYLO_DIAGNOSTICS) && MYLO_DIAGNOSTICS
// Observation only; matches the existing limited-trial early stop. Never
// participates in charge control or claims that the BAT node is the cell.
constexpr std::uint16_t alarm_bat_node_mv=4144;
enum class AlarmKind { None, ChargeEnd, BatNode };
struct PowerAlarmEvent {
    AlarmKind kind=AlarmKind::None;
    ChargeEndCause cause=ChargeEndCause::Unspecified;
    ChargeTestResult result=ChargeTestResult::None;
    std::uint32_t sequence=0, observed_ms=0, end_sequence=0, end_ms=0;
    std::uint32_t adc_generation=0, adc_age_ms=0;
    std::uint16_t bat_node_mv=0;
    bool hold_verified=false, node_valid=false, tone_queued=false;
};
PowerAlarmEvent latest_alarm{};
std::uint32_t observed_adc=0, observed_end=0;
unsigned below_alarm_samples=0;
bool high_episode=false;
bool protective_end(ChargeEndCause cause) {
    switch(cause) {
        case ChargeEndCause::Timeout:
        case ChargeEndCause::IoError:
        case ChargeEndCause::ConfigChanged:
        case ChargeEndCause::ControllerFault:
        case ChargeEndCause::ThermalRegulation:
        case ChargeEndCause::VoltageCeiling:
        case ChargeEndCause::StaleAdc:
        case ChargeEndCause::AdcTimeout:return true;
        default:return false;
    }
}
void log_power_alarm(bool query) {
    const auto& a=latest_alarm;
    const char* prefix=query?"POWER_ALARM_SAVED":"POWER_ALARM";
    if(a.kind==AlarmKind::None) {
        Diagnostics.printf("%s boot_id=%08lx present=0\n",prefix,(unsigned long)boot_id);
        return;
    }
    const bool stopped=a.kind==AlarmKind::ChargeEnd;
    char line[432];
    const int n=std::snprintf(line,sizeof line,
        "%s boot_id=%08lx present=1 sequence=%lu uptime_ms=%lu event=%s cause=%s result=%u"
        " end_sequence=%lu ended_ms=%lu hold_verified=%d adc_generation=%lu adc_age_ms=%lu"
        " node_valid=%d BAT_node_mV=%u battery_terminal_confirmed=0 threshold_mV=%u tone_queued=%d\n",
        prefix,(unsigned long)boot_id,(unsigned long)a.sequence,(unsigned long)a.observed_ms,
        stopped?"protective_end":"bat_node_observation",
        stopped?charge_end_cause_text(a.cause):"fresh_bat_node_ceiling",unsigned(a.result),
        (unsigned long)a.end_sequence,(unsigned long)a.end_ms,a.hold_verified,
        (unsigned long)a.adc_generation,(unsigned long)a.adc_age_ms,
        a.node_valid,unsigned(a.bat_node_mv),unsigned(alarm_bat_node_mv),a.tone_queued);
    if(n>0 && unsigned(n)<sizeof line)Diagnostics.write(reinterpret_cast<const uint8_t*>(line),n);
}
void observe_power_alarm(std::uint32_t now,const PowerStatus& status,const ChargeTestEnd& end,
                         std::uint32_t generation,std::uint32_t sample_ms,bool hold_verified) {
    PowerAlarmEvent event{};
    const bool valid_usb_node=status.available && !status.control_error && status.source==PowerSource::Usb &&
        status.adc_valid && status.usb_voltage_valid && status.battery_voltage_valid;
    if(!valid_usb_node)below_alarm_samples=0;
    if(generation && generation!=observed_adc) {
        observed_adc=generation; // A replay of a failed sample cannot rearm or alarm.
        if(valid_usb_node && status.bat_mv>=alarm_bat_node_mv) {
            below_alarm_samples=0;
            if(!high_episode) {
                event.kind=AlarmKind::BatNode;
                event.hold_verified=hold_verified;
                event.node_valid=true;event.bat_node_mv=status.bat_mv;
                event.adc_generation=generation;event.adc_age_ms=now-sample_ms;
            }
            high_episode=true;
        } else if(valid_usb_node && high_episode) {
            // Require two consecutive new below-ceiling USB conversions, not
            // an unplug, stale notification or repeated display reading.
            if(++below_alarm_samples>=2) {high_episode=false;below_alarm_samples=0;}
        }
    }
    if(end.present && end.sequence && end.sequence!=observed_end) {
        observed_end=end.sequence;
        if(protective_end(end.cause)) {
            // The authoritative stop supersedes a coincident observation.
            event={};event.kind=AlarmKind::ChargeEnd;event.cause=end.cause;event.result=end.result;
            event.end_sequence=end.sequence;event.end_ms=end.ended_ms;event.hold_verified=end.verified_hold;
            const auto before=decode_power(end.registers);
            event.node_valid=end.adc_sampled && end.adc_generation &&
                before.source==PowerSource::Usb && before.adc_valid && before.battery_voltage_valid;
            if(event.node_valid) {
                event.bat_node_mv=before.bat_mv;
                event.adc_generation=end.adc_generation;event.adc_age_ms=end.adc_age_ms;
            }
            if(end.cause==ChargeEndCause::VoltageCeiling && event.node_valid && event.bat_node_mv>=alarm_bat_node_mv) {
                high_episode=true;below_alarm_samples=0;
            }
        }
    }
    if(event.kind==AlarmKind::None)return;
    event.sequence=latest_alarm.sequence+1;event.observed_ms=now;
    // The established audio worker accepts a bounded zero-wait enqueue. A
    // failed attempt gets logged once and never changes the charging state.
    event.tone_queued=audio_play_diagnostic();
    latest_alarm=event;
    log_power_alarm(false);
}
#endif
}
}
#include "early_inhibit.hpp"
#include <esp_timer.h>
#include <nvs_flash.h>
namespace {
struct StartupTrace {
    unsigned app, wire, verified, handoff, arduino, test_start, test_end, nvs, ready, setup, normal;
    unsigned result, released;
} startup{};
unsigned stamp() { return static_cast<unsigned>(esp_timer_get_time()); }
}
extern "C" void __real_app_main();
extern "C" void __wrap_app_main() {
    startup.app=stamp();
    // Only a volatile inhibit. Timer wakes must retain the original read-only probe.
    if (esp_reset_reason()!=ESP_RST_DEEPSLEEP) {
        startup.result=mylo::early::bus_error;
        if (Wire.begin(IIC_SDA,IIC_SCL,100000)) {
            startup.wire=stamp();
            const auto timeout=Wire.getTimeOut();
            Wire.setTimeOut(10);
            startup.result=mylo::early::inhibit(mylo::board::wire_bus);
            startup.verified=stamp();
            Wire.setTimeOut(timeout);
            startup.released=Wire.end();
        }
    }
    startup.handoff=stamp();
    __real_app_main();
}
extern "C" void __real_initArduino();
extern "C" void __wrap_initArduino() {
    startup.arduino=stamp();
    __real_initArduino();
    startup.ready=stamp();
}
extern "C" bool __real_esp_spiram_test();
extern "C" bool __wrap_esp_spiram_test() {
    startup.test_start=stamp();
    const bool ok=__real_esp_spiram_test();
    startup.test_end=stamp();
    return ok;
}
extern "C" esp_err_t __real_nvs_flash_init();
extern "C" esp_err_t __wrap_nvs_flash_init() {
    const auto t=stamp();
    const auto result=__real_nvs_flash_init();
    if(startup.arduino && !startup.ready) startup.nvs+=stamp()-t;
    return result;
}
void mylo_setup_marker() { startup.setup=stamp(); }

namespace mylo::board {
void power_begin() {
    startup.normal=stamp();
    init_start_ms=millis();
    boot_id=esp_random();battery_monitor={};
    powertrace::Snapshot passive{};
    if(!sleep_power_trace_has_timer_sample()) {
        passive.us=esp_timer_get_time();
        const bool earlier_write=startup.result==mylo::early::inhibited||
            startup.result==mylo::early::write_error||startup.result==mylo::early::verify_error;
        passive.phase=earlier_write?powertrace::Phase::AfterInhibitAttempt:powertrace::Phase::StartPreWrite;
    }
    powertrace::PassiveRead observation(passive.phase==powertrace::Phase::Missing?nullptr:&passive);
    if(passive.phase!=powertrace::Phase::Missing)wire_bus.observe_init(&observation);
    usb_charging.begin(millis(),esp_reset_reason()==ESP_RST_POWERON);
    wire_bus.observe_init(nullptr);
    init_end_ms=millis();init_verified=control.hold_verified();
    auto initialized=powertrace::after_init(control.registers(init_end_ms),esp_timer_get_time());
    initialized.outcome=init_verified?5:6;
    sleep_power_trace_finish(boot_id,passive,initialized);
#if defined(MYLO_DIAGNOSTICS) && MYLO_DIAGNOSTICS
    latest_alarm={};observed_adc=observed_end=0;below_alarm_samples=0;high_episode=false;
#endif
}
void power_awake_runtime_ready(){usb_charging.awake_runtime_ready();}
void power_tick() {
    usb_charging.tick(millis());
    const auto status=usb_charging.status(millis());
    observe_battery(status);
    if(status.source==PowerSource::Battery && status.voltage_is_battery) {
        last_battery=status;last_battery_seen=millis();saw_battery=true;
    }
    static bool failed=false;
    const bool current=!control.verified_control();
    if(current&&!failed) Diagnostics.printf("POWER_CONTROL_FAILURE error=%s disconnect_usb=1\n",control.error());
    failed=current;
    static UsbChargeState prior_usb=UsbChargeState::Off;
    if(status.usb_charge_state!=prior_usb) {
        prior_usb=status.usb_charge_state;
        Diagnostics.printf("USB_CHARGE transition state=%u active=%d verified=%d hold=%d\n",unsigned(prior_usb),status.charging_active,control.verified_control(),control.hold_verified());
    }
    static ChargeTestResult prior=ChargeTestResult::None;
    if(status.charge_test_result!=prior) {
        prior=status.charge_test_result;
        Diagnostics.printf("CHARGE_TEST result=%u active=%d remaining_ms=%lu verified=%d hold=%d\n",unsigned(prior),status.charge_test_active,(unsigned long)status.charge_test_remaining_ms,control.verified_control(),control.hold_verified());
        const auto end=control.saved_charge_end();
        static std::uint32_t logged_end=0;
        if(end.present&&end.sequence!=logged_end) {
            logged_end=end.sequence;
            Diagnostics.printf("CHARGE_END sequence=%lu result=%u elapsed_ms=%lu valid=%d adc_fresh=%d fault_valid=%d fault_current=%02x verified_hold=%d",(unsigned long)end.sequence,unsigned(end.result),(unsigned long)end.elapsed_ms,end.registers.valid,end.registers.adc_fresh,end.registers.faults_valid,end.registers.fault_current,end.verified_hold);
            for(const auto reg:{0x03,0x04,0x05,0x06,0x07,0x08,0x0b,0x0e,0x11,0x12,0x13})
                Diagnostics.printf(" %02x=%02x",reg,end.registers.values[reg]);
            Diagnostics.println();
        }
    }
#if defined(MYLO_DIAGNOSTICS) && MYLO_DIAGNOSTICS
    observe_power_alarm(millis(),status,control.saved_charge_end(),control.adc_generation(),control.adc_sample_ms(),control.hold_verified());
#endif
}
PowerStatus power_status() {
    const auto now=millis();auto status=usb_charging.status(now);
#if defined(MYLO_DIAGNOSTICS) && MYLO_DIAGNOSTICS
    status.diagnostic_observer=control.inhibit_only();
#endif
    observe_battery(status);status.battery_warning=battery_monitor.warning();
    status.battery_percent_valid=battery_monitor.estimate_valid();
    status.battery_percent=battery_monitor.estimated_percent();return status;
}
bool power_verify_sleep_hold(powertrace::Snapshot* snapshot) {
    const auto status=power_status();
    if(snapshot) {
        const auto raw=control.registers(millis());
        snapshot->phase=powertrace::Phase::BeforeSleep;snapshot->us=esp_timer_get_time();
        snapshot->fault_history=raw.fault_history;snapshot->fault_current=raw.fault_current;
        snapshot->fault_valid=raw.faults_valid; // existing owner, no new latch read
    }
    if(!status.available||!status.adc_valid||status.control_error||!status.charge_inhibited||
       !status.faults_valid||status.fault_current||status.thermal_regulation)return false;
    const auto result=sleep_power::inspect([](std::uint8_t reg,std::uint8_t& value){
        return wire_bus.read(reg,value);
    },snapshot);
    if(snapshot)snapshot->outcome=static_cast<std::uint8_t>(result)+1;
    return result==sleep_power::Result::Battery;
}
bool power_start_charge_test() {
    Diagnostics.printf("%s","CHARGE_TEST start ok=0 reason=managed_no_service\n");
    return false;
}
bool power_stop_charge_test() {
    const bool ok=usb_charging.finish_diagnostic(millis());
    Diagnostics.printf("CHARGE_TEST stop ok=%d hold=%d\n",ok,control.hold_verified());return ok;
}
bool power_charge_test_active(){return control.charge_test_active();}
bool power_pause_usb_charge(){const bool ok=usb_charging.pause(millis());Diagnostics.printf("USB_CHARGE pause ok=%d hold=%d\n",ok,control.hold_verified());return ok;}
bool power_resume_usb_charge(){const bool ok=usb_charging.resume(millis());Diagnostics.printf("USB_CHARGE resume ok=%d\n",ok);return ok;}
bool power_begin_work(){return usb_charging.begin_work(millis());}
void power_end_work(){usb_charging.end_work(millis());}
static void log_saved_charge_end() {
    const auto end=control.saved_charge_end();
    if(!end.present) {
        Diagnostics.printf("CHARGE_END_SAVED boot_id=%08lx present=0\n",(unsigned long)boot_id);
        return;
    }
    const auto& r=end.registers;
    const auto& v=r.values;
    char line[512];
    const int n=std::snprintf(line,sizeof line,
        "CHARGE_END_SAVED boot_id=%08lx present=1 sequence=%lu result=%u elapsed_ms=%lu ended_ms=%lu mode=%s phase=pre_hold"
        " valid=%d adc_fresh=%d fault_valid=%d fault_history=%02x fault_current=%02x verified_hold=%d"
        " adc_sampled=%d adc_generation=%lu adc_age_ms=%lu"
        " 00=%02x 02=%02x 03=%02x 04=%02x 05=%02x 06=%02x 07=%02x 08=%02x 0b=%02x 0e=%02x 0f=%02x 11=%02x 12=%02x 13=%02x 14=%02x\n",
        (unsigned long)boot_id,(unsigned long)end.sequence,unsigned(end.result),(unsigned long)end.elapsed_ms,
        (unsigned long)end.ended_ms,end.usb?"usb":"diagnostic",
        r.valid,r.adc_fresh,r.faults_valid,unsigned(r.fault_history),unsigned(r.fault_current),end.verified_hold,
        end.adc_sampled,(unsigned long)end.adc_generation,(unsigned long)end.adc_age_ms,
        unsigned(v[0]),unsigned(v[2]),unsigned(v[3]),unsigned(v[4]),unsigned(v[5]),unsigned(v[6]),unsigned(v[7]),unsigned(v[8]),
        unsigned(v[11]),unsigned(v[14]),unsigned(v[15]),unsigned(v[17]),unsigned(v[18]),unsigned(v[19]),unsigned(v[20]));
    // DiagnosticBuffer accepts or drops a complete write, including the newline.
    if(n>0 && unsigned(n)<sizeof line)Diagnostics.write(reinterpret_cast<const uint8_t*>(line),n);
}
void power_log_status() {
    const auto now=millis();const auto raw=control.registers(now);const auto status=power_status();
    Diagnostics.printf("POWER_START_US app=%u wire=%u checked=%u result=%u released=%u handoff=%u arduino=%u test_start=%u test_end=%u nvs_duration=%u ready=%u setup=%u normal=%u\n",
        startup.app,startup.wire,startup.verified,startup.result,startup.released,startup.handoff,
        startup.arduino,startup.test_start,startup.test_end,startup.nvs,startup.ready,startup.setup,startup.normal);
    Diagnostics.printf("POWER_INIT mode=%s begin_ms=%lu end_ms=%lu initial_ok=%d current_ok=%d pre_mcu=unknown\n",control.inhibit_only()?"inhibit_only":"usb_128",
        (unsigned long)init_start_ms,(unsigned long)init_end_ms,init_verified,control.hold_verified());
    Diagnostics.printf("POWER_RUNTIME boot_id=%08lx uptime_ms=%lu reset_reason=%u\n",static_cast<unsigned long>(boot_id),static_cast<unsigned long>(now),unsigned(esp_reset_reason()));
    Diagnostics.printf("USB_CHARGE state=%u enabled=%d active=%d diagnostic=%d verified=%d software_timeout_only=1\n",unsigned(status.usb_charge_state),status.automatic_charge_enabled,status.charging_active,status.charge_test_active,control.verified_control());
    Diagnostics.printf("CHARGE_TEST active=%d result=%u remaining_ms=%lu verified=%d current_valid=%d measured_mA=%u limit_mA=%u target_mV=%u software_timeout_only=1\n",status.charge_test_active,unsigned(status.charge_test_result),(unsigned long)status.charge_test_remaining_ms,control.verified_control(),status.charge_current_valid,status.charge_ma,status.charge_limit_ma,status.target_mv);
    const char* warning=status.battery_warning==BatteryWarning::Low?"low":
        status.battery_warning==BatteryWarning::None?"none":"unknown";
    Diagnostics.printf("POWER_BATTERY_ADVISORY state=%s low_mV=3500 low_delay_ms=10000 recovery_mV=3650 recovery_delay_ms=5000 provisional=1\n",warning);
    Diagnostics.printf("POWER_BATTERY_ESTIMATE valid=%d percent=%u method=lilygo_linear candidate_delay_ms=10000 provisional=1\n",status.battery_percent_valid,unsigned(status.battery_percent));
    Diagnostics.printf("POWER hold=%d available=%d adc_fresh=%d error=%s source=%u charge=%u BAT_node_mV=%u battery_terminal_confirmed=%d USB_mV=%u SYS_mV=%u charge_current_valid=%d charge_mA=%u config_charge_limit_mA=%u config_target_mV=%u input_limit_mA=%u fault_history=%02x fault_current=%02x\n",
        control.hold_verified(),status.available,status.adc_valid,control.error(),unsigned(status.source),unsigned(status.charge),status.bat_mv,status.voltage_is_battery,status.usb_mv,status.system_mv,status.charge_current_valid,status.charge_ma,status.charge_limit_ma,status.target_mv,status.input_limit_ma,status.fault_history,status.fault_current);
    Diagnostics.print("POWER_REGS");
    constexpr std::uint8_t registers[]{0x00,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x0b,0x0e,0x0f,0x11,0x12,0x13,0x14};
    for(const auto reg:registers) Diagnostics.printf(" %02x=%02x",reg,raw.values[reg]);
    Diagnostics.println();
    if(saw_battery) Diagnostics.printf("POWER_LAST_BATTERY seen_ms_ago=%lu BAT_mV=%u SYS_mV=%u\n",
        static_cast<unsigned long>(now-last_battery_seen),last_battery.bat_mv,last_battery.system_mv);
    Diagnostics.printf("RECHARGE_HOLD record=%u fault_pending=%d profile_calibrated=%d usb_pack_confirmed=%d\n",
        unsigned(recharge_hold.record()),recharge_hold.fault_pending(),recharge_hold.profile_valid(),v12_evidence.qualified_epoch()!=0);
    const auto end=control.saved_charge_end();
    const auto generation=control.adc_generation();
    Diagnostics.printf("POWER_R3 policy=managed_unqualified ordinary_enable=0 service_enable=0 reason=%s adc_generation=%lu adc_age_ms=%lu dpm=%02x end_cause=%s\n",
        charge_block_reason_text(status.charge_block),(unsigned long)generation,(unsigned long)(generation?now-control.adc_sample_ms():0),
        unsigned(raw.values[0x13]&0xc0),charge_end_cause_text(end.cause));
    log_saved_charge_end();
    sleep_power_trace_log();
#if defined(MYLO_DIAGNOSTICS) && MYLO_DIAGNOSTICS
    log_power_alarm(true);
#endif
}
}
