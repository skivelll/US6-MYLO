# Native USB reconnect experiment

**Goal:** Restore USB after a battery-powered unplug/replug without restarting
the MCU, then establish continuity using boot_id and uptime.

**Evidence:** Installed image896f9ccc...; baselineboot_idf5511f7b. User saw
3.94V battery operation and responsive UI after USB return. Serial did not
recover: Windows port setup error995, then unknownUSB descriptor failure/code43.
Safe115200 CDC reopen attempts did not obtain a runtime reply. No reset was
requested. The no-reboot test remains inconclusive. User reports the same PC
also needed RST after reconnecting another ESP device; this does not establish
a specific host or firmware root cause.

**V1 outcome:** Detach while USB was absent did not pass acceptance. User
reported loss of battery operation; post-return boot changed44e505f7→0ab48e81,
reset_reason1. Rollback896f9ccc... restored responsive battery operation.
Direct cause is not established: pinned tud_disconnect only sets USB_DCTL
soft-disconnect and does not call PMU or MCU reset.

**V2 hypothesis and approach:** No mutating USB actions while on battery or
with unknown source. After known power loss and200ms stable USB return,
Detach, then Attach after200ms. Bounded retry only while powered/unmounted.
Diagnostics producers enqueue into4096bytes; sole CDC consumer drains bounded
chunks outside locks and is paused on battery/during logical detach. Preserve
MCU/app state, charge hold, clocks and storage ownership. This is a testable
workaround, not a proven diagnosis of code43; USB MSC with actual SD is excluded.

**Files:** include/mylo/usb_link.hpp, src/usb_link.cpp, tests/usb_link_tests.cpp
(portable policy); firmware/board_usb.h/.cpp (TinyUSB adapter); firmware/main.cpp
(tick/status); include/mylo/diagnostic_buffer.hpp and
firmware/board_diagnostics.h/.cpp (bounded diagnostics); tools/run.py and
platformio.ini (build integration).

1. [x] Implement/test loss, return, unknown telemetry, healthy mounted device,
   bounded retry, cancellation and millis wrap.
2. [x] Build both targets and preserve exact experiment image/hash.
3. [x] Restore access with one user RST, load V2, confirm runtime.
4. [ ] Repeat unplug/replug one action at a time; compare boot_id and uptime.
5. [x] Record success or failure honestly; do not replace the test with an
   automatic MCU restart. Do not change charger settings to repair USB.

V2 installed: SHA256c44a1b0c..., runtimeboot3d86de53, uptime29414ms,
hold1/freshADC/mounted1, detach0/attach0/log_dropped0. User confirmed responsive
battery UI, but the log recorded a new boot1167e82d with reset_reason9/BROWNOUT.
No-reset acceptance failed; cause is unknown. USB and battery were physically
disconnected, switchOFF confirmed. On2026-12-10 the user deferred root-cause
investigation until recurrence. No further cable-cycle, photo or measurement
is requested now; brownout detection and charge hold remain unchanged.
