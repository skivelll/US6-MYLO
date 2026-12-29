#pragma once
#include <cstdint>
namespace mylo::board {
enum class SleepAbort:std::uint32_t {None,CameraDeinit,PinHold};
struct SleepDiagnostics { bool valid=false; std::uint32_t probes=0,no_usb_sleep=0,usb=0,errors=0,last_exit=0; };
struct SleepWake {
    bool boot_wakeup=false,timer_wakeup=false,clock_valid=false,date_needs_setting=false;
    std::uint32_t sequence=0,reset_reason=0,wakeup_cause=0;
    SleepAbort abort_reason=SleepAbort::None;
};
// Call first in setup, before sleep_restore/peripheral initialization. A valid
// timer wake checks USB using bounded read-only I2C with output holds intact.
// Confirmed absence and CHG0/WD0 return directly to deep sleep (never returns).
// true means confirmed USB timer wake; false means continue normal setup visibly.
// Arduino core may already have initialized its built-in USB before setup.
bool sleep_probe_usb();
// First hardware step in setup: restore safe outputs BEFORE releasing holds.
SleepWake sleep_restore();
SleepDiagnostics sleep_diagnostics();
// No peripheral teardown until this returns true; GPIO0 must be released.
// Enables BOOT EXT0 and a10s USB probe timer; total standby current unmeasured.
bool sleep_arm_boot();
void sleep_cancel_boot();
// Caller has quiesced peripherals. True never returns (deep sleep); false
// means pin holding failed, and caller must restore or restart the app.
bool sleep_enter(bool clock_valid,bool date_needs_setting);
void sleep_note_abort(SleepAbort reason);
}
