# Gallery and iPhone Transfer Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make transfer open the website gallery, show one current item per capture, enable small iPhone shares, prevent redundant refreshes, and fix camera photo-screen layout.

**Architecture:** Keep the existing SD directory and filename protocol. Add capture-level grouping in the Studio UI, safely replace the current edited derivative while retaining its original, and use feature-detected Web Share for small selections. Diagnose refreshes before adjusting polling; make the camera photo controls fit its 240×240 display.

**Tech Stack:** C++17 firmware and simulator, existing gallery/storage modules, JavaScript browser app, Playwright smoke test, Python project test/build scripts, PlatformIO.

**Spec:** `docs/superpowers/specs/2026-12-17-gallery-transfer-design.md`

## Global Constraints

- Do not change the USB protocol, JPEG format, or existing originals.
- Originals and edited files remain in the same SD directory; no migration or SD reformat.
- Retain an original and at most one current edited result per capture; edits replace that result.
- Web Share for one-to-five JPEGs; ZIP for larger selections and edited batch workflows.
- iOS share sheet may require the user to choose “Save Image”; the site cannot silently write to Photos.
- No change to Wi-Fi credential policy or initial Wi-Fi QR flow.

## Review Focus

- Legacy captures with multiple `_EDIT_` files: group deterministically and preserve download/edit access; cover in Task 2.
- Failed edited-file replacement or power interruption: never lose the original or expose a partial derivative; cover in Task 2.
- Missing Web Share API or rejected share: provide a working download fallback without losing selection; cover in Task 3.
- Unchanged lists, changed lists, hidden tabs, and reconnects: avoid needless tile/thumbnail reload while allowing explicit refresh; cover in Task 1.
- Narrow/240×240 photo screen and long labels: keep all actions inside viewport and operable; cover in Task 4.

---

### Task 1: Wi-Fi entry and stable gallery refresh

**Files:**
- Modify: `US6-MYLO/web/app.js`
- Test: `US6-MYLO/tests/studio_smoke.cjs`

**Interfaces:**
- Consumes the current `api/state`, `api/thumb/*`, `gallery()`, `reload()` flow.
- Preserve the existing explicit `#reload` action.

- [ ] **Step 1: Add smoke assertions for Wi-Fi entry and unchanged gallery**
  Assert Wi-Fi state initially selects `#gallery`; instrument thumb requests and gallery tile identity/source, run multiple state polls with unchanged photos and assert the tiles and loaded thumbnails are retained. Change one photo record and assert only necessary gallery data refreshes.
- [ ] **Step 2: Run the Studio smoke test and observe failure**
  Run: `node tests/studio_smoke.cjs`
  Expected: the initial Wi-Fi page assertion fails because settings currently opens first.
- [ ] **Step 3: Fix initial navigation and unchanged-state rendering**
  In `web/app.js`, make initial page selection always Gallery after successful state load. Keep loaded tiles when the photo list is unchanged; update state/settings without clearing image elements or restarting thumbnail fetches. Keep the existing poll interval until the reported 5–6 second trigger is identified by the test/instrumentation; do not add an unconditional timer-driven rebuild.
- [ ] **Step 4: Run targeted and full Studio smoke tests**
  Run: `node tests/studio_smoke.cjs`
  Expected: initial Gallery selected; identical polls do not create additional thumbnail requests or replace rendered tiles; explicit refresh and changed photo list still update correctly.

### Task 2: One gallery item per capture and replaceable current edit

**Files:**
- Modify: `US6-MYLO/src/gallery.cpp`, `US6-MYLO/include/mylo/gallery.hpp`
- Modify: `US6-MYLO/firmware/main.cpp` (edited save path)
- Modify: `US6-MYLO/web/app.js`
- Test: `US6-MYLO/tests/gallery_tests.cpp`, `US6-MYLO/tests/http_tests.cpp`, `US6-MYLO/tests/studio_smoke.cjs`

**Interfaces:**
- Continue recognizing `MYLO_000001.JPG` and legacy `MYLO_000001_EDIT_0001.JPG` naming.
- Add or adjust the gallery derivative-save API only as needed to atomically replace the current derivative without touching the original.

- [ ] **Step 1: Add failing storage tests for replacement and original preservation**
  Verify repeated saves for one capture leave one current derivative, preserve the source byte-for-byte, leave unrelated captures/files intact, and retain the old valid derivative if writing a replacement fails.
- [ ] **Step 2: Run gallery tests to confirm the current accumulation behavior fails**
  Run: `python tools/run.py test gallery`
  Expected: repeated save leaves multiple derivative files, violating the one-current-edit rule.
- [ ] **Step 3: Implement safe replacement of the current derivative**
  Persist the new JPEG to a temporary file, validate/close it, then replace the current derivative using the existing safe storage conventions. Do not delete or rewrite the original. Preserve compatibility with legacy numbered derivatives and remove obsolete derivatives only after the new current file is valid.
