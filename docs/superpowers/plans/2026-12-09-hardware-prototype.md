# US6:MYLO hardware prototype implementation plan

> For agentic workers: user explicitly requests subagents. Audio and Wi-Fi helpers have separate owners; root owns firmware/main.cpp integration, UI error feedback, deployment and acceptance. A fresh independent review follows integration.

**Goal:** Deliver a usable USB-powered US6:MYLO prototype with reliable speaker feedback, observable IO17, and Wi-Fi/QR access without microSD, retaining the established camera/UI orientations and the existing complete photo feature set for later card testing.

**Architecture:** Focused board_audio and board_wifi helpers own I2S and radio operations. Existing BoardBackend remains the device adapter. Preserve storage exclusion during transfers, allow an empty web landing page without SD, and leave USB MSC explicitly unavailable without a card. Keep the full main firmware and a separate diagnostic build.

**Tech Stack:** Existing C++17/LVGL/Arduino ESP32 2.0.14/PlatformIO 6.1.18; ESP32-S3 V1.2; esptool 4.11 for physical upload/reset.

**Spec:** User asks to defer focus, finish a working prototype/full firmware, test speaker and antenna, and use subagents. Earlier SD exclusion and USB-only/no-battery constraint remain active. Existing requirements: README, docs/HARDWARE.md and FIRST_BOOT.md.

## Global Constraints

- No further optical focus diagnosis; AF command completed but sharpness did not improve, recorded as deferred.
- No SD or battery test without later hardware/authorization; no simulated success or fake storage.
- Retain display rotation 1, inverse touch mapping, and live-camera CW90 correction.
- Continue autonomous implementation; request only physical observations the agent cannot make.
- Radio testing must not associate to a private router or change host network settings.
- Preserve factory backup. Save exact source/artifacts/checksums for final firmware.

## Review Focus

Audio DMA drain and queue lifetimes; missing-card access in every HTTP route; AP start/stop and scan coexistence; GPIO debounce with no SD; honest release metadata and deferred focus quality.

## Task 1 — Audio helper (prototype_audio)

- [x] Checked I2S setup and streaming, bounded worker/queue, audible moderate diagnostic tone independent of mute.
- [x] Normal success tone respects volume/mute. Root integrates and verifies audible result with the user.

## Task 2 — Wi-Fi helper (prototype_wifi)

- [x] Async bounded scan, password-protected AP, radio/client/RSSI status; no SD dependency.
- [x] Root integrates empty gallery page and per-route missing-card guards, scan command and monitor status.

## Task 3 — Integration and acceptance (root)

- [x] Explicit failures for capture/USB/Wi-Fi, GPIO17 event/counter logs, audio setup/results.
- [x] Build both firmware targets; run affected host/native UI checks and independent integration review.
- [x] Upload diagnostics; verify speaker, scan, phone/AP association and HTTP landing page.
- [x] Finish current main firmware, stable upload instructions and accurate hardware status.
- [ ] Commit reviewed local source and package fresh reproducible builds; preserve existing factory backup.
- [x] Install final main build, verify runtime and hand over with precise limitations.

## Task 4 — Independent audit (prototype_audit)

- [x] Identify concrete blockers without edits/hardware access.
- [x] Review final integration and reconcile acceptance evidence with claims.

## Physical acceptance observations

GPIO18 was initially HIGH, muting the MAX98357 through Q4. Schematic and LILYGO
Voice_Speaker confirm active LOW. After correction, the user heard the240ms tone;
I2S logged15360 PCM bytes,2048 tail bytes, error0. Scan found3 APs; phone associated
at-31dBm, both QR steps worked, user saw the no-card HTTP page and GET was logged.
One IO17 press/release gave counters1/1. AF remains optically unresolved/deferred.
User resoldered battery wiring and left battery+USB connected; charging is unverified.
