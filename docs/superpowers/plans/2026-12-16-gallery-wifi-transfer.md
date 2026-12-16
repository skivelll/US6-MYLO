# Gallery, Wi-Fi and transfer usability Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make camera and Studio gallery/transfer flows clearer, keep Wi-Fi credentials stable, and preserve a photo's saved filter when editing.

**Architecture:** Extend existing NVS-backed camera settings with a persisted AP password; add a camera UI action to rotate it and keep QR generation based on that credential. Improve existing transfer/gallery UI and browser defaults in place, preserving USB MSC safe-eject behavior.

**Tech Stack:** ESP32 Arduino/C++, LVGL, NVS Preferences, browser JavaScript/HTML, existing Python/Node/C++ test suites.

**Spec:** `docs/superpowers/specs/2026-12-16-gallery-wifi-transfer-design.md`

## Global Constraints

- Direct SD access stays read-only and requires safe eject; it is not enabled remotely by Studio.
- Generate one random 12-character Wi-Fi password on first use; persist and reuse until the owner explicitly changes it.
- Preserve compatibility with existing settings and photos.
- «Чистый» is an explicit reset action; opening an existing photo starts from its stored filter.

## Review Focus

- Legacy/malformed settings: retain existing preferences and recover a valid AP password without losing user settings.
- Password rotation while AP is active: restart safely and display a QR for exactly the active credential.
- USB enumeration: keep direct SD access hidden from primary transfer choices and preserve safe eject.
- Missing/equal dates: newest-first must have deterministic filename ordering.
- Photo edit cancellation: must not persist filter changes to original or camera defaults.

---

### Task 1: Persistent Wi-Fi credential and on-camera rotation

**Files:**
- Modify: `include/mylo/settings.hpp`, `src/settings.cpp`
- Modify: `firmware/main.cpp`
- Modify: `include/mylo/ui_backend.hpp`, `ui/device_ui.cpp`
- Test: settings and UI C++ suites under `tests/`

**Interfaces:**
- Add `wifi_password` to `mylo::Settings`; it holds 12 allowed characters or is empty before provisioning.
- Add `UiBackend::change_wifi_password() -> bool`; firmware generates and persists a new credential.

- [ ] Add settings encode/decode tests for legacy strings and password round-trip; run focused tests and see the new assertions fail.
- [ ] Extend normalization/encoding compatibly without resetting unrelated settings.
- [ ] Generate and persist a random credential only when none is provisioned; use it for AP and QR payload.
- [ ] Add «Сменить пароль» on the active Wi-Fi screen; restart AP and update QR only after successful persistence/start.
- [ ] Run focused C++ tests and UI simulator checks.

### Task 2: Clarify transfer choices and direct-card access

**Files:**
- Modify: `ui/device_ui.cpp`
- Modify: `web/index.html`, `web/app.js`
- Test: `tests/studio_smoke.cjs` and UI simulator checks

- [ ] Move direct-card action from the primary transfer view to a secondary camera menu.
- [ ] Label «Прямой доступ к карте памяти» and explain read-only access and safe eject; preserve MSC/eject guards.
- [ ] Add Studio instructions for the camera's secondary direct-card menu, with no remote activation checkbox.
- [ ] Verify primary camera transfer view shows only «ПК по USB» and «Wi-Fi»; run smoke/simulator tests.

### Task 3: Gallery order and saved photo filter

**Files:**
- Modify: `web/index.html`, `web/app.js`
- Modify: `ui/device_ui.cpp`, as needed `firmware/main.cpp`
- Test: `tests/studio_smoke.cjs` and relevant C++ suites

- [ ] Default Wi-Fi gallery to newest-first; retain manual sorting and use descending filename as tie-breaker for equal/missing dates.
- [ ] Add regression checks for default order and changing sort.
- [ ] Initialize camera photo editor from that photo's saved settings/recipe, including filter.
- [ ] Add explicit «Чистый» reset; ensure cancel/back leaves original and camera defaults untouched.
- [ ] Run focused tests and UI simulator checks.

### Task 4: Hardware notes and verification

**Files:**
- Modify: `docs/USB_RETURN.md`, `docs/HARDWARE_ACCEPTANCE.json`, `docs/HARDWARE_REPORT_2026-12-16.md`, as appropriate `docs/STATUS.md`

- [ ] Reflect owner's observation that charge indicator is red while charging and green when paused; leave brief PC-connection transient as unverified.
- [ ] Run C++, SDL/LVGL, web, stamp, sounds, splash, Studio, and desktop test suites sequentially.
- [ ] Compile PlatformIO `mylo` and `diagnostics`; do not flash hardware for local verification.
- [ ] Provide the owner a step-by-step map for seeing each change, marking physical-device steps.
