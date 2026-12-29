#pragma once
#include "mylo/power.hpp"

namespace mylo {
// A voltage advisory, not state of charge or a cell-protection threshold.
class BatteryMonitor {
public:
    void update(const PowerStatus& status,std::uint32_t now,std::uint32_t max_gap_ms=3000);
    BatteryWarning warning() const { return warning_; }
    bool estimate_valid() const { return estimate_valid_; }
    std::uint8_t estimated_percent() const { return percentage_; }
private:
    BatteryWarning warning_=BatteryWarning::Unknown;
    bool seen_=false,pending_=false;
    std::uint32_t last_seen_=0,pending_since_=0;
    bool estimate_valid_=false,percent_pending_=false;
    std::uint8_t percentage_=0,candidate_=0;
    std::uint32_t candidate_since_=0;
};
}
