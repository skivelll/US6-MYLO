# Mobile diagnostics · diag.v1

**Owner:** 4 cam opencode  
**Package:** `build/opencode-image/diagnostics-mobile-2026-12-23/`  
**Reference:** Cam 3 `DIAGNOSTIC-SCHEMA.json`, `ORCHESTRATION-CONTRACT.md`, `MANUAL-ACTION-CONTRACT.md`  
**Status:** isolated browser/host implementation; product integration not performed

## Runtime and route boundary

`index.html` is a standalone integration fixture. It has no ordinary-navigation
link. `mobile-diagnostic.js` is dependency-free and exposes `MyloMobileDiagnostic`.
The UI renders only when `MYLO_DIAGNOSTIC_BUILD === true`, or when the host
explicitly sets `MYLO_DEVELOPMENT === true` and the URL contains
`?diagnostic=1`. A query parameter alone never opens the page. The product
route `/debugging-mobile` must be added by a later integration owner behind the
same compile-time gate; `web/` is outside this package's ownership.

No Python, CDN, external font, network analytics or other internet dependency is
used. The default adapter is synthetic. Product integration must inject an
adapter through the runner options. The optional `FetchAdapter` demonstrates
injected `fetch` with same-origin, credentialed GET-only requests, no-store
caching, redirect rejection and finite abort timeout. Its default route names
are placeholders; the integration owner must provide actual product endpoints.
This package does not send camera requests by default.

## diag.v1 compatibility

Report `schema` is `mylo.diagnostic.report.v1`. Each step has every required
Cam 3 field: `id`, `title`, `description`, `category`, `evidence`, `expected`,
`actual`, `status`, `started_at`, `finished_at`, `duration_ms`, `error_code`,
`error_message`, `manual_instruction`, `manual_confirmation`, `retryable`,
`destructive`, `requires_hardware`, and `evidence_data`. The report has build,
run ID, timestamps, status, ordered steps, manual observations, errors, and the
seven required summary counts. Optional extension fields `attempts`,
`read_only`, and `idempotent` are documented by Cam 3 and are included.

Statuses, categories and evidence names match diag.v1 exactly. Step IDs are
consumer-specific and listed in `MOBILE-DIAGNOSTIC-MATRIX.csv`.

## Safe run behavior

The default suite reads site/API state, catalog, gallery, thumbnail, original
and processed-image metadata, sequential requests, integrity-availability,
latency,
presets, rotation and read-only settings. Retry and reconnect use bounded
attempt counts. Each step has a finite timeout. Stop prevents later steps from
starting; an already running adapter call is allowed to settle before its
resource lease is released. A timed-out non-cooperative call keeps the lease
until it settles, preventing overlapping runs against a shared adapter.

Manual instructions are Russian and pause the ordered suite with
`manual_required`. Touch-target confirmation records only that the owner
confirmed the instruction. iOS download/save and Safari-after-Wi-Fi checks have
`evidence: hardware` and `requires_hardware: true`; this browser runner blocks
them before showing confirmation controls. Host/browser fixtures cannot pass
physical hardware requirements. Safe manual steps can be skipped with status
`skipped`.
The integrity-availability step passes when fixture image bytes are absent while
recording `checked: false`; it does not claim a digest was verified.

The current synthetic fixtures are read-only. There are no write, delete,
settings-mutation, recovery, shell or arbitrary-command actions. Retry rejects
non-retryable and destructive steps. Export redacts secret-like fields and
values; users cannot enter free-form observations in the UI.

## UI and export

The mobile layout uses viewport-relative sizing, a minimum 48 px button target,
status text, purpose, expected/actual result, elapsed time, errors and manual
instructions. `online`/`offline` events update the connection indicator. JSON
and text exports are generated locally from the current report.

The route is intentionally not wired into production. Physical camera Wi-Fi,
device API compatibility, actual iOS share/download behavior and Safari recovery
remain untested until separately authorized integration and hardware work.
