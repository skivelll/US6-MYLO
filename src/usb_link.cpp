#include "mylo/usb_link.hpp"
namespace mylo {
UsbLinkAction UsbLinkPolicy::tick(std::uint32_t now,bool known,bool power,bool mounted) {
    if(!known) {
        power_valid_=false;attach_wait_=false;missing_=false;return UsbLinkAction::None;
    }
    if(!initialized_) {
        initialized_=power_valid_=true;last_power_=power;return_armed_=!power;
        missing_=power&&!mounted;
        power_since_=attached_since_=now;return UsbLinkAction::None;
    }
    if(!power_valid_ || last_power_!=power) {
        power_valid_=true;last_power_=power;power_since_=now;
        if(power && attached_ && !return_armed_) attached_since_=now;
    }
    if(!power) {
        // No TinyUSB calls on battery: only remember a physical return edge.
        attach_wait_=false;missing_=false;
        if(std::uint32_t(now-power_since_)>=100) {return_armed_=true;attempts_=0;}
        return UsbLinkAction::None;
    }
    if(!attached_) {
        if(!attach_wait_) {attach_wait_=true;attach_since_=now;}
        if(std::uint32_t(now-attach_since_)>=200) {
            attached_=true;attach_wait_=return_armed_=false;attached_since_=now;missing_=true;
            return UsbLinkAction::Attach;
        }
        return UsbLinkAction::None;
    }
    // A transient bus reset after hours of uptime must not trigger an
    // immediate software disconnect while the host is enumerating again.
    if(mounted)missing_=false;
    else if(!missing_){missing_=true;attached_since_=now;}
    const bool returned=return_armed_ && std::uint32_t(now-power_since_)>=200;
    const bool retry=!return_armed_ && !mounted && attempts_<2 && std::uint32_t(now-attached_since_)>=4000;
    if(returned || retry) {
        if(retry) ++attempts_;
        attached_=return_armed_=false;attach_wait_=true;attach_since_=now;
        return UsbLinkAction::Detach;
    }
    return UsbLinkAction::None;
}
}
