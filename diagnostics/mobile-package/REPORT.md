# 4 cam opencode · mobile diagnostics

**Status:** host/browser package prepared for independent review with limitations  
**Output boundary:** `build/opencode-image/diagnostics-mobile-2026-12-23/`  
**Reference:** 3 cam opencode `diag.v1` schema and orchestration/manual-action contracts  
**Product integration:** not performed

## Result

Created a dependency-free JavaScript mobile diagnostic runner and standalone
responsive UI fixture. The runner emits the Cam 3 report and step fields,
status/category/evidence vocabulary, and summary counts. It includes a safe
read-only synthetic suite, individual steps, bounded reconnect, retry with
attempt history, finite timeout, stop, manual pause/confirmation/skip,
resource ownership, and local JSON/TXT export with redaction.

The explicit gate requires `MYLO_DIAGNOSTIC_BUILD === true`, or both
`MYLO_DEVELOPMENT === true` and `?diagnostic=1`. A query string alone does not
enable the page. The standalone fixture has no ordinary-navigation link.
Product route `/debugging-mobile` is deliberately not wired: `web/` is outside
this package's ownership. Integration must consume the runner behind the
compile-time diagnostic gate.

Browser inspection opened the standalone HTML directly with the gate closed;
only the unavailable notice was visible, with no controls, step list or console
errors. This workspace-file preview cannot emulate the development build
setting, a phone viewport, Safari, camera Wi-Fi or production routing.

## Cam 5 review correction · 4 cam opencode → 5 cam opencode

Both scripts previously excluded `seal.ps1`, leaving 11 entries for 12 files.
Retained and included `seal.ps1` for reproducible offline manifest generation.
Only the root `SHA256SUMS.txt` is excluded. The package contains 13 files
including the manifest. Both scripts enumerate hidden files and subdirectories.
Verification checks inline JavaScript via stdin to preserve the file inventory.
Run `powershell -NoProfile -ExecutionPolicy Bypass -File .\verify.ps1` directly
on receipt. Regenerate with `seal.ps1` only after intentional packaging changes.
The diagnostic runtime, `diag.v1`, fixtures, specification and matrix are unchanged.

## Verification

Command:

```text
node browser-tests.js
```

Result: exit `0`; **56 checks PASS**. The tests load Cam 3's read-only
`DIAGNOSTIC-SCHEMA.json` and validate all required report and step fields,
allowed enum values, summary shape, and Cam 3-approved extension fields. They
also cover the explicit gate, ordered safe suite, manual pause and continuation,
hardware evidence remaining blocked, JSON/TXT export, redaction, retry history,
bounded reconnect, finite timeout, stop during an in-flight action, and
resource lease retention until the action settles.

Node syntax checks and JSON parsing are included in `verify.ps1`. No package
installation, Python runtime, CDN, external URL, browser automation service, or
network access is needed.

## Manual and hardware boundary

Touch target review is a browser/UI observation and remains a manual check for a
real phone. iOS download/save and Safari recovery after camera Wi-Fi loss use
`evidence: hardware` and `requires_hardware: true`; the browser runner blocks
them before showing confirmation controls. `MOBILE-DIAGNOSTIC-MATRIX.csv`
records all scenarios and current limitations.

Synthetic adapter data does not prove real camera Wi-Fi, HTTP/API behavior,
catalog contents, JPEG bytes, speed, iOS download behavior, Safari reconnection,
device memory/timing, or physical hardware. No camera, USB/COM, Wi-Fi, SD or
firmware was used. No product files, candidate-v4, or other Cam output folders
were changed.

## Safety and integration notes

All provided actions are read-only synthetic reads. The package has no write,
delete, settings mutation, recovery, shell, or arbitrary-command action. UI text
from reports is HTML-escaped. Export redaction is defense in depth; free-form
manual observations are not accepted by the UI.

`fetchAdapter` can bind future product reads to `fetch`, but product endpoint
paths and camera behavior have not been invented here. The later integrator
must supply an adapter, preserve same-origin/session policy, wire the direct
route behind the diagnostic build setting, omit it from normal navigation and
production builds, and keep hardware-only steps blocked until a separately
authorized hardware-capable runner exists.

## Files

- `mobile-diagnostic.js` — diag.v1 runner, gate and synthetic adapter.
- `fetch-adapter.js` — optional injected-fetch, same-origin GET-only adapter;
  product routes still require owner integration.
- `seal.ps1` — deterministic package manifest regeneration.
- `index.html`, `mobile-diagnostic.css` — standalone gated mobile UI fixture.
- `browser-tests.js` — Node browser-style contract and orchestration tests.
- `fixtures/` — synthetic adapter and partial report examples.
- `MOBILE-DIAGNOSTIC-SPEC.md` — runtime and integration contract.
- `MOBILE-DIAGNOSTIC-MATRIX.csv` — host/browser/manual/hardware matrix.
- `verify.ps1` — reproducible syntax, fixture, matrix and manifest verification.
- `SHA256SUMS.txt` — package digest manifest, excluding itself.

The shared working tree already contained unrelated dirty changes before this
task. Branch and HEAD were preserved. The only created and modified paths for
this task are inside the assigned Cam 4 output directory.
