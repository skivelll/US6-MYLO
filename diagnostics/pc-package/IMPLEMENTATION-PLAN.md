# PC diagnostics implementation plan

> Implement in this isolated package only. Work in small test-first slices. No commits are authorized.

**Goal:** Deliver a gated, host-only `/debugging-pc` UI and Python runner compatible with Cam 3 diag.v1.

**Architecture:** A package-local standard-library loopback server serves a direct route and named APIs only when `MYLO_DIAGNOSTIC_BUILD=1`. A package synthetic adapter supplies host evidence to the unchanged Cam 3 core; static UI and fixtures remain inside this output directory.

**Spec:** `DESIGN.md`, plus `build/opencode-plan/diagnostics-next-2026-12-23/DIAGNOSTIC-CONTRACT.md` and Cam 3's `ORCHESTRATION-CONTRACT.md`.

## Global constraints

- Do not modify product source, candidate-v4, or another chat's output.
- Use schema `mylo.diagnostic.report.v1`, Cam 3's exact step fields and status/category/evidence names.
- Safe suite is read-only; every action has a finite timeout and cancellation path.
- Retry preserves the previous attempt and is restricted to idempotent read-only actions.
- Hardware steps remain blocked; a host fixture cannot yield hardware evidence.
- Destructive steps remain blocked without a scoped synthetic test-data capability and exact confirmation.
- No arbitrary commands, client-selected filesystem paths, device/network access, deletion, settings mutation or recovery.
- Normal navigation receives no diagnostic link; route and API require the explicit environment build gate.

## Files

- `app.py`: package-local loopback HTTP server, route/API allowlist and environment gate.
- `runner.py`: exact-path Cam 3 core import, synthetic adapter, ordered PC step definitions, individual execution and report handling.
- `static/debugging-pc.html`, `.css`, `.js`: standalone direct-route interface; no normal-navigation integration.
- `fixtures/`: synthetic catalog/photo metadata and report JSON/TXT examples. Runtime test copies stay under package-local `runtime/` and are not committed as generated output.
- `tests/test_runner.py`: step coverage, safe suite, timeout/stop/retry/manual/blocked action and export behavior.
- `tests/test_http.py`: gate-on/off, route/API allowlist, no navigation-link and safe export behavior.
- `tests/test_browser_smoke.cjs`: browser/UI smoke when a supported installed browser runner is available; otherwise document as not run and keep the host HTTP/UI contract tests.
- `README.md`, `REPORT.md`, `PC-DIAGNOSTIC-MATRIX.csv`, `REPORT-FIXTURES/`, `SHA256SUMS.txt`: usage, evidence, requested scenario matrix, export examples and final package manifest.

## Tasks

### Task 1 — diag.v1 PC runner and synthetic host scenarios

1. Write tests first for the ordered scenario IDs, Russian titles/descriptions, read-only safe suite and host-only evidence. Include discovery, catalog, thumbnails, originals, integrity, local transfer speed, local import verification, edit/export/reopen fixture verification, original immutability, resync, conflict and synthetic disconnect. Mark unsupported filter/splash/sound checks manual-required with Russian instructions; define any hardware-only variant as blocked.
2. Verify tests fail before `runner.py` exists.
3. Implement the synthetic adapter and step factory against the unchanged Cam 3 `Step`/`DiagnosticRun` APIs. No product transport or arbitrary path inputs.
4. Add tests for individual step selection, finite timeout, stop/partial results, retry attempt retention, manual confirmation/skip, hardware blocking, and destructive sandbox actions blocked by default. Test exact scoped confirmation only on a synthetic disposable copy and verify the fixture original's SHA stays unchanged.
5. Implement thin runner operations around Cam 3 core; do not duplicate its schema or orchestration.
6. Run `python -B -m unittest discover -s tests -v`; record count, output log and exit code.

### Task 2 — diagnostic-gated package HTTP route and exports

1. Add failing HTTP tests for gate disabled (route and APIs unavailable), gate enabled (direct `/debugging-pc` served), unknown paths rejected, and no ordinary navigation page/link created.
2. Implement loopback-only standard-library server, fixed asset/API routing, JSON body size limits and server-generated export names within package-owned `runtime/`.
3. Add tests for run-all safe suite, one-step run, stop, retry, manual confirm/skip, JSON/TXT exports and no arbitrary client path or command accepted.
4. Verify HTTP outputs against Cam 3's schema and ensure reports contain no secret/path/command values.
5. Run the complete Python suite and record exact exit code.

### Task 3 — PC diagnostic page and browser verification

1. Add a failing UI/HTTP smoke assertion that page content has the direct route label, diagnostic build identity, requested controls and no ordinary-nav link.
2. Implement Russian UI strings, ordered scenario list, status/duration/expected/actual view, run/step/stop/retry/manual actions, and JSON/TXT downloads. Disable unavailable/destructive actions until exact synthetic authorization is supplied.
3. Add interaction tests for gate-off handling, status rendering, stop, manual pause and export controls using installed browser tooling if available. Do not install dependencies; if no browser runner is present, report that fact and preserve HTTP + static UI smoke evidence.
4. Run all available host/browser tests; save report fixtures and command logs in the package.

### Task 4 — package report and final integrity boundary

1. Produce README, final report, PC matrix, JSON/TXT report fixtures, and file inventory. Separate host, browser and hardware evidence; list all manual-required and blocked steps.
2. Generate `SHA256SUMS.txt` over stable package files only (exclude manifest itself, `.git`, `__pycache__`, generated runtime files and transient caches); verify every row.
3. Recheck root branch/HEAD and dirty baseline; compare protected product source SHA set and candidate-v4 20-entry manifest against their initial records.
4. Run final Python and available browser checks after the last source edit, then regenerate and verify the manifest. Do not commit, publish, switch branches, clean, reset, stash, merge, connect hardware or flash firmware.

## Review focus

- Gate bypass through a query/header/API request: test that only process environment enables route and API.
- Export path traversal or arbitrary file access: test generated filename/path allowlist and reject client path input.
- Synthetic mutation mistaken for product safety: test default blocked state, exact synthetic capability and unchanged fixture original SHA.
- Timeout worker continuing after timeout: verify Cam 3 ownership/cancellation behavior is retained and no overlapping retry starts while the worker remains active.
- Report leakage or false evidence: test redaction and verify browser/host evidence never marks hardware steps passed.

