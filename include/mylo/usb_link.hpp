#pragma once
#include <cstdint>
namespace mylo {
enum class UsbLinkAction { None, Detach, Attach };
enum class UsbLinkReason { None, PowerReturn, UnmountedTimeout, AttachAfterDetach };
const char* usb_link_reason_text(UsbLinkReason reason);
// V3: separate the PMU observation from the host's mount state. Never
// detach a mounted link, or one with an unfinished application exchange.
class UsbLinkPolicy {
public:
    UsbLinkAction tick(std::uint32_t now,bool power_known,bool usb_power,bool mounted,bool active=false);
    UsbLinkReason reason() const {return reason_;}
    bool attached() const {return attached_;}
    unsigned attempts() const {return attempts_;}
private:
    bool initialized_=false,attached_=true,power_valid_=false,last_power_=false,attach_wait_=false,return_armed_=false;
    unsigned attempts_=0;
    bool missing_=false,absence_=false;
    std::uint32_t power_since_=0,attached_since_=0,attach_since_=0,absence_since_=0;
    UsbLinkReason reason_=UsbLinkReason::None;
};
}
