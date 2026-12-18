# Viewfinder battery status Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Keep an approximate battery percentage visible in the viewfinder on battery and USB, show a persistent separate USB badge while USB is detected, and stop charging when SY6970 reports charge completion.

**Architecture:** Extend the existing `BatteryMonitor` to estimate from valid BAT-node voltage on either source, preserving battery-only low-voltage warnings. Replace the single viewfinder power chip with a percentage chip and an independent USB chip. Use SY6970 `CHRG_STAT=11` as the charge-completion signal, verify charging is disabled, and preserve the completed state for the current USB connection; the percentage does not control charging.

**Tech Stack:** C++17, LVGL, project host-test runner, PlatformIO firmware build.

**Spec:** `docs/superpowers/specs/2026-12-17-viewfinder-battery-status-design.md`

## Global Constraints

- Treat the percentage as approximate and retain the `~` prefix.
- Do not change charging current/voltage settings or voltage thresholds.
- Use SY6970 `CHRG_STAT=11`, never the estimated percentage, to determine charge completion.
- On controller completion, disable charging with `CHG_CONFIG=0`, verify the stop, and do not automatically restart on the same USB connection.
- Display `--%` when measurement is unavailable, stale, or invalid.
- Keep the USB badge visible whenever USB is detected, regardless of charging state or viewfinder panel timeout.
- Keep all viewfinder elements within 240×240; the completion message uses a wider left chip so it remains beside the separate USB chip.

## Review Focus

- USB BAT-node reading is not cell voltage: the UI and comments must continue to characterize the estimate as approximate.
- USB disconnected and ADC stale: clear the USB badge and invalidate the displayed percentage rather than retaining stale telemetry.
- Current fault or control error: do not show a seemingly valid percentage; retain a visible warning and USB context when USB remains detected.
- USB-only ADC values must not trigger the battery-only low-voltage warning.
- Percentage and USB chip must fit together at 100%, without overlap, on 240 px width.
- Controller completion must stop and latch charging even if the estimated percentage is below 100%; failed CHG-off verification must remain a control error.

---

### Task 1: Estimate from valid BAT-node samples

**Files:**
- Modify: `src/battery_monitor.cpp`
- Test: `tests/battery_monitor_tests.cpp`

**Interfaces:**
- Preserve `BatteryMonitor::update(const PowerStatus&, std::uint32_t)`, `warning()`, `estimate_valid()`, and `estimated_percent()`.
- A valid estimate accepts a fresh valid battery-voltage sample from `PowerSource::Battery` or `PowerSource::Usb`; low-voltage warning qualification remains battery-only.

- [x] Add a test feeding a USB status with fresh, valid BAT voltage through `BatteryMonitor`; verify an estimate is produced and changes after the existing stable-candidate interval.
- [x] Run `python tools/run.py test battery_monitor`; confirmed the new USB-estimate test failed before implementation.
- [x] Update estimate validity in `src/battery_monitor.cpp` to accept USB BAT-node samples while leaving warning qualification restricted to battery source.
- [x] Re-run `python tools/run.py test battery_monitor`; all checks pass, including stale/fault invalidation and battery warning tests.

### Task 2: Stop and latch charging on SY6970 completion

**Files:**
- Inspect/modify: `src/power_control.cpp`
- Inspect/modify: `src/usb_charging.cpp`
- Test: `tests/charge_test_tests.cpp`
- Test: `tests/usb_charging_tests.cpp`

**Interfaces:**
- SY6970 register `0x0b` bits 4:3 equal to `11` report completion and map to `ChargeTestResult::Completed`.
- `PowerControl::finish_trial(Completed, now)` must turn off `CHG_CONFIG`, read it back, and set a verified hold only when the stop is confirmed.
- `UsbCharging` must expose `UsbChargeState::Complete` after verified completion and prevent automatic retry until a confirmed USB disconnect. A later read/control failure may expose `Fault` while retaining the restart block.

- [x] Extend `charge_trial_completion_manual_stop_and_reboot_return_to_hold` to assert that controller completion leaves `CHG_CONFIG=0` and `hold_verified()` true.
- [x] Extend `completion_is_latched_and_unknown_data_does_not_rearm` to assert completion remains latched with unknown/read-failed data and does not enable charging again on the same USB connection; retain the confirmed disconnect/reconnect case as the only fresh automatic cycle.
- [x] Verify that a failed CHG-off write/readback is reported as a control error and is not presented as a verified successful stop, using the existing stop-failure test or a focused assertion if needed.
- [x] Run `python tools/run.py test charge_test` and `python tools/run.py test usb_charging`; completion/hold/latch and existing fault, timeout, and reconnect checks pass. Production behavior already met the requirements.

### Task 3: Persistent percentage and USB viewfinder chips

**Files:**
- Modify: `include/mylo/device_ui.hpp`
- Modify: `ui/device_ui.cpp`
- Test: `simulator/main.cpp`

**Interfaces:**
- Add a separate viewfinder control ID `power_usb_badge` alongside `power_header` for the estimate. Existing callers/tests continue to address `power_header` as the percentage chip.
- USB badge text is `USB` when `PowerSource::Usb` is detected; otherwise the badge is hidden. Warning/error state may change its color but does not suppress the USB label while USB remains detected.

- [x] Extend simulator assertions to require `~55%` with a battery source, `~55%` and `USB` with a USB source and valid estimate, and `--%` with unavailable/stale telemetry.
- [x] Verify the USB badge remains visible after the viewfinder panel timeout, during charging and paused USB states, and is hidden after USB removal.
- [x] Verify 100% percentage and USB chips fit within 240 px without overlap.
- [x] Run `python tools/build_ui.py --ui-only`; new assertions exposed stale simulator expectations for the former combined chip; updated them to the new separate indicator behavior.
- [x] Implement two compact chips at the top-left. Keep the percentage chip continuously visible, display `--%` unless a fresh valid estimate exists and there is no fault/control error, and keep USB badge visible whenever source is USB.
- [x] Re-run `python tools/build_ui.py --ui-only`; all UI assertions and bounds checks pass.
- [x] Replace the percentage chip with `Аккумулятор заряжен` during verified USB controller completion; retain the separate USB chip and restore the percentage after USB removal.

### Task 4: Full verification

**Files:**
- No additional files expected.

- [x] Run `python tools/run.py test`; all host suites pass.
- [x] Run `python tools/build_ui.py`; full simulator/UI self-test passes.
- [x] Run `python tools/bootstrap_firmware.py -e mylo`; firmware compilation succeeds.
- [x] Run `git diff --check`; no whitespace errors. Git only reports the repository's LF-to-CRLF normalization warnings.
