# Automatic USB charging implementation plan

> **For agentic workers:** Parallel core/UI ownership with root board integration;
> one independent final review. Record actual hardware evidence separately.

**Goal:** Automatic128mA/4096mV USB charging and supervised display-off mode.
**Architecture:** Portable UsbCharging policy wraps existing verifiedPowerControl;
sharedUI shows normal states; board main keeps control polling while display off.
**Tech Stack:** C++17, SY6970, ArduinoESP32/IDF4.4, LVGL8.
**Spec:** docs/superpowers/specs/2026-12-11-usb-charging-design.md

## Global constraints
-No battery disconnection/case changes or current/voltage increase.
-Profile underCHG0 and readback beforeCHG1; fault/stale/config stops remain.
-Normal12h software bound vs explicit30min diagnostic; no unbounded retries.
-UnknownUSB is not unplug; completion at4096mV is not100% capacity.
-ScreenoffUSB keeps MCU and PMU supervisor running; battery deep sleep remains.

## Review focus
-Attach/pause/completion/fault/unknown transitions cannot cause repeated starts.
-Normal vs diagnostic active flags must not block camera/export or permit two sessions.
-BOOT release must not immediately wake its own new screenoff state.
-Touch/shutter cannot accidentally operate behind the dark display.
-USB removal in screenoff must stopcharge and verify freshhold before deep sleep.

## Task1: Core policy (usb_charge_policy agent)
- [x] Extend power status/low-level modes and add usb_charging.hpp/.cpp.
- [x] Add public boundary tests RED/GREEN; run relevant controller/policy tests.

## Task2: SharedUI (usb_charge_ui agent)
- [x] Normal indications and pause/resume with capturedpress intent.
- [x] LVGL interaction/regression/screenshot checks.

## Task3: Firmware integration (root)
- [x] Wire policy into board_power, logs and backend; include sources in PIO.
- [x] BOOT USB display-off/wake, suppress hiddeninputs, preserve power/Serial ticking.
- [x] Battery transition controlled deep sleep, visible fault fallback.
- [x] Read-only10s timer probe while deep asleep: USB wake stays dark, absentUSB
  returns to sleep before peripherals; preserve clock/output holds and BOOT.
- [x] Fullhost and bothfirmware builds; independent final review/fix.

## Task4: Hardware and evidence
- [x] Fresh baseline, warnautostart, upload exactimage/hash without disassembly.
- [x] Verify automatic start/readback/current, realBOOTdisplayoff keeps charging,
  shortBOOTwake and UI; pause/resume.
- [x] Verify stopped state at handoff or explicitly agreed running state.
- [x] Update acceptance/status/limits and commit results.

Evidence:docs/HARDWARE_ACCEPTANCE.json; local usb_charging_20261211/report.json and serial.log. No claim of controllertermination or measuredstandbycost.
