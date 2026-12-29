#pragma once
#include "mylo/ui_screen.hpp"
#include <string_view>

namespace mylo::idle {
inline const char* wake_reason(bool safety,bool input){
    return safety?"power_error":input?"idle_policy_input":nullptr;
}
// Owns one UI screen across a dark interval. Safety wakes deliberately discard
// the saved screen and keep the charge/fault view visible.
// Stores and returns the production screen enum directly.
class WakeUiState {
    UiScreen saved_=UiScreen::Viewfinder;
    bool pending_=false;
public:
    void begin(UiScreen screen){saved_=screen;pending_=true;}
    UiScreen wake(const char* reason){
        const std::string_view cause=reason?reason:"";
        const bool safety=cause=="power_error" || cause=="source_unverified" ||
            cause=="battery_sleep_rejected";
        const UiScreen result=safety?UiScreen::Charge:(pending_?saved_:UiScreen::Viewfinder);
        pending_=false;
        return result;
    }
    bool pending() const{return pending_;}
};
}
