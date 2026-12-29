# Cam 3 diagnostic core report

**Role:** 3 cam opencode  
**Status:** READY FOR CAM5 REVIEW  
**Scope:** shared `diag.v1` schema, Python orchestration core, injected adapter contracts, fixtures and host tests.

## Result

Created an isolated reference package in
`build/opencode-usb/diagnostics-core-2026-12-23/`. The package implements
finite timeout, cooperative cancellation, safe stop, retry with preserved
attempts, bounded reconnect with per-attempt evidence, duplicate-run resource
ownership, manual confirmation/skip, partial JSON checkpoints, JSON/TXT export,
redaction and restricted-action blocking.

The safe suite is read-only. Destructive actions require a scoped synthetic
`TestDataCapability` and exact effect confirmation. Hardware evidence is always
blocked by this host core, so no host fixture can claim camera, USB/COM, Wi-Fi,
SD, charging or firmware success.

## Exact verification

Command, from the isolated output directory:

```text
set PYTHONDONTWRITEBYTECODE=1 && python -B -m unittest discover -s tests -v
```

Exit code: **0**. Result: **16 tests, 16 PASS**. The suite covers schema
validation, ordered safe suite, timeout, cancellation, non-cooperative timeout
resource retention, retry history, bounded reconnect, lost connection,
duplicate start, manual confirmation and skip, destructive blocking and exact
capability confirmation, redaction, JSON/TXT export, partial results, ordering
and hardware evidence blocking.

## Cam 5 correction

Cam 5 identified two unlisted transient Python bytecode files under
`__pycache__/`:

- `__pycache__/diagnostic_core.cpython-312.pyc`
- `__pycache__/schema_validation.cpython-312.pyc`

Both files are generated runtime artifacts created by Python imports. They are
not part of the autonomous source package and Python runs correctly without
them. They were deleted together with the now-empty `__pycache__/` directory.
No `.pyc`, cache or temporary files remain in the package. `SHA256SUMS.txt`
was regenerated after deletion and covers every remaining package file while
excluding its own manifest line.

No hardware or network command was run. No browser, camera, USB/COM, Wi-Fi,
real SD, charging, firmware build, flash or candidate build was used.

## API for Cam 2 and Cam 4

- Consume `DIAGNOSTIC-SCHEMA.json` as the reference schema.
- Keep report schema `mylo.diagnostic.report.v1`.
- Preserve the step fields, status/category/evidence enums and report summary.
- Use `ORCHESTRATION-CONTRACT.md` for Python behavior and the equivalent
  JavaScript behavior.
- Use `MANUAL-ACTION-CONTRACT.md` for Russian manual prompts, explicit
  confirmation and hardware boundary.
- Consumer-specific step IDs may be added as optional extensions and must be
  documented in the consumer report.

## Ownership boundary

Only this directory was written for this task. Root product files, UI, web,
desktop transport, firmware, include, simulator, candidate-v4, and Cam 2/4/5
output directories were not edited. Product integration is a later task owned
by 1 cam codex.

The shared tree was already dirty before this work. Branch and HEAD were
preserved: `opencode/mylo-studio-autonomous`,
`f570d307bc4ea7d0c258281db8dcfd8d3caa7230`. No commit, publish, reset, clean,
stash, merge or hardware action was performed.

## Included files

The complete file list and SHA-256 values are in `SHA256SUMS.txt`; the manifest
excludes itself as required. After the Cam 5 correction, the package contains
14 actual files and 13 manifest entries: schema, contracts, Python
core/adapters/validator, synthetic fixtures, tests, matrix, report, evidence
and the manifest.

## Limitations and next integration

The core uses injected callables and does not implement product transport,
desktop UI, mobile UI, browser routing or hardware adapters. A later integrator
must wire adapters behind the diagnostic build gate, keep diagnostic routes out
of ordinary navigation, and preserve the restricted-operation policy. Cam 5
should independently review schema compatibility, redaction, resource release
after non-cooperative timeout, and the absence of arbitrary execution.
