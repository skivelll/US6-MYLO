# Longer attended charge implementation plan

> **For agentic workers:** Use executing-plans inline, with one independent final review.

**Goal:** Observe longer charging and distinguish real PMU termination from timeout.
**Architecture:** Extend existing fixed trial duration and retain terminal evidence;
keep the existing controller and hardware profile. Update shared UI and diagnostics.
**Tech Stack:** C++17, ArduinoESP32/IDF4.4, LVGL8, SY6970.
**Spec:** docs/superpowers/specs/2026-12-11-long-charge-design.md

## Global constraints
-1800000ms sessions;128mA/4096mV,64mA precharge/termination, no auto-resume.
-Battery remains connected, SW4ON, USB connected; no case changes.
-No new arbitrary PMU writes or disabled safety checks; default CHG0.
-Software timeout only; external manual USB removal if heat/hang/unverified stop.

## Review focus
-Deadline and completion are different results, including millis wrap.
-Terminal snapshot cannot be overwritten by post-stop polling or reused after restart.
-All existing ADC/config/fault/USB stops still apply for a longer session.
-Longer time labels fit and expired results do not claim controller completion.

## Task1: Controller and terminal evidence
- [x] Add1800000ms duration and immutable ChargeTestEnd getter in power_control.hpp.
- [x] Update finish_trial(reason,now), capture before inhibition only for active trial.
- [x] Update charge_test_tests for duration, healthy polling across old2min boundary,
  completion evidence retention, manual/failed stops and millis wrap. Run RED/GREEN.

## Task2: UI, Serial and review
- [x] Log terminal snapshot in board_power.cpp; neutral main/status text; mm:ss UI.
- [x] Update simulator time assertions, run meaningful host/UI checks and both builds.
- [x] Independent review and resolve findings; stage exact image/hash.

## Task3: Real attended session
- [x] Fresh baseline, verify CHG0, upload with battery unchanged, confirm startup hold.
- [x] User starts session; monitor voltage/current/fault/status and external heat/UI.
- [x] Verify terminal reason and CHG0/WD0. Record expiry separately from completion.
- [x] Update acceptance/status and commit evidence; no claim of full charge if not seen.

Closed at user request after two30min trials. Controller termination remains unverified; no third session.
