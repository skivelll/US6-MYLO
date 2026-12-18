#pragma once
#include "mylo/power.hpp"

namespace mylo {
class ChargeSound {
    bool announced_=false;
    std::uint32_t session_=0;
public:
    bool update(const PowerStatus& status) {
        if(session_!=status.usb_charge_session) {
            session_=status.usb_charge_session;
            announced_=false;
        }
        const bool complete=status.available && status.source==PowerSource::Usb &&
            status.usb_charge_automatic && status.usb_charge_state==UsbChargeState::Complete &&
            status.charge_test_result==ChargeTestResult::Completed && status.charge_inhibited &&
            !status.charging_active && !status.control_error && status.faults_valid && !status.fault_current;
        return complete&&!announced_;
    }
    void acknowledge() {announced_=true;}
};
}
