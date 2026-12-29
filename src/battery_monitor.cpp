#include "mylo/battery_monitor.hpp"
#include <algorithm>

namespace mylo {
namespace {
std::uint8_t voltage_percentage(std::uint16_t mv) {
    // LilyGO Dashcam d2d6d361: 3300..4200 mV, rounded to nearest percent.
    if(mv<=3300)return 0;
    if(mv>=4200)return 100;
    return static_cast<std::uint8_t>((mv-3300+4)/9);
}
}
void BatteryMonitor::update(const PowerStatus& status,std::uint32_t now,std::uint32_t max_gap_ms) {
    const bool source_valid=(status.source==PowerSource::Battery&&status.voltage_is_battery)||
        status.source==PowerSource::Usb;
    const bool valid=status.available && status.adc_valid && !status.control_error && source_valid &&
        status.battery_voltage_valid && status.bat_mv>=2500 && status.charge!=ChargeState::Fault &&
        !(status.faults_valid && status.fault_current);
    if(!valid) {
        warning_=BatteryWarning::Unknown;seen_=pending_=false;
        estimate_valid_=percent_pending_=false;percentage_=candidate_=0;return;
    }
    const auto target=voltage_percentage(status.bat_mv);
    if(!seen_ || std::uint32_t(now-last_seen_)>max_gap_ms) {
        warning_=BatteryWarning::None;pending_=false;
        percentage_=target;estimate_valid_=true;percent_pending_=false;
    } else if(target==percentage_) {
        percent_pending_=false;
    } else {
        if(!percent_pending_ || (candidate_>percentage_)!=(target>percentage_)) {
            candidate_=target;candidate_since_=now;percent_pending_=true;
        } else {
            // Adjacent bins on the same side must not restart the timer
            // forever. Commit only the step closest to the displayed value
            // that the entire window supports (min rising, max falling).
            candidate_=target>percentage_?std::min(candidate_,target):std::max(candidate_,target);
        }
        if(std::uint32_t(now-candidate_since_)>=10000) {
            percentage_=candidate_;percent_pending_=false;
        }
    }
    seen_=true;last_seen_=now;
    if(status.source!=PowerSource::Battery) {warning_=BatteryWarning::Unknown;pending_=false;return;}
    const bool low=warning_==BatteryWarning::Low;
    const bool transition=low?status.bat_mv>=3650:status.bat_mv<=3500;
    if(!transition) {pending_=false;return;}
    if(!pending_) {pending_=true;pending_since_=now;}
    if(std::uint32_t(now-pending_since_)>=(low?5000u:10000u)) {
        warning_=low?BatteryWarning::None:BatteryWarning::Low;pending_=false;
    }
}
}
