#include "mylo/battery_monitor.hpp"

namespace mylo {
void BatteryMonitor::update(const PowerStatus& status,std::uint32_t now) {
    const bool valid=status.available && status.adc_valid && !status.control_error &&
        status.source==PowerSource::Battery && status.voltage_is_battery &&
        status.battery_voltage_valid && status.charge!=ChargeState::Fault &&
        !(status.faults_valid && status.fault_current);
    if(!valid) {warning_=BatteryWarning::Unknown;seen_=pending_=false;return;}
    if(!seen_ || std::uint32_t(now-last_seen_)>3000) {
        warning_=BatteryWarning::None;pending_=false;
    }
    seen_=true;last_seen_=now;
    const bool low=warning_==BatteryWarning::Low;
    const bool transition=low?status.bat_mv>=3650:status.bat_mv<=3500;
    if(!transition) {pending_=false;return;}
    if(!pending_) {pending_=true;pending_since_=now;}
    if(std::uint32_t(now-pending_since_)>=(low?5000u:10000u)) {
        warning_=low?BatteryWarning::None:BatteryWarning::Low;pending_=false;
    }
}
}
