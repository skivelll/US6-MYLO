# Wi-Fi QR Start Screen Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Show the Wi-Fi join QR first only while a newly created or changed credential still needs to be presented; start routine Wi-Fi sessions at the gallery QR.

**Architecture:** Persist a `wifi_join_qr_pending` boolean alongside the existing password in `Settings`. The firmware sets it when it generates or changes a password; the UI reads it to choose the initial QR and acknowledges presentation through a backend method, which clears it in persistent settings. Keep the existing in-session toggle between network and gallery QR.

**Tech Stack:** C++17, Arduino Preferences/NVS, LVGL UI, simulator self-tests, existing C++ test runner and PlatformIO.

**Spec:** `docs/superpowers/specs/2026-12-17-wifi-qr-start-design.md`

## Global Constraints

- Keep the Wi-Fi password persisted and do not rotate it on ordinary starts.
- Preserve existing Wi-Fi QR payload, session/gallery URL, password persistence and explicit password-change behavior.
- Keep both QR views available during an active Wi-Fi session.
- Do not change USB transfer behavior, gallery contents, or password format.
- Existing settings without the new field continue to decode compatibly.

## Review Focus

- Legacy settings lacking the marker must decode without losing the existing password or other settings; verify with a settings compatibility test.
- NVS write failure while provisioning/changing the password must not claim a pending state that was not persisted; test backend failure behavior where practical.
- Routine start after a previously presented join QR must open gallery QR first; verify in simulator scenarios.
- Password rotation while Wi-Fi is active must switch to the new network QR and maintain the active gallery session; verify UI/backend state and existing rotation test.
- QR toggling and exiting must retain their current semantics; verify both QR controls and transfer stop paths in simulator self-test.

---

### Task 1: Persist the pending join-QR marker compatibly

**Files:**
- Modify: `include/mylo/settings.hpp`
- Modify: `src/settings.cpp`
- Test: `tests/settings_tests.cpp`

**Interfaces:**
- Produces `Settings::wifi_join_qr_pending` as a `bool`, default `false`, serialized as `wifi_join_qr_pending=0|1` in `MYLO_SETTINGS 1`.

- [x] **Step 1: Write failing settings tests**

Add assertions that the marker survives encode/decode when true, defaults false for old documents with no marker, and invalid marker values recover to false without changing other valid fields.

- [x] **Step 2: Run the settings test and confirm the new assertions fail**

Run: `python tools/run.py test settings`
Expected: FAIL on the new marker assertions before implementation.

- [x] **Step 3: Implement the settings field and compatible codec handling**

Append the marker to the existing encoded settings and decode it independently with a false default and accepted numeric values `0` and `1`.

- [x] **Step 4: Run settings tests**

Run: `python tools/run.py test settings`
Expected: PASS, including existing legacy and malformed-settings cases.

### Task 2: Set, read, and acknowledge pending Wi-Fi QR in firmware/UI

**Files:**
- Modify: `include/mylo/ui_backend.hpp`
- Modify: `firmware/main.cpp`
- Modify: `include/mylo/device_ui.hpp`
- Modify: `ui/device_ui.cpp`
- Test: `simulator/main.cpp`

**Interfaces:**
- `UiBackend::wifi_join_qr_pending() -> bool` exposes whether the initial Wi-Fi QR should be the join QR; default implementation returns `settings().wifi_join_qr_pending`.
- `UiBackend::acknowledge_wifi_join_qr() -> bool` clears and persists the marker; default implementation returns `save_settings()` with the marker set false.
- Firmware backend overrides acknowledgement to write the updated settings atomically to NVS and update `value_` only on successful persistence.

- [x] **Step 1: Add simulator cases for initial QR selection and consumption**

Verify pending=true starts on Wi-Fi QR with heading `Wi-Fi`, acknowledging display clears pending, pending=false starts on gallery QR with a `Показать Wi-Fi` toggle, and toggling back presents the network QR.

- [x] **Step 2: Run UI self-test to confirm the new cases fail**

Run: `python tools/build_ui.py`
Expected: FAIL because the pending/acknowledgement interface and the new display behavior are not implemented.

- [x] **Step 3: Set the marker during first provisioning and password rotation**

In `BoardBackend::begin()`, set `wifi_join_qr_pending=true` when generating a missing credential and persist password plus marker together. In `provision_wifi_password()`, set the marker true in the same candidate settings write as the new password. Do not set it on ordinary Wi-Fi start.

- [x] **Step 4: Implement persistent acknowledgement in `BoardBackend`**

Override `acknowledge_wifi_join_qr()` to persist a candidate with marker false and only then update `value_`; return false and leave active state unchanged if NVS open/write fails.

- [x] **Step 5: Drive transfer QR presentation from pending state**

Set the initial QR selection from `wifi_join_qr_pending()` when entering an active Wi-Fi session. Display a prominent `Wi-Fi` heading whenever the network QR is selected. On presentation of that QR, acknowledge the marker. For routine sessions, show gallery QR first and label the network toggle `Показать Wi-Fi`; keep a `Галерея` toggle on the network QR. Preserve the stop-transfer control on both QR views.

- [x] **Step 6: Run simulator self-test**

Run: `python tools/build_ui.py`
Expected: PASS all UI checks, including first-setup, rotation, routine-start QR choice, toggles, and stop behavior.

### Task 3: Full verification

**Files:**
- Verify: `tests/settings_tests.cpp`, `simulator/main.cpp`, firmware/UI changes from Task 2.

- [x] **Step 1: Run complete C++ suite**

Run: `python tools/run.py test`
Expected: PASS all test suites.

- [x] **Step 2: Build the firmware**

Run: `$env:PLATFORMIO_CORE_DIR=(Resolve-Path .tools/platformio).Path; .tools/pio-venv/Scripts/python.exe -m platformio run -e mylo`
Expected: PlatformIO reports `SUCCESS` for environment `mylo`.

- [x] **Step 3: Check whitespace and review diff**

Run: `git diff --check`
Expected: exit code 0.
