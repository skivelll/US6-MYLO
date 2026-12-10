#include "mylo/power.hpp"
#include "test.hpp"
#include <cstring>

using namespace mylo;
namespace {
PowerRegisters original() {
    PowerRegisters r;r.valid=true;
    r.values[0x00]=0x48;r.values[0x02]=0x1d;r.values[0x03]=0x1a;
    r.values[0x04]=0x20;r.values[0x06]=0x5e;r.values[0x07]=0x9d;
    r.values[0x0b]=0xbf;r.values[0x0e]=0x5f;r.values[0x0f]=0x43;
    r.values[0x11]=0x80;r.values[0x12]=0;r.values[0x14]=0x0c;
    return r;
}
PowerRegisters measured() {
    auto r=original();r.adc_fresh=true;r.faults_valid=true;
    r.values[0x03]=0x0a;r.values[0x07]=0x8d;
    r.values[0x0e]=80;r.values[0x0f]=90;r.values[0x11]=0x98;
    return r;
}
}
int main() {
    test("original_readonly_dump_is_configuration_not_fresh_battery_measurement",[]{
        const auto s=decode_power(original());
        CHECK(s.available);CHECK(s.source==PowerSource::Usb);
        CHECK(s.charge_limit_ma==2048);CHECK(s.input_limit_ma==500);CHECK(s.target_mv==4208);
        CHECK(!s.adc_valid);CHECK(!s.battery_voltage_valid);CHECK(!s.usb_voltage_valid);
        CHECK(!s.system_voltage_valid);CHECK(!s.voltage_is_battery);CHECK(!s.charge_current_valid);
        CHECK(s.bat_mv==0);CHECK(s.charge_ma==0);CHECK(!s.charge_inhibited);
    });
    test("verified_hold_preserves_real_voltages_without_claiming_cell_presence",[]{
        const auto s=decode_power(measured());CHECK(s.available);CHECK(s.adc_valid);
        CHECK(s.charge_inhibited);CHECK(s.charge==ChargeState::Held);
        CHECK(s.battery_voltage_valid);CHECK(s.bat_mv==3904);CHECK(s.system_mv==4104);
        CHECK(s.usb_voltage_valid);CHECK(s.usb_mv==5000);CHECK(!s.voltage_is_battery);
        CHECK(!s.charge_current_valid);CHECK(s.charge_ma==0);
    });
    test("i2c_failure_or_wrong_chip_clears_every_previous_measurement",[]{
        auto r=measured();r.valid=false;auto s=decode_power(r);
        CHECK(!s.available);CHECK(!s.adc_valid);CHECK(s.bat_mv==0);CHECK(s.charge==ChargeState::Unknown);
        r.valid=true;
        for(unsigned pn=0;pn<8;++pn) if(pn!=1) {
            r.values[0x14]=static_cast<std::uint8_t>(pn<<3);s=decode_power(r);
            CHECK(!s.available);CHECK(s.source==PowerSource::Unknown);CHECK(s.input_limit_ma==0);
        }
    });
    test("stale_pending_and_unsupported_continuous_conversions_hide_measurements",[]{
        auto r=measured();r.adc_fresh=false;CHECK(!decode_power(r).adc_valid);
        r.adc_fresh=true;
        for(const auto bits:{0x80,0x40,0xc0}) {
            r.values[0x02]=static_cast<std::uint8_t>(0x1d|bits);const auto s=decode_power(r);
            CHECK(!s.adc_valid);CHECK(!s.battery_voltage_valid);CHECK(!s.charge_current_valid);CHECK(s.bat_mv==0);
        }
    });
    test("usb_removal_cannot_reuse_latched_charge_current",[]{
        auto r=measured();r.values[0x03]=0x1a;r.values[0x0b]=0x14;r.values[0x12]=8;
        auto s=decode_power(r);CHECK(s.charge==ChargeState::Charging);CHECK(s.charge_current_valid);CHECK(s.charge_ma==400);
        r.values[0x11]&=0x7f;r.values[0x0b]=0;s=decode_power(r);
        CHECK(s.source==PowerSource::Battery);CHECK(s.voltage_is_battery);
        CHECK(s.charge==ChargeState::Idle);CHECK(!s.charge_current_valid);CHECK(s.charge_ma==0);
        r.adc_fresh=false;s=decode_power(r);CHECK(s.source==PowerSource::Unknown);CHECK(!s.voltage_is_battery);
    });
    test("charge_phase_and_enable_gate_current_and_fault_history_is_not_current_fault",[]{
        auto r=measured();r.values[0x03]=0x1a;r.values[0x12]=0x88;
        for(unsigned phase=0;phase<4;++phase) {
            r.values[0x0b]=static_cast<std::uint8_t>(0xa4|(phase<<3));auto s=decode_power(r);
            CHECK(s.charge_current_valid==(phase==1||phase==2));CHECK(s.charge_ma==((phase==1||phase==2)?400:0));
        }
        r.values[0x0b]=0xb4;r.fault_history=0x80;
        auto s=decode_power(r);CHECK(s.fault_history==0x80);CHECK(s.charge==ChargeState::Charging);
        r.fault_current=0x10;s=decode_power(r);CHECK(s.charge==ChargeState::Fault);
        CHECK(!s.charge_current_valid);CHECK(s.charge_ma==0);
        r.faults_valid=false;s=decode_power(r);CHECK(!s.faults_valid);CHECK(s.fault_current==0);
    });
    test("adc_masks_status_bits_rejects_rails_and_out_of_range_inputs",[]{
        auto r=measured();r.values[0x0e]|=0x80;r.values[0x0f]|=0x80;
        auto s=decode_power(r);CHECK(s.bat_mv==3904);CHECK(s.system_mv==4104);CHECK(s.thermal_regulation);
        for(const auto rail:{0,127}) {
            r.values[0x0e]=static_cast<std::uint8_t>(rail);r.values[0x0f]=static_cast<std::uint8_t>(rail);
            r.values[0x11]=static_cast<std::uint8_t>(0x80|rail);s=decode_power(r);
            CHECK(!s.battery_voltage_valid);CHECK(!s.system_voltage_valid);CHECK(!s.usb_voltage_valid);
            CHECK(s.bat_mv==0);CHECK(s.usb_mv==0);
        }
        r=measured();r.values[0x0e]=10;r.values[0x11]=0x8c;s=decode_power(r);
        CHECK(s.battery_voltage_valid);CHECK(!s.usb_voltage_valid);
        r.values[0x0e]=126;CHECK(!decode_power(r).battery_voltage_valid);
    });
    test("charge_disable_without_watchdog_disable_is_not_persistent_hold",[]{
        auto r=measured();r.values[0x07]=0x9d;const auto s=decode_power(r);
        CHECK(!s.charge_inhibited);CHECK(s.charge==ChargeState::Idle);
        CHECK(std::strcmp(power_charge_text(s.charge),"Заряд не идёт")==0);
    });
    test("otg_output_is_not_external_usb_and_config_codes_saturate_at_hardware_limits",[]{
        auto r=measured();r.values[0x0b]=0xe4;r.values[0x03]=0x2a;
        auto s=decode_power(r);CHECK(s.source==PowerSource::Battery);CHECK(!s.usb_voltage_valid);
        r.values[0x04]=0xff;r.values[0x06]=0xff;r.values[0x00]=0xff;s=decode_power(r);
        CHECK(s.charge_limit_ma==5056);CHECK(s.target_mv==4608);CHECK(s.input_limit_ma==3250);
        for(unsigned source=0;source<3;++source) CHECK(std::strlen(power_source_text(static_cast<PowerSource>(source)))>0);
        for(unsigned charge=0;charge<8;++charge) CHECK(std::strlen(power_charge_text(static_cast<ChargeState>(charge)))>0);
    });
}
