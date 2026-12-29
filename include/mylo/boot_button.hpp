#pragma once
#include <cstdint>
namespace mylo {
enum class BootButtonEvent { None, Pressed, Released, HoldReady, SleepRequested, Rejected };
// Debounced BOOT gesture only: no GPIO, capture, PMU or sleep side effects.
class BootButton {
public:
    void begin(std::uint32_t now,bool down,bool consume_wake=false);
    BootButtonEvent tick(std::uint32_t now,bool down,bool allowed);
    bool down() const {return stable_;}
    bool released() const {return initialized_&&!raw_&&!stable_;}
    bool hold_ready() const {return ready_;}
private:
    bool initialized_=false,raw_=false,stable_=false,startup_=false;
    bool gesture_=false,unsafe_=false,ready_=false,rejected_=false;
    std::uint32_t raw_since_=0,pressed_since_=0;
};
}
