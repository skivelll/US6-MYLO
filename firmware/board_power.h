#pragma once
#include "mylo/power.hpp"
namespace mylo::board {
void power_begin();
void power_tick();
PowerStatus power_status();
void power_log_status();
// Re-read identity and charge-hold bits immediately before sleeping. No writes.
bool power_verify_sleep_hold();
bool power_start_charge_test();
bool power_stop_charge_test();
bool power_charge_test_active();
}
