#pragma once
#include <array>
#include <cstdint>

namespace mylo {
enum class PowerSource { Unknown, Usb, Battery };
enum class ChargeState { Unknown, Held, Idle, Precharge, Charging, Complete, Fault };
enum class UsbChargeState { Off, Waiting, Preparing, Charging, Complete, Paused, Fault, TimedOut, RechargeHold };
enum class BatteryWarning { Unknown, None, Low };
enum class ChargeTestResult { None, Running, UserStopped, Completed, Expired, Prerequisite, IoError, ConfigChanged, UsbLost, Fault, Stale, AdcTimeout };
// Additional cause, separate from the stable pre-R2 result codes in existing logs.
enum class ChargeEndCause { Unspecified, Completed, UserStop, Timeout, IoError, ConfigChanged,
    UsbLost, ControllerFault, ThermalRegulation, VoltageCeiling, StaleAdc, AdcTimeout };
const char* charge_end_cause_text(ChargeEndCause cause);
// Consumer-facing decision; not an override and not a proof of physical CHG=0.
enum class ChargeBlockReason { None, HoldUnverified, ControllerFault, FaultLock,
    MissingAdc, Thermal, NoUsb, Prerequisites, Storage, UnconfirmedCycle,
    ProfileUnverified, PackUnverified, CommissioningMissing, FullHold,
    Qualifying, WorkPause, Paused, Timeout };
const char* charge_block_reason_text(ChargeBlockReason reason);
struct PowerRegisters {
    std::array<std::uint8_t,0x15> values{};
    bool valid=false, adc_fresh=false, faults_valid=false;
    std::uint8_t fault_history=0, fault_current=0;
};
struct PowerStatus {
    bool available=false, adc_valid=false, charge_inhibited=false, control_error=false;
    bool charge_test_active=false,charging_active=false,automatic_charge_enabled=false;
    bool usb_charge_automatic=false;
    bool diagnostic_observer=false;
    bool managed_charge=false;
    ChargeBlockReason charge_block=ChargeBlockReason::None;
    std::uint32_t usb_charge_session=0;
    UsbChargeState usb_charge_state=UsbChargeState::Off;
    std::uint32_t charge_test_remaining_ms=0;
    ChargeTestResult charge_test_result=ChargeTestResult::None;
    bool battery_voltage_valid=false, usb_voltage_valid=false, system_voltage_valid=false;
    // With USB connected and Q3 OFF, BAT is not necessarily the cell terminal.
    bool voltage_is_battery=false, charge_current_valid=false;
    PowerSource source=PowerSource::Unknown;
    ChargeState charge=ChargeState::Unknown;
    BatteryWarning battery_warning=BatteryWarning::Unknown;
    // Generic voltage-curve estimate, not a measured state of charge.
    bool battery_percent_valid=false;
    std::uint8_t battery_percent=0;
    std::uint16_t bat_mv=0, usb_mv=0, system_mv=0, charge_ma=0;
    std::uint16_t charge_limit_ma=0, input_limit_ma=0, target_mv=0;
    bool faults_valid=false, thermal_regulation=false;
    std::uint8_t fault_history=0, fault_current=0;
};
PowerStatus decode_power(const PowerRegisters& registers);
const char* usb_charge_state_text(UsbChargeState state);
const char* power_source_text(PowerSource source);
const char* power_charge_text(ChargeState charge);
const char* charge_test_result_text(ChargeTestResult result);
}
