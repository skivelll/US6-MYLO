# Camera Gallery View/Delete Only Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Limit the camera gallery to photo viewing, navigation, and confirmed deletion while retaining phone-based Wi-Fi editing and one replaceable derivative on SD.

**Architecture:** Simplify the existing LVGL photo screen and remove gallery-only edit state/actions from its event handling. Keep the existing phone editor and Wi-Fi `api/edit/` path; extend browser/storage regressions to prove edits replace the derivative and preserve source JPEG bytes. Update UI documentation to describe the view/delete-only camera gallery.

**Tech Stack:** C++17 firmware and LVGL/SDL simulator, existing gallery/storage backend, JavaScript browser app and Playwright smoke tests, Python project test/build scripts.

**Spec:** `docs/superpowers/specs/2026-12-17-camera-gallery-view-only-design.md`

## Global Constraints

- Do not change the USB protocol, JPEG format, existing original files, or SD directory layout.
- Keep the existing Wi-Fi save endpoint and safe replacement behavior for the one current derivative.
- Do not remove filtering for new captures.
- Do not add a second copy/version history; one current derivative per original remains the model.

## Review Focus

- Camera photo actions accidentally remain reachable through hidden controls or stale event IDs; simulator assertions must confirm that rotate/filter/copy controls are absent and no longer actionable.
- Paging and full-screen swipe navigation regress while simplifying photo controls; retain assertions for oldest/newest boundaries and return-to-grid behavior.
- A failed or repeated phone edit can alter/delete the source or leave multiple current derivatives; browser and storage assertions must compare original bytes and derivative count.
- Wi-Fi saving is accidentally disabled while removing camera-side copy actions; exercise the phone editor in Wi-Fi mode through the existing `api/edit/` endpoint.
- Delete confirmation behavior changes or removes the wrong files; retain confirmation/cancel coverage and verify selected original plus its associated derivative are deleted together.

---

### Task 1: Make the camera gallery view/delete only

**Files:**
- Modify: `ui/device_ui.cpp`
- Modify: `include/mylo/device_ui.hpp` only if gallery-edit/rotation state becomes unused
- Test: `simulator/main.cpp`

**Interfaces:**
- Preserve `DeviceUi` public screen/navigation APIs and existing backend photo listing, preview, and confirmed deletion interfaces.
- The photo screen exposes viewing/full-screen toggle, return-to-grid, and confirmed delete controls only. Swipe navigation between photos remains available.

- [ ] **Step 1: Add failing simulator assertions for the simplified photo screen**

In `gallery_ui_test`, assert that opening a photo provides the view/full-screen affordance plus `gallery` and `delete`, and that `rotate`, `edit`, and `copy` controls are absent. Keep grid paging, swipe, full-screen toggle, return navigation, and delete-cancel/confirm checks.

- [ ] **Step 2: Run the UI test and verify it fails on the existing edit controls**

Run: `python tools/build_ui.py`

Expected: FAIL because the current photo screen exposes rotate/filter/copy controls.

- [ ] **Step 3: Remove photo-edit actions and state from the device UI**

In `ui/device_ui.cpp`, remove rotate/filter/copy buttons and their action branches for a selected gallery photo. Keep the photo image, full-screen interaction, swipe, return-to-grid, and delete confirmation. Keep the separate viewfinder filter workflow for future captures. Remove now-unused gallery-specific edit and rotation state from `include/mylo/device_ui.hpp` if applicable.

- [ ] **Step 4: Run the simulator UI suite**

Run: `python tools/build_ui.py`

Expected: PASS; all photo/gallery actions stay within 240×240, photo navigation works, no edit controls appear, and deletion still requires confirmation.

### Task 2: Lock in phone editing and safe derivative replacement

**Files:**
- Test: `tests/web_smoke.cjs`
- Test: `tests/gallery_tests.cpp` (extend existing coverage only if needed)
- Modify only if a regression is found: `web/app.js`, `firmware/web_gallery.inc`, `firmware/main.cpp`, `src/gallery.cpp`

**Interfaces:**
- Keep the existing phone editor controls and Wi-Fi `PUT api/edit/<capture-id>` behavior.
- Keep `Gallery::save_derivative(id, effects, turns)` and the firmware's equivalent replacement path; the original JPEG remains unchanged and one current derivative remains.

- [ ] **Step 1: Add a Wi-Fi browser regression for edit, reset, and derivative replacement**

Extend `tests/web_smoke.cjs` with a Wi-Fi-mode fixture containing one original and an existing derivative. Exercise phone rotation/filter edit and reset-to-original preview; save an edit and assert a JPEG `PUT` reaches `api/edit/<capture-id>`. Update the fixture's file list to represent the replacement, assert the gallery still shows one capture card/current derivative, and assert the original response bytes are unchanged.

- [ ] **Step 2: Run the targeted browser test and confirm any missing behavior**

Run: `node tests/web_smoke.cjs`

Expected: the new assertions fail only where the existing phone Wi-Fi flow does not meet the approved behavior.

- [ ] **Step 3: Correct only regressions in the phone Wi-Fi editor path**

Preserve current rotate/filter/reset controls. Ensure reset uses original bytes and clears the current edit preview before saving. Keep Wi-Fi save on `api/edit/<capture-id>` and replace the current derivative without writing the source file.

- [ ] **Step 4: Verify storage replacement and source preservation**

Run: `python tools/run.py test gallery http`

Expected: repeated saves leave one current derivative, the original bytes remain identical, and confirmed delete removes the selected original and its derivative.

- [ ] **Step 5: Run the browser regression**

Run: `node tests/web_smoke.cjs`

Expected: PASS for Wi-Fi phone editing, reset, original preservation, and single-card/current-derivative behavior.

### Task 3: Update gallery documentation and run full verification

**Files:**
- Modify: `docs/UI_DESIGN.md`
- Modify: `docs/STUDIO.md` only if current wording conflicts with the approved behavior

**Interfaces:**
- Document the shipped camera gallery behavior and keep phone editing instructions consistent with the existing Wi-Fi web editor.

- [ ] **Step 1: Update the camera photo-screen description**

In `docs/UI_DESIGN.md`, replace the current on-camera rotate/filter/copy description with view/full-screen, swipe navigation, return, and confirmed deletion. State that photo rotation/filter/reset and derivative saving are performed in the phone editor; keep capture-filter behavior described separately.

- [ ] **Step 2: Run all required verification**

Run: `python tools/run.py test`, `python tools/build_ui.py`, `node tests/studio_smoke.cjs`, `node tests/web_smoke.cjs`, `python tools/bootstrap_firmware.py -e mylo`, and `git diff --check`.

Expected: every command exits successfully; no whitespace errors.

- [ ] **Step 3: Review the final diff against the design**

Confirm no change to USB framing/protocol, JPEG encoding, original-file writes, or Wi-Fi derivative-save behavior; confirm the camera gallery exposes only viewing/navigation/deletion and phone editing remains available.
