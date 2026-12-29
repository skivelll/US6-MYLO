# PC diagnostic package report

**Owner:** 2 cam opencode  
**Package:** `build/opencode/studio-next/debugging-pc-2026-12-23/`  
**Contract:** `mylo.diagnostic.report.v1` from 3 cam opencode  
**Evidence date:** 2026-12-23  
**Scope:** isolated host harness

## Delivered

- Direct `/debugging-pc` page served by [app.py](app.py), gated only by `MYLO_DIAGNOSTIC_BUILD=1`.
- Python runner [runner.py](runner.py) using the unchanged Cam 3 `DiagnosticRun`, `Step`, `ResourceOwner`, `TestDataCapability`, `export_json` and `export_text` APIs.
- Russian descriptions for discovery, catalog, thumbnails, originals, integrity, local import, edit/export sandbox, reopen, immutability, resync, conflict, synthetic disconnect, filters, splash and sounds.
- Read-only safe suite, single-step execution, asynchronous start, cooperative stop, retry through Cam 3 attempt history, manual confirm/skip and JSON/TXT exports.
- Package-owned synthetic catalog fixture. Confirmed edit/export actions create generated copies under `runtime/sandbox/`; they cannot target product files or fixture originals.
- No ordinary-navigation link, product route integration, camera transport, device access or arbitrary command execution.

## Evidence

### Host evidence

Fresh command results from the final source state:

| Command | Result |
|---|---|
| `$env:PYTHONDONTWRITEBYTECODE='1'; python -B -m unittest discover -s tests -v` | exit 0; 16 tests, 0 failures |
| `python -B -m py_compile app.py runner.py` | exit 0 |
| `node --check static/debugging-pc.js` | exit 0 |
| `node tests/test_browser_smoke.cjs` | exit 0; 10 assertions |

The Python suite covers schema validation, ordered scenario IDs, safe-suite statuses, restricted action blocking, exact synthetic confirmation, unchanged original SHA, manual pause, retry history, timeout, cancellation, gate-off route behavior, async stop, fixed API routes and client export-path rejection.

### Browser evidence

Fresh gated interactive evidence was collected after the final source state with the OpenCode in-app Chromium browser tools. The loopback command was `$env:MYLO_DIAGNOSTIC_BUILD='1'; python -B app.py`, served from this package, at `http://127.0.0.1:8765/debugging-pc`; the server process started successfully and the route probe returned status 200. The browser observed the Russian page title, diagnostic build identity, absence of an ordinary-navigation link, safe-run controls, individual catalog step, stop endpoint, manual Russian instruction, manual skip, JSON/TXT export and downloads, safe-suite sandbox blocking, and negative-path rejection. The disabled gate was checked with `MYLO_DIAGNOSTIC_BUILD=0` through `DiagnosticHTTPServer.start_for_test`; `/debugging-pc` returned 404. Page-load console errors were 0; two console HTTP 400 entries came from intentional negative checks for a wrong synthetic dataset and client-selected export path. The browser assertion protocol contains 17 assertions in [EVIDENCE-browser-final.json](EVIDENCE-browser-final.json), and the final full-page screenshot is [EVIDENCE-browser-final.png](EVIDENCE-browser-final.png).

### Hardware boundary

No camera, USB/COM, Wi-Fi, SD, charging, firmware or physical speaker was connected or tested. Synthetic host results do not close hardware requirements. Filters, splash and sounds remain manual host checks; their physical-device behavior remains open.

## Safe and restricted behavior

The safe suite reports 12 passed host fixture steps, 2 blocked sandbox steps, 1 `manual_required` step and 2 pending manual steps after the first manual pause. A blocked restricted action has `SAFE_SUITE_ONLY` and never runs. The exact capability string is:

```text
diag-synthetic-readonly-1|<step_id>|<step.expected>
```

The action must be `edit.sandbox` or `export.sandbox`; the output is written below package `runtime/sandbox/`. Tests compare fixture original SHA-256 values before and after an authorized synthetic edit.

## Known limitations and decisions

- `DiagnosticController.run_all()` intentionally pauses the ordered suite at the first manual step, following Cam 3's manual-pause behavior. The remaining manual rows stay `pending` until the operator explicitly confirms or skips the current row.
- The report's top-level `status` can be `failed` when the safe suite contains blocked restricted steps, while individual blocked steps carry `blocked`; this is the status behavior emitted by the Cam 3 core and is preserved for schema compatibility.
- Browser interactive evidence covers the package harness only. A real host UI, camera and mobile browser are outside this package.
- The static browser test is a dependency-free Node assertion file because Playwright, Puppeteer and jsdom were unavailable in the environment.

## Integrity and ownership checks

`SHA256SUMS.txt` covers stable files in this isolated directory, including the two browser evidence files. It excludes `__pycache__`, `runtime/`, server logs, transient exports and the manifest itself. The manifest was regenerated after adding browser evidence and verified with 18 entries and 0 mismatches. The ten protected product hashes recorded before implementation still match with 0 mismatches. The candidate-v4 control manifest was 20/20 at preflight. A final comparison of the 79-entry `workspace.json` against the current shared project found two pre-existing mismatches outside this package: `desktop/serial_camera.py` and `desktop/test_usb_faults.py`. They were not changed by this task and remain outside the assigned directory; the package does not claim to repair or overwrite them.

## Final status

**READY WITH LIMITATIONS** — fresh gated interactive browser evidence is present and reproducible for the package-local harness. The host suite remains 16/16 after the evidence update, and the final stable-file manifest is 18/18. This evidence covers host/browser behavior and does not establish camera, USB/COM, Wi-Fi, SD, firmware, charging, optics or physical sound behavior.

