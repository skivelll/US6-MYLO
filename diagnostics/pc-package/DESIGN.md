# PC diagnostic package design · diag.v1

**Owner:** 2 cam opencode  
**Input:** `build/opencode-plan/diagnostics-next-2026-12-23/PLAN.md`, `FILE-OWNERSHIP.csv`, `DIAGNOSTIC-CONTRACT.md`; Cam 3 core package  
**Status:** design for owner review; implementation has not started

## Intent

Provide a host-only, directly addressable `/debugging-pc` diagnostic page and Python runner for MYLO Studio development checks. The package is isolated under this directory. Product sources, candidate-v4 and other chats' outputs remain read-only. A host fixture can show only host evidence; it cannot pass a hardware step.

## Goals

- Use Cam 3's `DIAGNOSTIC-SCHEMA.json`, `diagnostic_core.py`, and `adapters.py` unchanged. Emit `mylo.diagnostic.report.v1` with the exact diag.v1 step fields and enums.
- Require an explicit diagnostic/development gate (`MYLO_DIAGNOSTIC_BUILD=1`) for the direct page and its API. The page is absent from normal navigation.
- Provide a synthetic read-only suite, individual step runs, stop, retry with preserved attempts, finite timeouts, manual-required steps, and matching JSON/TXT exports.
- Represent requested scenarios with Russian descriptions. Use host fixtures for deterministic discovery, catalog, thumbnail/original reads, integrity, local-fixture throughput, reopen, immutability, resync, conflict and synthetic disconnect checks. Use manual or blocked status where a real host capability is absent.
- Keep synthetic mutation scenarios scoped to package fixtures. They remain blocked by default and can be authorized only with Cam 3's exact dataset/action/effect confirmation protocol.
- Record command results and separate host, browser and hardware evidence in reports and matrices.

## Non-goals and safety boundary

- No camera, USB/COM, Wi-Fi, SD, charging, firmware, product transport or hardware access.
- No integration into product routes or ordinary navigation; no edits to product files or candidate-v4.
- No deletion/overwrite of original fixture bytes, product data, settings changes, recovery, arbitrary command execution, or unbounded filesystem paths.
- No claim that browser or synthetic tests establish physical behavior.
- Filters, splash and sounds are included only as host-visible/manual checks supported by existing behavior; unsupported checks stay `manual_required` or `blocked` with the reason recorded.

## Approaches considered

1. **Static page only.** It would avoid a server seam but cannot implement runner lifecycle, exports, timeout or retry; rejected because it misses the requested behavior.
2. **Modify the product desktop server.** It would put the feature on the existing app directly, but ownership explicitly forbids `desktop/app.py`, product transports and root tests; rejected.
3. **Chosen: package-local loopback server and UI.** A standard-library Python server gates `/debugging-pc` and diagnostic APIs, calls the unchanged Cam 3 core through injected package adapters, and serves local static assets. This supplies a testable route and runner while keeping all writes inside the package's synthetic fixture area.

## Interfaces and verification seams

- Core seam: `DiagnosticRun`, `Step`, `ResourceOwner`, `TestDataCapability`, `export_json`, and `export_text` imported from the Cam 3 package by a fixed repository-relative path. Do not copy or modify the core.
- Adapter seam: package-owned synthetic adapter implements read-only discovery/status/catalog/thumbnail/original/checksum operations; no transport constructor or network/device API is available to it.
- HTTP seam: loopback handler serves only exact package assets and named diagnostic endpoints; gate-off requests return not-found/disabled responses. No arbitrary path, command or file export path comes from a client.
- UI seam: direct route, visible gate/build identity, step selection/run/stop/retry/manual actions, redacted JSON/TXT download. No ordinary-navigation link is created.
- Test seams: Python unit tests for scenarios, policy and diag.v1 validation; HTTP integration tests against a loopback server; browser smoke against the enabled route when browser tooling is available. Hardware behavior is explicitly outside all package tests.

## Implementation calls

- Use `http.server` and standard-library HTML/CSS/JavaScript so no dependency installation or product build is needed.
- Configure the gate only from the process environment; a URL parameter or browser request cannot enable it.
- Store runtime/export outputs only under a newly created package-owned runtime directory with generated filenames. Never accept an arbitrary client path.
- Safe suite starts with all actions read-only. A retry is exposed only for failed, idempotent, read-only steps, as required by Cam 3 core.
- Mutation examples use only a named synthetic dataset and Cam 3's capability confirmation string. The page presents the exact effect; no mutation action runs on initial load or in the safe suite.
- `REPORT.md` will call the package `host-only` until actual browser evidence is collected, and will retain a separate hardware-open list.

