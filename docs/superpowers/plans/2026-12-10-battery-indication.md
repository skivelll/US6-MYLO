# Battery indication implementation plan

> **For agentic workers:** Execute task-by-task with portable tests and an independent final review.

**Goal:** Add honest low-voltage and charge-state indication, verified offline.
**Architecture:** Portable BatteryMonitor decorates existing PowerStatus; board,
shared LVGL UI and an explicit synthetic simulator use the same contract.
**Tech Stack:** C++17, LVGL8.3.11, SDL2, Arduino ESP32 2.0.14.
**Spec:** docs/superpowers/specs/2026-12-10-battery-indication-design.md

## Global constraints
- No hardware tests of the deferred fault, charger enable, percent or shutdown.
- Low <=3500mV/10s, recovery >=3650mV/5s, gap >3000ms resets.
- Only valid battery-only samples, never USB BAT-node or stale measurements.
- Ordinary simulator must not fabricate power readings.

## Review focus
- Startup, stale telemetry and source changes cannot retain a stale warning.
- Brief dips/rebounds and polling gaps must not satisfy debounce windows.
- Millisecond wrap must preserve timing.
- Fault/control-error messages outrank routine charge-hold copy.
- UI warning must fit 240x240 and avoid navigation/capture status.

## Task 1: Portable monitor and board integration
- [x] Add `BatteryWarning` to power.hpp and `battery_warning` to PowerStatus.
- [x] Create include/mylo/battery_monitor.hpp, src/battery_monitor.cpp and
  tests/battery_monitor_tests.cpp. Public `void update(const PowerStatus&,
  uint32_t)` and `BatteryWarning warning() const`.
- [x] Verify a sustained-low test fails before implementation; add boundary,
  recovery, invalid/source-change, gap and wrap coverage through that interface.
- [x] Integrate firmware/board_power.cpp; append warning state in diagnostics.
- [x] Add sources to tools/run.py and platformio.ini.

## Task 2: Shared UI and offline demo
- [x] Update ui/device_ui.cpp for low header highlight, power-page warning,
  fault priority and verified actual-current display. No new navigation.
- [x] Extend simulator/main.cpp with --power-demo and named keyboard scenarios;
  run actual UI tests and save low/fault/charging screenshots.
- [x] Add battery_monitor source to tools/build_ui.py.

## Task 3: Verify and hand off
- [x] Run python tools/run.py all, python tools/build_ui.py and both PIO targets.
- [x] Inspect screenshots; independent code review; fix material findings.
- [x] Update POWER.md/STATUS.md and prepared_main hash, keeping installed_main
  unchanged. No new firmware uploaded while board is disconnected.

Verification: 104 host tests passed; UI build/self-tests passed; both PIO targets
SUCCESS. Eight demo snapshots rendered; low/header/charging/fault inspected.
Independent reviewer found no material defect. New image prepared, not uploaded.
