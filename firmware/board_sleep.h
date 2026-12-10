#pragma once
#include <cstdint>
namespace mylo::board {
enum class SleepAbort:std::uint32_t {None,CameraDeinit,PinHold};
struct SleepWake {
    bool boot_wakeup=false,clock_valid=false,date_needs_setting=false;
    std::uint32_t sequence=0,reset_reason=0,wakeup_cause=0;
    SleepAbort abort_reason=SleepAbort::None;
};
// First hardware step in setup: restore safe outputs BEFORE releasing holds.
SleepWake sleep_restore();
// No peripheral teardown until this returns true; GPIO0 must be released.
bool sleep_arm_boot();
void sleep_cancel_boot();
// Caller has quiesced peripherals. True never returns (deep sleep); false
// means pin holding failed, and caller must restore or restart the app.
bool sleep_enter(bool clock_valid,bool date_needs_setting);
void sleep_note_abort(SleepAbort reason);
}
