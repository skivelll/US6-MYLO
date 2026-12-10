#include "board_power.h"
#include "board_pins.h"
#include "mylo/power_control.hpp"
#include <Arduino.h>
#include <Wire.h>
#include <esp_system.h>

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
        // This build has no charge-enable, current/voltage, OTG or reset API.
        if(reg!=0x02&&reg!=0x03&&reg!=0x07) return false;
        Wire.beginTransmission(SY6970_ADDRESS);Wire.write(reg);Wire.write(value);
        const bool ok=Wire.endTransmission()==0;
        Serial.printf("POWER_WRITE reg=%02x value=%02x ack=%d\n",reg,value,ok);
        return ok;
    }
} wire_bus;
PowerControl control(wire_bus);
PowerStatus last_battery{};
std::uint32_t last_battery_seen=0;
bool saw_battery=false;
std::uint32_t boot_id=0;
}
void power_begin() {boot_id=esp_random();control.begin(millis());}
void power_tick() {
    control.tick(millis());
    const auto status=control.status(millis());
    if(status.source==PowerSource::Battery && status.voltage_is_battery) {
        last_battery=status;last_battery_seen=millis();saw_battery=true;
    }
    static bool failed=false;
    const bool current=!control.hold_verified();
    if(current&&!failed) Serial.printf("POWER_HOLD_FAILURE error=%s disconnect_battery=1\n",control.error());
    failed=current;
}
PowerStatus power_status() {return control.status(millis());}
void power_log_status() {
    const auto now=millis();const auto raw=control.registers(now);const auto status=control.status(now);
    Serial.printf("POWER_RUNTIME boot_id=%08lx uptime_ms=%lu reset_reason=%u\n",static_cast<unsigned long>(boot_id),static_cast<unsigned long>(now),unsigned(esp_reset_reason()));
    Serial.printf("POWER hold=%d available=%d adc_fresh=%d error=%s source=%u charge=%u BAT_node_mV=%u battery_terminal_confirmed=%d USB_mV=%u SYS_mV=%u charge_current_valid=%d charge_mA=%u config_charge_limit_mA=%u config_target_mV=%u input_limit_mA=%u fault_history=%02x fault_current=%02x\n",
        control.hold_verified(),status.available,status.adc_valid,control.error(),unsigned(status.source),unsigned(status.charge),status.bat_mv,status.voltage_is_battery,status.usb_mv,status.system_mv,status.charge_current_valid,status.charge_ma,status.charge_limit_ma,status.target_mv,status.input_limit_ma,status.fault_history,status.fault_current);
    Serial.print("POWER_REGS");
    constexpr std::uint8_t registers[]{0x00,0x02,0x03,0x04,0x06,0x07,0x0b,0x0e,0x0f,0x11,0x12,0x13,0x14};
    for(const auto reg:registers) Serial.printf(" %02x=%02x",reg,raw.values[reg]);
    Serial.println();
    if(saw_battery) Serial.printf("POWER_LAST_BATTERY seen_ms_ago=%lu BAT_mV=%u SYS_mV=%u\n",
        static_cast<unsigned long>(now-last_battery_seen),last_battery.bat_mv,last_battery.system_mv);
}
}
