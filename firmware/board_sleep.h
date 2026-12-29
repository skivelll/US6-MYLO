#pragma once
#include "mylo/power_snapshot.hpp"
#include <cstdint>
#include <cstddef>
namespace mylo::board {
enum class SleepAbort:std::uint32_t {None,CameraDeinit,PinHold,WakeButtonHeld,PowerChanged};
struct SleepDiagnostics { bool valid=false; std::uint32_t probes=0,no_usb_sleep=0,usb=0,errors=0,last_exit=0; };
struct SleepWake {
    bool boot_wakeup=false,foto_wakeup=false,button_wakeup=false;
    bool timer_wakeup=false,clock_valid=false,date_needs_setting=false;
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
bool sleep_power_trace_has_timer_sample();
void sleep_power_trace_finish(std::uint32_t boot,const powertrace::Snapshot& passive,const powertrace::Snapshot& initialized);
void sleep_power_trace_log();
#if MYLO_SLEEP_R9_TRACE
void sleep_trace_after_power(bool dark);
void sleep_trace_display(const char* reason,bool touch);
void sleep_trace_print();
#if MYLO_DIAGNOSTICS && MYLO_SLEEP_R9_WIFI_EXPORT
std::size_t sleep_trace_text(char* out,std::size_t capacity);
#endif
#endif
// No peripheral teardown until this returns true; BOOT and FOTO must be released.
// Enables both EXT1 active-low buttons and the unchanged 10s USB probe timer.
bool sleep_arm_boot();
void sleep_cancel_boot();
// Returns an abort reason only if sleep cannot enter; caller restores/restarts.
SleepAbort sleep_enter(bool clock_valid,bool date_needs_setting);
void sleep_note_abort(SleepAbort reason);
}
