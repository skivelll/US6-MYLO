# Battery Percentage Display Rescaling Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Rescale only battery-powered approximate percentage so the existing 85% point maps to 100%, while USB estimates retain their current values.

**Architecture:** Keep the existing voltage curve and its stable-candidate filter. Apply a rounded 5% normalization after mapping only when `PowerSource::Battery`; leave USB estimates unchanged, and leave charger control independent of the display value.

**Tech Stack:** C++17, existing host test runner, SDL/LVGL simulator, PlatformIO firmware build.

**Spec:** `docs/superpowers/specs/2026-12-18-battery-percent-rescale-design.md`

## Global Constraints

- Battery samples use `min(100, round_to_nearest_5(old * 100 / 85))`.
- USB-powered estimates retain the existing percentage values.
- The estimate remains approximate and does not control charging or imply controller completion.
- Do not change charger settings, state transitions, or stop thresholds.

## Review Focus

- USB samples must not be rescaled; verify existing USB voltage points still return the current percentage.
- Battery samples at the anchor must clamp at 100%, including higher source percentages.
- Rescaling must remain monotonic, bounded, and in 5% steps throughout the existing voltage input domain.
- Stable-candidate debounce must continue to apply to displayed battery percentage.
- Invalid samples must continue to clear the estimate as before.

---

### Task 1: Battery estimate mapping

**Files:**
- Modify: `src/battery_monitor.cpp`
- Test: `tests/battery_monitor_tests.cpp`
- Update: `docs/POWER.md`

**Interfaces:**
- Consumes: `PowerStatus::source`, existing `voltage_percentage()` output, current `BatteryMonitor::update()` behavior.
- Produces: rescaled `BatteryMonitor::estimated_percent()` for battery samples; unchanged values for USB samples.

- [x] Add a battery-vs-USB mapping test: at an input previously yielding 80%, battery yields 95% and USB yields 80%; at a battery input yielding 85%, result is 100%.
- [x] Add exhaustive battery mapping checks for monotonicity, 0..100 bounds, 5% increments, and saturation at/above the 85% anchor; retain the USB mapping assertions unchanged.
- [x] Run `python tools/run.py test battery_monitor`; the new anchor test failed before the implementation with the old output `80` instead of `95`.
- [x] Apply the normalization only to battery source estimates; keep raw voltage curve and debounce logic unchanged.
- [x] Run `python tools/run.py test battery_monitor`; all 16 battery monitor tests passed.
- [x] Update the approximate-percentage section in `docs/POWER.md` to document separate USB and battery display scales and that rescaled `~100%` is not charge completion.
- [x] Run `python tools/run.py test` and `python tools/build_ui.py --ui-only`; all host suites passed, and after updating stale simulator expectations the UI self-test passed.
- [x] Run `python tools/bootstrap_firmware.py -e mylo`; firmware compilation succeeded for `mylo`.
- [x] Review `git diff --check` and the final diff for changes limited to the approved display behavior and documentation.
