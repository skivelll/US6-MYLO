#pragma once
#include "mylo/power.hpp"

namespace mylo {
// A voltage advisory, not state of charge or a cell-protection threshold.
class BatteryMonitor {
public:
    void update(const PowerStatus& status,std::uint32_t now);
    BatteryWarning warning() const { return warning_; }
private:
    BatteryWarning warning_=BatteryWarning::Unknown;
    bool seen_=false,pending_=false;
    std::uint32_t last_seen_=0,pending_since_=0;
};
}
