#pragma once
#include <cstdint>

namespace mylo {
enum class ShutterButtonEvent { None, WakeDisplay, Capture, Released };

// Input only: the app decides how to wake the display or request a capture.
class ShutterButton {
public:
    void begin(std::uint32_t now,bool down,bool consume_wake) {
        raw_=down;stable_=ignore_=down||consume_wake;
        since_=now;dark_press_=false;
    }

    ShutterButtonEvent tick(std::uint32_t now,bool down,bool dark) {
        if(raw_!=down) {
            // Preserve a dark origin across a short false-release bounce.
            if(down&&!stable_)dark_press_=dark||(dark_press_&&std::uint32_t(now-since_)<35);
            raw_=down;since_=now;
        }
        if(raw_==stable_||std::uint32_t(now-since_)<35)return ShutterButtonEvent::None;
        stable_=raw_;
        if(ignore_) {
            if(!stable_)ignore_=false;
            return ShutterButtonEvent::None;
        }
        if(!stable_) {
            dark_press_=false;
            return ShutterButtonEvent::Released;
        }
        return (dark||dark_press_)?ShutterButtonEvent::WakeDisplay:ShutterButtonEvent::Capture;
    }

    bool released() const {return !raw_&&!stable_;}

private:
    bool raw_=false,stable_=false,ignore_=false,dark_press_=false;
    std::uint32_t since_=0;
};
}
