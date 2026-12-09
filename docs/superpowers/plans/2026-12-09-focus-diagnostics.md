# Focus diagnostics without microSD implementation plan

> For agentic workers: execute inline under the user's existing authorization to diagnose, correct and reload firmware; request one physical action at a time.

**Goal:** Gather evidence for the user's blurred live preview and test actual OV5640 focus without saving a photo or requiring SD.

**Architecture:** Add diagnostic-only command a for a nonblocking, bounded single-focus probe. Log firmware status transitions and command/result, and extend i with effects and actual preview dimensions. Do not change resolution, sharpening, exposure, filters or saved settings before the cause is established.

**Tech stack:** Existing ESP32 C++17 firmware, OV5640 AF library, PlatformIO diagnostics/mylo, esptool 4.11.

**Spec:** Stage 4 hardware diagnosis, SD explicitly excluded; user confirmed image orientation and reported blur.

## Global constraints

- USB power only; battery disconnected; no SD writes or tests.
- Preserve both confirmed rotations and touch mapping.
- A successful AF firmware initialization is not a completed focus operation.
- No blind image-quality changes; first collect settings, dimensions and sensor status.
- Stop Serial before upload; preserve firmware/ELF; use esptool 4.11 for exit from software download mode.

## Review focus

Reject unavailable camera or busy capture/transfer; bound AF probe to six seconds; poll without blocking UI; distinguish stale focused status; don't run a focus command until the user holds a suitable target in view.

## Task 1 — Instrument and load the focus probe

- [x] Add diagnostic-only AF command a and status-transition polling in firmware/main.cpp.
- [x] Extend i with settings, native frame size/JPEG size, fitted preview size and AF firmware status.
- [x] Build both targets; save source/ELF and load diagnostics.
- [x] Read the new baseline without triggering focus, leave monitoring active.
- [ ] Ask only for aiming at a well-lit contrast target; trigger a after the user reports ready.

## Test 1 and next hypothesis

User aimed and authorized a. Device entered 0x00 but timed out after 6124ms and remained
busy in later status reads. User saw no sharpness change. Do not treat this as AF success.

One startup difference from the archived LILYGO AF example was found: our AF firmware
was initialized before switching from QSXGA to QVGA. Move that initialization after
the final preview framesize, log the AF reset/clock/command/ack registers, and repeat
the same controlled physical test. Both targets build and the new diagnostic application
is loaded; baseline has init_after_preview=1, status=0x70. Physical retest is pending.
