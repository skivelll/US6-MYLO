# diag.v1 orchestration contract

## Ownership

This reference package is owned by **3 cam opencode** and is isolated under
`build/opencode-usb/diagnostics-core-2026-12-23/`. Cam 2 and Cam 4 consume the
schema and logical report vocabulary. Product integration belongs to a later
1 cam codex task.

## Python API

```python
from diagnostic_core import DiagnosticRun, Step, ResourceOwner

run = DiagnosticRun(
    steps=[Step(id, title, description, category, evidence, expected, action)],
    resource="diagnostics",
    owner=ResourceOwner(),
    timeout_s=10.0,
    reconnect_limit=2,
    reconnect=adapter,
)
report = run.run(safe_only=True)
run.stop()
run.confirm_manual("manual.step")
run.skip_manual("manual.step")
run.retry("read.step")
run.save_intermediate("partial.json")
```

`action` receives `StepContext`, which exposes `check_cancelled()` and
`reconnect_bounded()`. An action is an injected Python callable. The core does
not execute shell commands, open ports, access network resources, or choose a
filesystem path.

Every exported step has the fields from `DIAGNOSTIC-SCHEMA.json`: `id`,
`title`, `description`, `category`, `evidence`, `expected`, `actual`, `status`,
timestamps, duration, error fields, manual fields, retry/destructive/hardware
flags, `evidence_data`, and optional `attempts`. The report identifier is
`mylo.diagnostic.report.v1`.

## Behavior

- `run()` owns one named resource. A second run with that resource raises
  `RESOURCE_BUSY` and cannot start.
- Each action runs with a finite timeout. Cooperative actions should observe
  `StepContext.check_cancelled()`. A non-cooperative timed-out action keeps the
  resource owned until its thread exits; this prevents an unsafe overlap.
- `stop()` preserves completed and pending records and marks the active
  cooperative step `cancelled`.
- `retry()` retains the previous failure in `attempts` and executes a fresh
  attempt under the same resource owner.
- `reconnect_bounded()` records every attempt and fails with
  `RECONNECT_EXHAUSTED` after the configured limit.
- Manual steps pause at `manual_required`; only `confirm_manual()` or
  `skip_manual()` advances them. Manual instruction text is Russian by default.
- `save_intermediate()` writes the current redacted JSON report locally.
- `export_json()` is the machine-readable output; `export_text()` renders the
  same run ID, build identity, timestamps, order, statuses, durations, errors
  and manual observations.

## Safety

`ConnectionAdapter` defines injected connect/disconnect/reconnect lifecycle;
`CatalogAdapter` exposes catalog, thumbnail, original and checksum reads.
Neither protocol implements a product transport. `safe_steps(adapter)` creates
only read-only discovery, status and catalog steps. Destructive steps require
`TestDataCapability(dataset_id, allowed_actions)` and an exact confirmation string:

`<dataset_id>|<step_id>|<step.expected>`

Hardware category/evidence and `requires_hardware=true` are always blocked in
this host core. Host fixtures cannot produce hardware evidence. Redaction
removes secret fields, secret assignments, paths, command-like strings and
unsupported object values. Reports contain no command to execute.

The reference emits optional `read_only` and `idempotent` fields to make
safe-suite eligibility explicit. Consumers may omit them while retaining the
shared required fields. Retry is allowed only when both are true.

## Compatibility for Cam 2 and Cam 4

Use the exact enum values in the shared contract. Keep `schema` equal to
`mylo.diagnostic.report.v1`; preserve step order and existing step meanings.
Optional step IDs may be added. New optional fields must be documented in the
consumer report and must not replace the required fields. JavaScript consumers
should mirror the JSON shape, status names, redaction boundary, manual pause,
bounded reconnect and report exports.
