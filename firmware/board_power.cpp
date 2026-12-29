#include "board_diagnostics.h"
#include "board_power.h"
#include "board_pins.h"
#include "mylo/power_control.hpp"
#include "mylo/usb_charging.hpp"
#include "mylo/battery_monitor.hpp"
#include <Arduino.h>
#include <Wire.h>
#include <esp_system.h>
#include <cstdio>

namespace mylo::board {
namespace {
class WirePowerBus final:public PowerRegisterBus {
public:
    bool read(std::uint8_t reg,std::uint8_t& value) override {
        Wire.beginTransmission(SY6970_ADDRESS);Wire.write(reg);
        if(Wire.endTransmission(false)!=0 || Wire.requestFrom(static_cast<std::uint8_t>(SY6970_ADDRESS),static_cast<std::uint8_t>(1))!=1) return false;
        value=static_cast<std::uint8_t>(Wire.read());return true;
    }
    bool write(std::uint8_t reg,std::uint8_t value) override {
        // Only the existing control/ADC fields and fixed limited trial
        // profile are writable. No arbitrary current/voltage, OTG or reset API.
        const bool control_reg=reg==0x02||reg==0x03||reg==0x07;
        const bool fixed_trial=(reg==0x04&&value==0x02)||(reg==0x05&&value==0)||
            (reg==0x06&&(value&0xfc)==0x40)||(reg==0x08&&value==0);
        if(!control_reg&&!fixed_trial)return false;
        if(reg==0x03&&(value&0x10)&&(value&0x60))return false;
        Wire.beginTransmission(SY6970_ADDRESS);Wire.write(reg);Wire.write(value);
        const bool ok=Wire.endTransmission()==0;
        Diagnostics.printf("POWER_WRITE reg=%02x value=%02x ack=%d\n",reg,value,ok);
        return ok;
    }
} wire_bus;
PowerControl control(wire_bus);
UsbCharging usb_charging(control);
BatteryMonitor battery_monitor;
PowerStatus last_battery{};
std::uint32_t last_battery_seen=0;
bool saw_battery=false;
std::uint32_t boot_id=0;
}
void power_begin() {boot_id=esp_random();battery_monitor={};usb_charging.begin(millis());}
void power_tick() {
    usb_charging.tick(millis());
    const auto status=usb_charging.status(millis());
    battery_monitor.update(status,millis());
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
}
PowerStatus power_status() {
    const auto now=millis();auto status=usb_charging.status(now);
    battery_monitor.update(status,now);status.battery_warning=battery_monitor.warning();
    status.battery_percent_valid=battery_monitor.estimate_valid();
    status.battery_percent=battery_monitor.estimated_percent();return status;
}
bool power_verify_sleep_hold() {
    const auto status=power_status();
    if(!status.available||!status.adc_valid||status.control_error||!status.charge_inhibited||
       (status.faults_valid&&status.fault_current))return false;
    std::uint8_t identity=0,config=0,timer=0;
    return wire_bus.read(0x14,identity) && (identity&0x38)==0x08 &&
        wire_bus.read(0x03,config) && !(config&0x10) &&
        wire_bus.read(0x07,timer) && !(timer&0x30);
}
bool power_start_charge_test() {
    const bool ok=usb_charging.begin_diagnostic(millis());
    Diagnostics.printf("CHARGE_TEST start ok=%d limit_mA=%u target_mV=%u software_duration_ms=%lu\n",ok,unsigned(PowerControl::charge_test_current_ma),unsigned(PowerControl::charge_test_target_mv),(unsigned long)PowerControl::charge_test_duration_ms);
    return ok;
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
    Diagnostics.printf("POWER_RUNTIME boot_id=%08lx uptime_ms=%lu reset_reason=%u\n",static_cast<unsigned long>(boot_id),static_cast<unsigned long>(now),unsigned(esp_reset_reason()));
    Diagnostics.printf("USB_CHARGE state=%u enabled=%d active=%d diagnostic=%d verified=%d software_timeout_only=1\n",unsigned(status.usb_charge_state),status.automatic_charge_enabled,status.charging_active,status.charge_test_active,control.verified_control());
    Diagnostics.printf("CHARGE_TEST active=%d result=%u remaining_ms=%lu verified=%d current_valid=%d measured_mA=%u limit_mA=%u target_mV=%u software_timeout_only=1\n",status.charge_test_active,unsigned(status.charge_test_result),(unsigned long)status.charge_test_remaining_ms,control.verified_control(),status.charge_current_valid,status.charge_ma,status.charge_limit_ma,status.target_mv);
    const char* warning=status.battery_warning==BatteryWarning::Low?"low":
        status.battery_warning==BatteryWarning::None?"none":"unknown";
    Diagnostics.printf("POWER_BATTERY_ADVISORY state=%s low_mV=3500 low_delay_ms=10000 recovery_mV=3650 recovery_delay_ms=5000 provisional=1\n",warning);
    Diagnostics.printf("POWER_BATTERY_ESTIMATE valid=%d percent=%u method=generic_ocv candidate_delay_ms=10000 provisional=1\n",status.battery_percent_valid,unsigned(status.battery_percent));
    Diagnostics.printf("POWER hold=%d available=%d adc_fresh=%d error=%s source=%u charge=%u BAT_node_mV=%u battery_terminal_confirmed=%d USB_mV=%u SYS_mV=%u charge_current_valid=%d charge_mA=%u config_charge_limit_mA=%u config_target_mV=%u input_limit_mA=%u fault_history=%02x fault_current=%02x\n",
        control.hold_verified(),status.available,status.adc_valid,control.error(),unsigned(status.source),unsigned(status.charge),status.bat_mv,status.voltage_is_battery,status.usb_mv,status.system_mv,status.charge_current_valid,status.charge_ma,status.charge_limit_ma,status.target_mv,status.input_limit_ma,status.fault_history,status.fault_current);
    Diagnostics.print("POWER_REGS");
    constexpr std::uint8_t registers[]{0x00,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x0b,0x0e,0x0f,0x11,0x12,0x13,0x14};
    for(const auto reg:registers) Diagnostics.printf(" %02x=%02x",reg,raw.values[reg]);
    Diagnostics.println();
    if(saw_battery) Diagnostics.printf("POWER_LAST_BATTERY seen_ms_ago=%lu BAT_mV=%u SYS_mV=%u\n",
        static_cast<unsigned long>(now-last_battery_seen),last_battery.bat_mv,last_battery.system_mv);
    log_saved_charge_end();
}
}
