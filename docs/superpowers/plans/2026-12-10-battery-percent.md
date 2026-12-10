# Approximate battery percentage implementation plan

> **For agentic workers:** Implement task-by-task, then independently review.

**Goal:** Display an honest approximate percentage without new physical tests.
**Architecture:** Extend the portable BatteryMonitor, decorate board status and
reuse that result in the shared LVGL UI and explicit synthetic power demo.
**Tech Stack:** C++17, LVGL8.3.11, SDL2, Arduino ESP32 2.0.14.
**Spec:** docs/superpowers/specs/2026-12-10-battery-percent-design.md

## Global constraints
- Estimate only, not cell calibration, charge completion or time remaining.
- No charger changes, USB/brownout test or automatic shutdown.
- Round to5%; directional stability10s; reset after polling gap >3000ms.
- Only fresh valid battery-only readings; no remembered percentage under USB.

## Review focus
- Endpoints and interpolation must be monotonic and bounded.
- Refresh frequency, rebounds and millis wrap cannot bypass debounce.
- USB, faults and stale data clear both visible estimate and pending candidate.
- Generic OCV must be clearly identified as approximate, including at100%.
- Header/page text must fit240x240 and retain fault/capture status priority.

## Task 1: Portable estimate and board integration
- [x] Add a failing test for initialization of generic curve at3840mV =>55%.
- [x] Add PowerStatus fields and monitor estimate accessors/transition state.
- [x] Verify interpolation, bounds, monotonicity, stability, invalid/source,
  polling gap and wrap through public monitor API.
- [x] Decorate board status and add estimate diagnostics, no PMU writes.

## Task 2: Shared UI and simulator
- [x] Add `~NN%` header/page display with explicit approximate-voltage note.
- [x] Feed monitor estimate to synthetic demo; test stale/fault/USB cleanup,
  existing status priority and boundary100% width; save actual UI snapshots.

## Task 3: Verify and save
- [x] Run host suite, full simulator/UI self-tests and both firmware targets.
- [x] Independent review and visual inspection; correct material issues.
- [x] Record user's meter comparison without treating it as calibration.
- [x] Save exact images and prepared_main hash; installed image unchanged.
- [x] Commit the checked code and report the next physical step.

Review ruling: exact-candidate debounce could freeze a high old percentage
indefinitely when low readings alternate adjacent bins. Changed the design to
directional windows with a conservative candidate closest to the displayed
value. Regression `battery_percentage_adjacent_bin_jitter_cannot_freeze_high_estimate`
failed before the fix and passed after; opposite-direction cancellation and
wrap tests also passed. Final full suite110 tests, LVGL self-test and both PIO
targets passed. No charger/profile changes or new physical tests.
