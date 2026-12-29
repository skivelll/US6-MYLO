#pragma once
#include "mylo/power.hpp"
#include "mylo/power_snapshot.hpp"
namespace mylo::board {
void power_begin();
void power_awake_runtime_ready();
void power_tick();
PowerStatus power_status();
void power_log_status();
// Re-read identity and charge-hold bits immediately before sleeping. No writes.
bool power_verify_sleep_hold(powertrace::Snapshot* snapshot=nullptr);
bool power_start_charge_test();
bool power_stop_charge_test();
bool power_charge_test_active();
bool power_pause_usb_charge();
bool power_resume_usb_charge();
bool power_begin_work();
void power_end_work();
}
