# MYLO Pre-hardware Implementation Plan

> **For agentic workers:** Execute the tasks with the specialist agents explicitly requested by the user; integrate and independently review each subsystem before completion. Steps use checkbox (`- [x]`) syntax for tracking.

**Goal:** Finish all work possible before the board arrives: persistent settings, real shared LVGL UI/native simulator, JPEG effects/gallery, compiled ESP32 firmware/diagnostics, prepared Wi-Fi/USB transfer and first-boot documentation.

**Architecture:** Portable C++17 settings, capture, image and transfer policies; separate host filesystem and ESP32 SD/camera adapters. LVGL screen code consumes a UiBackend implemented for desktop and board. Host JPEG processing is bounded; firmware downsizes decoded derivatives while preserving full-resolution originals.

**Tech Stack:** C++17, LVGL 8, SDL2 native simulator, stb JPEG host codec, pinned PlatformIO/Arduino ESP32 toolchain, Python build/bootstrap tools.

**Spec:** ../specs/2026-12-01-firmware-design.md. User approved execution of every pre-hardware task on 2026-12-02 and explicitly requested agents for design and review. This is not authorization to claim hardware-tested behavior.

## Global Constraints

- Keep original JPEG unchanged; explicitly save derived images separately.
- Use agreed six filter names, separate DATE and SHAKAL effects.
- UI 240 × 240, touch targets about 40 pixels or larger; one physical IO17 shutter.
- Persistent settings version/ranges/default recovery; unknown battery readings stay unknown.
- Do not program charging current before battery verification.
- Board target is V1.2 OV5640 AF, no substitutions with V1.0 pin mapping.
- SD is never simultaneously owned by camera and USB host; transfer disables capture/delete.
- Keep dependencies pinned with upstream licenses. No unbounded image dimensions or gallery-wide full image allocation.
- Native simulator must run shared UI/core, not a separate web mockup.

## Review Focus

- Damaged settings, unsupported version and write failure must retain a usable UI.
- Corrupt/oversized JPEG, invalid dates and high-strength effects must not modify originals.
- Gallery cursors, derivative collisions and deletion confirmation must not affect foreign files.
- Transfer stop/failure/disconnect and stale callbacks must never enable concurrent SD access.
- All screens must remain usable at 240 × 240 with Cyrillic labels, no dangling LVGL image buffers.

## Task 1: Persistent settings (settings_ui agent)

Files: include/mylo/settings.hpp, src/settings.cpp, tests/settings_tests.cpp.
Interfaces: Settings value object and versioned encode_settings/decode_settings; filter, brightness, volume, mute, date stamp, shakal. Host backend persists codec output; board uses Preferences.

- [x] Tests: round trip, per-field bounds, missing/corrupt/unsupported input, unknown enum.
- [x] Implement codec and validation; run settings suite.
- [x] Integrate host and board save/load with explicit failures.

## Task 2: JPEG and gallery (image_gallery agent)

Files: include/mylo/images.hpp and gallery.hpp; src/images.cpp and gallery.cpp; third_party/stb; tests/images_tests.cpp and gallery_tests.cpp.
Interfaces: Image/CivilDate/Effects, decode_jpeg/encode_jpeg/apply_effects/process_jpeg, bounded Gallery.page/preview/save_derivative/erase. Detailed signatures live in public headers shared with agents.

- [x] Codec tests with real JPEGs, invalid headers, dimension limits, date validation.
- [x] Implement effects, resize/quality levels, thumbnails and derivative save.
- [x] Test no-overwrite/restart/paging/corrupt/foreign files, cancellation and explicit deletion confirmation.
- [x] Integrate into simulator and firmware bounded image path.

## Task 3: Shared UI and native simulator (settings_ui agent + root host adapter)

Files: ui/*, simulator/*, include/mylo/device_ui.hpp, tools/bootstrap_ui.py, docs/UI_DESIGN.md.
Interface: UiBackend for settings, capture, cursor photos, image preview, save copy, deletion, transfer and explicit date setting. Root owns simulator/host_backend.*. Agent owns SDL main/bootstrap/test runner and shared LVGL screens.

- [x] Write layout/palette/type decisions and fixed screen flows.
- [x] Implement viewfinder/gallery/photo/filters/settings/transfer and explicit error/confirmation states.
- [x] Build Windows native executable, exercise touch events and keyboard shutter, save screenshots from actual LVGL framebuffer.
- [x] Test settings persistence, gallery edits/delete, file transfer view, date/effect selection end-to-end.

## Task 4: Storage transfer policy and host integration (root)

Files: include/mylo/transfer.hpp, src/transfer.cpp, tests/transfer_tests.cpp, simulator/host_backend.*, tools/run.py.
Interfaces: transaction-tagged TransferController commands to quiesce camera/open external/close external/restore camera; numeric photo reference allowlist parser. Board adapter may use the policy or equivalent tests and documented exclusivity.

- [x] Test exclusive owner, reject busy capture, stale events and failure-safe stop/recovery.
- [x] Implement and test pure request allowlist for original/derivative IDs; reject traversal, malformed IDs.
- [x] Integrate settings/JPEG/gallery/capture into host UiBackend; build against actual headers.

## Task 5: ESP32-S3 firmware and diagnostics (firmware_board agent)

Files: firmware/*, platformio.ini, boards/*, tools/bootstrap_firmware.py, docs/HARDWARE.md, docs/FIRST_BOOT.md.
Interfaces: actual V1.2 display/touch/SD/OV5640 AF/speaker/button adapters for shared core/UI. Diagnostics selects individual subsystems through serial commands.

- [x] Pin dependencies, configure actual 16 MB Flash/8 MB PSRAM and V1.2 IO map from primary sources.
- [x] Implement camera original capture, downscaled effects, settings and UI backend without fictional battery or charger programming.
- [x] Implement read-only password-protected Wi-Fi AP gallery/download and separate USB MSC mode with explicit storage ownership handoff.
- [x] Actually compile main and diagnostics environments; record artifacts and checksums.
- [x] Document flash/recovery, no-battery first boot, measurements to perform once hardware arrives.

## Task 6: Integration, independent review and delivery (root + fresh reviewers)

Files: README.md, docs/STATUS.md, .github/workflows/*, release manifests.

- [x] Run all host suites, real JPEG roundtrip/effects tests and simulator interaction checks.
- [x] Inspect actual UI screenshots and fix layout errors; record limitations accurately.
- [x] Run main and diagnostic ESP32 builds and ensure CI uses same commands.
- [x] Fresh independent reviews of firmware, UI and gallery/ownership; material fixes require regression coverage where possible.
- [x] Push reviewed work, observe remote CI completion, deliver native simulator and firmware artifacts with first-boot instructions.

## Execution ledger

2026-12-02: created feat/prehardware from verified host-foundation. Agents own separate files; root integrates shared build/host backend/docs. No additional design approval is needed: user explicitly authorized full plan execution and agent design.

2026-12-02 integration: 55 host tests passed; full native LVGL pointer/snapshot checks passed; main+diagnostics compiled. Core/HTTP/board/final independent reviews completed and material findings fixed. Remaining delivery gate: observe remote CI and package committed source.

Delivery complete: branch feat/prehardware pushed; CI 46897835915 passed all three jobs (Linux host, Windows host/UI, Linux firmware). Both release manifests and extracted simulator smoke test verified. Hardware-only checklist remains unexecuted by design.
