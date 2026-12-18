#pragma once
#include "mylo/power_control.hpp"
namespace mylo {
// Connection-scoped policy; invalid/unknown readings never simulate unplugging.
class UsbCharging {
public:
    explicit UsbCharging(PowerControl& control):control_(control) {}
    void begin(std::uint32_t now);
    void tick(std::uint32_t now);
    bool pause(std::uint32_t now);
    bool resume(std::uint32_t now);
    bool begin_diagnostic(std::uint32_t now);
    bool finish_diagnostic(std::uint32_t now);
    bool begin_work(std::uint32_t now);
    void end_work(std::uint32_t now);
    PowerStatus status(std::uint32_t now) const;
private:
    PowerControl& control_;
    UsbChargeState state_=UsbChargeState::Waiting;
    bool latched_=false,usb_candidate_=false,absence_candidate_=false,diagnostic_=false;
    std::uint32_t usb_since_=0,absence_since_=0;
    unsigned work_depth_=0;
    bool work_resume_=false;
    bool budget_running_=false;
    bool last_completion_automatic_=false,absence_confirmed_=false;
    std::uint32_t session_=0;
    std::uint32_t budget_started_=0;
};
}
