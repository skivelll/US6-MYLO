# Camera preview clockwise rotation implementation plan

> For agentic workers: execute this bounded correction inline; the user authorized firmware fixes, uploads and one physical verification action at a time.

**Goal:** Rotate only the live camera preview another 90 degrees clockwise, preserving the display/touch orientation the user has confirmed.

**Architecture:** Add a validated RGB565 image rotation operation. Invoke it only for live frames in BoardBackend::preview(0), after JPEG decode and before effects/date stamping. Saved-photo preview and original JPEG storage are unchanged. Preserve aspect ratio when fitting the resulting portrait frame.

**Tech Stack:** Existing C++17 Image/ImageResult, Arduino ESP32 2.0.14, PlatformIO mylo/diagnostics, Arduino_GFX 1.3.7 and LVGL 8.3.11.

**Spec:** User confirmed the interface orientation and requested a further clockwise 90-degree rotation of the camera image during stage 4; hardware/stage4_20261209/README.md tracks the physical checks.

## Global constraints

- USB power only; battery disconnected; no microSD checks.
- Keep ST7789 rotation=1 and its inverse touch mapping.
- Reject malformed images; preserve source pixels; swap width and height.
- Rotate before date stamping so text remains upright in the preview.
- Stop Serial monitor before entering the bootloader. Use esptool 4.11 for reset after a 1200-baud software bootloader entry.

## Review focus

Clockwise direction on non-square images; one-row/one-column frames; malformed buffers; source immutability; live-only routing and date orientation.

## Task 1 — Rotate and verify the live frame

- [x] Add rotate_clockwise to include/mylo/images.hpp and src/images.cpp.
- [x] Add regression cases in tests/images_tests.cpp: labelled 3x2 frame, narrow frames, malformed dimensions/buffer.
- [x] Apply the rotation only in the live branch of firmware/main.cpp; expose preview rotation in Serial status.
- [x] Run the images suite, check the diff and build both firmware targets.
- [x] Save diagnostic artifacts and upload to the identified board; verify its Serial response.
- [ ] Leave a Serial monitor running and request only a physical check of camera-image orientation.
