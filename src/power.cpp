#include "mylo/power.hpp"
#include <algorithm>

namespace mylo {
namespace {
bool voltage_sample(std::uint8_t value,int base,int step,int minimum,int maximum,std::uint16_t& result) {
    const int code=value&0x7f;
    const int millivolts=base+step*code;
    // End codes cannot distinguish a valid measurement from the ADC rail.
    if(code==0 || code==127 || millivolts<minimum || millivolts>maximum) return false;
    result=static_cast<std::uint16_t>(millivolts);
    return true;
}
}
PowerStatus decode_power(const PowerRegisters& registers) {
    PowerStatus result;
    const auto& r=registers.values;
    if(!registers.valid || (r[0x14]&0x38)!=0x08) return result;
    result.available=true;
    result.charge_limit_ma=static_cast<std::uint16_t>(std::min(int(r[0x04]&0x7f),79)*64);
    result.input_limit_ma=static_cast<std::uint16_t>(100+(r[0x00]&0x3f)*50);
    result.target_mv=static_cast<std::uint16_t>(3840+std::min(int(r[0x06]>>2),48)*16);
    const bool charge_enabled=(r[0x03]&0x10)!=0;
    result.charge_inhibited=!charge_enabled && (r[0x07]&0x30)==0;
    result.faults_valid=registers.faults_valid;
    if(result.faults_valid) {
        result.fault_history=registers.fault_history;
        result.fault_current=registers.fault_current;
    }
    const unsigned phase=(r[0x0b]>>3)&3;
    // BUS_GD can also be high while the battery is supplying VBUS in OTG mode.
    // It must not become a claim that an external charger is present.
    const bool otg=(r[0x03]&0x20)!=0 || (r[0x0b]>>5)==7;
    const bool external=!otg && ((r[0x11]&0x80)!=0 || (r[0x0b]&4)!=0);
    if(external) result.source=PowerSource::Usb;
    // This adapter uses completed one-shot conversions. A disabled ADC's old
    // registers, a pending conversion, or continuous mode alone prove no freshness.
    result.adc_valid=registers.adc_fresh && (r[0x02]&0xc0)==0;
    if(result.adc_valid) {
        result.battery_voltage_valid=voltage_sample(r[0x0e],2304,20,2500,4608,result.bat_mv);
        result.system_voltage_valid=voltage_sample(r[0x0f],2304,20,2500,5000,result.system_mv);
        if(external && (r[0x11]&0x80))
            result.usb_voltage_valid=voltage_sample(r[0x11],2600,100,3900,6000,result.usb_mv);
        result.thermal_regulation=(r[0x0e]&0x80)!=0;
        if(!external && result.battery_voltage_valid && result.system_voltage_valid)
            result.source=PowerSource::Battery;
        result.voltage_is_battery=result.source==PowerSource::Battery && result.battery_voltage_valid;
        if(external && charge_enabled && (phase==1 || phase==2) && !result.fault_current) {
            result.charge_current_valid=true;
            result.charge_ma=static_cast<std::uint16_t>((r[0x12]&0x7f)*50);
        }
    }
    if(result.faults_valid && result.fault_current) {
        result.charge=ChargeState::Fault;
        result.charge_current_valid=false;
        result.charge_ma=0;
    } else if(!external) result.charge=result.source==PowerSource::Battery?ChargeState::Idle:ChargeState::Unknown;
    else if(result.charge_inhibited) result.charge=ChargeState::Held;
    else if(!charge_enabled) result.charge=ChargeState::Idle;
    else switch(phase) {
        case 0: result.charge=ChargeState::Idle;break;
        case 1: result.charge=ChargeState::Precharge;break;
        case 2: result.charge=ChargeState::Charging;break;
        case 3: result.charge=ChargeState::Complete;break;
    }
    return result;
}
const char* power_source_text(PowerSource source) {
    switch(source) {
        case PowerSource::Usb:return "От USB";
        case PowerSource::Battery:return "От аккумулятора";
        default:return "Питание: нет данных";
    }
}
const char* usb_charge_state_text(UsbChargeState state) {
    switch(state) {
        case UsbChargeState::Off:return "Автозаряд выключен";
        case UsbChargeState::Waiting:return "Ожидание USB";
        case UsbChargeState::Preparing:return "Проверка питания";
        case UsbChargeState::Charging:return "Заряжается";
        case UsbChargeState::Complete:return "Заряд завершён";
        case UsbChargeState::Paused:return "Заряд приостановлен";
        case UsbChargeState::Fault:return "Ошибка зарядки";
        case UsbChargeState::TimedOut:return "Предел времени заряда";
        case UsbChargeState::RechargeHold:return "Заряд заблокирован";
    }
    return "Нет данных";
}
const char* charge_block_reason_text(ChargeBlockReason reason) {
    using B=ChargeBlockReason;
    switch(reason) {
        case B::None:return "none";
        case B::HoldUnverified:return "hold_unverified";
        case B::ControllerFault:return "pmu_fault";
        case B::FaultLock:return "fault_lock";
        case B::MissingAdc:return "no_fresh_data";
        case B::Thermal:return "thermal_regulation";
        case B::NoUsb:return "no_usb";
        case B::Prerequisites:return "prerequisite_unverified";
        case B::Storage:return "storage_uncertain";
        case B::UnconfirmedCycle:return "unconfirmed_cycle";
        case B::ProfileUnverified:return "profile_unverified";
        case B::PackUnverified:return "usb_pack_unverified";
        case B::CommissioningMissing:return "commissioning_missing";
        case B::FullHold:return "full_hold";
        case B::Qualifying:return "qualifying";
        case B::WorkPause:return "work_pause";
        case B::Paused:return "paused";
        case B::Timeout:return "timeout";
    }
    return "unknown";
}
const char* charge_end_cause_text(ChargeEndCause cause) {
    switch(cause) {
        case ChargeEndCause::Completed:return "completed";
        case ChargeEndCause::UserStop:return "user_stop";
        case ChargeEndCause::Timeout:return "timeout";
        case ChargeEndCause::IoError:return "i2c_or_readback";
        case ChargeEndCause::ConfigChanged:return "config_changed";
        case ChargeEndCause::UsbLost:return "usb_lost";
        case ChargeEndCause::ControllerFault:return "controller_fault";
        case ChargeEndCause::ThermalRegulation:return "thermal_regulation";
        case ChargeEndCause::VoltageCeiling:return "bat_adc_ceiling";
        case ChargeEndCause::StaleAdc:return "stale_adc";
        case ChargeEndCause::AdcTimeout:return "invalid_adc";
        default:return "unspecified";
    }
}
const char* charge_test_result_text(ChargeTestResult result) {
    switch(result) {
        case ChargeTestResult::None:return "Испытание не запущено";
        case ChargeTestResult::Running:return "Пробная зарядка";
        case ChargeTestResult::UserStopped:return "Остановлено";
        case ChargeTestResult::Completed:return "Контроллер завершил заряд";
        case ChargeTestResult::Expired:return "Время проверки истекло";
        case ChargeTestResult::Prerequisite:return "Условия не выполнены";
        case ChargeTestResult::IoError:return "Ошибка связи с PMU";
        case ChargeTestResult::ConfigChanged:return "Настройки изменились";
        case ChargeTestResult::UsbLost:return "USB отключён";
        case ChargeTestResult::Fault:return "Ошибка зарядника";
        case ChargeTestResult::Stale:return "Измерения устарели";
        case ChargeTestResult::AdcTimeout:return "Ошибка измерения";
    }
    return "Нет данных";
}
const char* power_charge_text(ChargeState charge) {
    switch(charge) {
        case ChargeState::Held:return "Заряд приостановлен";
        case ChargeState::Idle:return "Заряд не идёт";
        case ChargeState::Precharge:return "Предварительный заряд";
        case ChargeState::Charging:return "Заряжается";
        case ChargeState::Complete:return "Контроллер: завершён";
        case ChargeState::Fault:return "Ошибка зарядника";
        default:return "Заряд: нет данных";
    }
}
}
