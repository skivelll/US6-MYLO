#include "mylo/usb_link.hpp"
namespace mylo {
const char* usb_link_reason_text(UsbLinkReason reason) {
    switch(reason) {
        case UsbLinkReason::PowerReturn:return "confirmed_unmounted_power_return";
        case UsbLinkReason::UnmountedTimeout:return "continuous_unmounted_timeout";
        case UsbLinkReason::AttachAfterDetach:return "attach_after_policy_detach";
        default:return "none";
    }
}
UsbLinkAction UsbLinkPolicy::tick(std::uint32_t now,bool known,bool power,bool mounted,bool active) {
    reason_=UsbLinkReason::None;
    // A current mount vetoes software detach, without treating it as proof of
    // battery or VBUS safety. Recovery still requires known external power.
    if(attached_&&mounted) {
        missing_=absence_=return_armed_=false;
    }
    if(!known) {
        power_valid_=false;attach_wait_=false;missing_=absence_=false;
        return UsbLinkAction::None;
    }
    if(!initialized_||!power_valid_||last_power_!=power) {
        initialized_=power_valid_=true;last_power_=power;power_since_=now;
    }
    if(!power) {
        // No TinyUSB operations on battery. Only a continuous unmounted
        // absence can arm a new return; a mounted PMU dip is contradictory.
        attach_wait_=false;missing_=false;
        if(mounted){absence_=false;return_armed_=false;return UsbLinkAction::None;}
        if(!absence_){absence_=true;absence_since_=now;}
        if(std::uint32_t(now-absence_since_)>=100 && !return_armed_){
            return_armed_=true;attempts_=0;
        }
        return UsbLinkAction::None;
    }
    absence_=false;
    if(!attached_) {
        if(!attach_wait_) {attach_wait_=true;attach_since_=now;}
        if(std::uint32_t(now-attach_since_)>=200) {
            attached_=true;attach_wait_=return_armed_=false;attached_since_=now;missing_=true;
            reason_=UsbLinkReason::AttachAfterDetach;
            return UsbLinkAction::Attach;
        }
        return UsbLinkAction::None;
    }
    if(mounted)return UsbLinkAction::None;
    if(active) {
        // Abort/expiry remains the PC transport's responsibility. Start
        // recovery timing only after the unfinished exchange is released.
        missing_=false;power_since_=now;
        return UsbLinkAction::None;
    }
    if(!missing_){missing_=true;attached_since_=now;}
    const bool returned=return_armed_ && std::uint32_t(now-power_since_)>=200;
    const bool retry=!return_armed_ && attempts_<2 && std::uint32_t(now-attached_since_)>=4000;
    if(returned || retry) {
        if(retry) ++attempts_;
        attached_=return_armed_=false;attach_wait_=true;attach_since_=now;
        reason_=returned?UsbLinkReason::PowerReturn:UsbLinkReason::UnmountedTimeout;
        return UsbLinkAction::Detach;
    }
    return UsbLinkAction::None;
}
}
