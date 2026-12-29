#include "mylo/wake_ui_state.hpp"
#include <cassert>
using mylo::idle::wake_reason;

int main(){
    mylo::idle::WakeUiState state;
    state.begin(mylo::UiScreen::Viewfinder);
    assert(state.pending());
    assert(state.wake("idle_policy_input")==mylo::UiScreen::Viewfinder);
    assert(!state.pending());

    state.begin(mylo::UiScreen::Gallery);
    assert(state.wake("idle_policy_wake")==mylo::UiScreen::Gallery);
    state.begin(mylo::UiScreen::Settings);
    assert(state.wake("idle_policy_wake")==mylo::UiScreen::Settings);
    assert(state.wake("idle_policy_wake")==mylo::UiScreen::Viewfinder);

    state.begin(mylo::UiScreen::Viewfinder);
    assert(state.wake("power_error")==mylo::UiScreen::Charge);
    assert(!state.pending());
    state.begin(mylo::UiScreen::Gallery);
    assert(state.wake("source_unverified")==mylo::UiScreen::Charge);
    state.begin(mylo::UiScreen::Settings);
    assert(state.wake("battery_sleep_rejected")==mylo::UiScreen::Charge);

    state.begin(mylo::UiScreen::Viewfinder);
    assert(state.wake("boot_press")==mylo::UiScreen::Viewfinder);
    state.begin(mylo::UiScreen::Gallery);
    assert(state.wake("battery_warning")==mylo::UiScreen::Gallery);
    state.begin(mylo::UiScreen::Gallery);
    assert(state.wake("idle_policy")==mylo::UiScreen::Gallery);
    state.begin(mylo::UiScreen::Gallery);
    assert(state.wake(nullptr)==mylo::UiScreen::Gallery);

    assert(std::string_view(wake_reason(true,true))=="power_error");
    assert(std::string_view(wake_reason(false,true))=="idle_policy_input");
    assert(wake_reason(false,false)==nullptr);
}