- [ ] **Step 4: Add failing web grouping and filter-label assertions**
  In Studio smoke data, supply base captures with zero, one, and multiple legacy derivatives. Assert one tile per capture, current derivative shown when available, original remains reachable in the editor, and metadata does not say “Копия”.
- [ ] **Step 5: Implement capture grouping and current-variant presentation**
  In `web/app.js`, group source and derivative records by base capture. Show one tile per group, select the current derivative deterministically, and retain source/variant references when opening the editor. On reset/cancel show source; on applying another edit replace the same derivative. Show the filter name when known; use a neutral fallback if no trustworthy filter metadata exists. Do not claim/infer a specific filter from pixels.
- [ ] **Step 6: Run gallery, HTTP, and Studio tests**
  Run: `python tools/run.py test gallery http` and `node tests/studio_smoke.cjs`
  Expected: originals survive, only one current derivative remains after successful replacement, failed writes preserve valid data, and the website renders one capture tile.

### Task 3: Share up to five original JPEGs on iPhone

**Files:**
- Modify: `US6-MYLO/web/index.html`, `US6-MYLO/web/app.js`, `US6-MYLO/web/style.css`
- Test: `US6-MYLO/tests/studio_smoke.cjs`

**Interfaces:**
- Use existing gallery selection (`selected()`) and original JPEG retrieval (`original()`).
- Feature-detect `navigator.canShare({files})` and `navigator.share({files})`.

- [ ] **Step 1: Add browser tests for share and fallback paths**
  Stub `navigator.canShare`/`navigator.share`; assert one and five JPEGs are passed as named image/jpeg `File`s, more than five routes to ZIP, unsupported sharing downloads individual originals, and user cancellation does not show a false error.
- [ ] **Step 2: Run Studio smoke tests and verify new share assertions fail**
  Run: `node tests/studio_smoke.cjs`
  Expected: share control/API assertions fail before implementation.
- [ ] **Step 3: Add small-selection share behavior**
  Provide a clearly labeled share action for one-to-five selected gallery captures. Fetch originals, preserve filenames, call Web Share when supported, and use individual download fallback when unavailable. Keep ZIP for larger selection and existing edited batch operations. Handle AbortError as user cancellation.
- [ ] **Step 4: Run Studio smoke test**
  Run: `node tests/studio_smoke.cjs`
  Expected: both share and fallback paths pass; batch ZIP behavior remains valid.

### Task 4: Fit camera photo controls to the display

**Files:**
- Modify: `US6-MYLO/ui/device_ui.cpp`
- Test: `US6-MYLO/simulator/main.cpp`

**Interfaces:**
- Keep existing `photo_area`, `rotate`, `edit`, `copy`, `gallery`, and `delete` control IDs/events stable where possible.
- Device display remains 240×240.

- [ ] **Step 1: Add simulator bounds assertions for the photo screen**
  Assert every visible action control's LVGL coordinates stay within x=0..239 and y=0..239; assert rotate control is materially narrower than the current 230 px and remains clickable.
- [ ] **Step 2: Run the UI simulator and confirm the current layout violates bounds/size requirements**
  Run: `python tools/build_ui.py`
  Expected: new assertions fail on the oversized rotate and/or bottom-row bounds.
- [ ] **Step 3: Re-layout the photo screen**
  In `build_photo()`, use a compact rotate icon/label and arrange controls in rows sized to the display; keep the photo preview area and all action targets visible without overlap.
- [ ] **Step 4: Run UI simulator self-tests**
  Run: `python tools/build_ui.py`
  Expected: photo-screen controls are inside display bounds and all existing simulator flows pass.

### Task 5: Full verification and hardware handoff

**Files:**
- No additional code expected unless verification reveals a defect.

- [ ] **Step 1: Run the complete C++ test suite and simulator**
  Run: `python tools/run.py test` and `python tools/build_ui.py`
  Expected: exit code 0 and all tests pass.
- [ ] **Step 2: Run Studio smoke and firmware build**
  Run: `node tests/studio_smoke.cjs`; then PlatformIO `run -e mylo` using the repository's `.tools/pio-venv` and configured core.
  Expected: both exit code 0.
- [ ] **Step 3: Check diff and build layout screenshots**
  Run: `git diff --check`; inspect simulator screenshot and Studio mobile screenshot for clipping/overlap.
  Expected: no whitespace errors and no visible controls outside their viewport.
- [ ] **Step 4: Record device-dependent acceptance checks**
  List iOS Safari share-sheet save-to-Photos test, physical 240×240 screen layout check, real Wi-Fi transfer behavior, and gallery refresh behavior as requiring physical verification if hardware is not currently available.
