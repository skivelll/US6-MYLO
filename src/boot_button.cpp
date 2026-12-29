#include "mylo/boot_button.hpp"
namespace mylo {
void BootButton::begin(std::uint32_t now,bool down,bool consume_wake) {
    initialized_=true;raw_=down;stable_=startup_=down||consume_wake;
    gesture_=unsafe_=ready_=rejected_=false;
    raw_since_=pressed_since_=now;
}
BootButtonEvent BootButton::tick(std::uint32_t now,bool down,bool allowed) {
    if(!initialized_) {begin(now,down);return BootButtonEvent::None;}
    if(raw_!=down) {raw_=down;raw_since_=now;}
    // Once a held gesture encounters an unsafe operation, later idle time
    // cannot silently turn that same gesture into a request to sleep.
    if(gesture_&&!allowed) unsafe_=true;
    if(stable_!=raw_ && std::uint32_t(now-raw_since_)>=35) {
        stable_=raw_;
        if(startup_) {
            if(!stable_) startup_=false;
            return BootButtonEvent::None;
        }
        if(stable_) {
            gesture_=true;unsafe_=!allowed;ready_=rejected_=false;pressed_since_=now;
            return BootButtonEvent::Pressed;
        }
        const bool sleep=gesture_&&ready_&&!unsafe_&&allowed;
        const bool reject=gesture_&&ready_&&unsafe_&&!rejected_;
        gesture_=unsafe_=ready_=rejected_=false;
        if(sleep) return BootButtonEvent::SleepRequested;
        if(reject) return BootButtonEvent::Rejected;
        return BootButtonEvent::Released;
    }
    if(startup_ || !gesture_ || !stable_) return BootButtonEvent::None;
    // Stop the duration at the physical release edge. Its following debounce
    // interval must not promote a 1999ms hold to a qualifying 2s gesture.
    const auto held=std::uint32_t((raw_?now:raw_since_)-pressed_since_);
    if(held<2000) return BootButtonEvent::None;
    if(unsafe_) {
        ready_=false;
        if(!rejected_) {rejected_=true;return BootButtonEvent::Rejected;}
    } else if(!ready_&&!rejected_) {
        ready_=true;return BootButtonEvent::HoldReady;
    }
    return BootButtonEvent::None;
}
}
