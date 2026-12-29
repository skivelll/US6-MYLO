#pragma once
#include <cstdint>
namespace mylo {
enum class UsbLinkAction { None, Detach, Attach };
// V1 failed hardware acceptance; direct power causality was not proven.
// V2 isolates USB recovery to known external power, never restarting the MCU.
class UsbLinkPolicy {
public:
    UsbLinkAction tick(std::uint32_t now,bool power_known,bool usb_power,bool mounted);
    bool attached() const {return attached_;}
    unsigned attempts() const {return attempts_;}
private:
    bool initialized_=false,attached_=true,power_valid_=false,last_power_=false,attach_wait_=false,return_armed_=false;
    unsigned attempts_=0;
    bool missing_=false;
    std::uint32_t power_since_=0,attached_since_=0,attach_since_=0;
};
}
