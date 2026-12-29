# MYLO PC diagnostic package

This package is the isolated host-only implementation owned by **2 cam opencode**. It provides the gated `/debugging-pc` route and consumes **3 cam opencode**'s `diag.v1` schema and Python core without changing that core or the product desktop application.

## Start the diagnostic page

From this directory, enable the diagnostic/development gate for the process and start the loopback server:

```powershell
$env:MYLO_DIAGNOSTIC_BUILD = "1"
python -B app.py
```

Open `http://127.0.0.1:8765/debugging-pc`. The route is direct-address only and has no ordinary-navigation link. Without `MYLO_DIAGNOSTIC_BUILD=1`, the route and APIs return `404`.

## Safety boundary

- The adapter contains only package-owned synthetic records. It has no camera, USB/COM, Wi-Fi, SD, firmware, network transport, arbitrary command or product-file API.
- The safe suite is read-only. Edit/export sandbox actions remain blocked until the page receives the exact dataset, step and expected-effect confirmation.
- Confirmed sandbox writes are made under `runtime/sandbox/` and use generated names. Fixture originals remain in memory and their SHA-256 values are checked by tests before and after the operation.
- Delete, overwrite, settings mutation, recovery and hardware actions are unavailable.
- Host and browser results cannot establish physical hardware behavior.

## API surface

The server accepts only these package-owned paths:

| Method | Path | Purpose |
|---|---|---|
| GET | `/debugging-pc` | Direct gated page |
| GET | `/debugging-pc/api/status` | Current report and worker state |
| GET | `/debugging-pc/api/report` | Current diag.v1 report |
| POST | `/debugging-pc/api/start` | Start the safe suite asynchronously |
| POST | `/debugging-pc/api/step` | Start one named step |
| POST | `/debugging-pc/api/stop` | Cooperative stop |
| POST | `/debugging-pc/api/retry` | Retry an eligible read-only idempotent step |
| POST | `/debugging-pc/api/manual/confirm` | Confirm a displayed manual step |
| POST | `/debugging-pc/api/manual/skip` | Explicitly skip a manual step |
| POST | `/debugging-pc/api/authorize-synthetic` | Exact scoped synthetic capability |
| POST | `/debugging-pc/api/export` | Server-generated JSON/TXT reports |

Client requests cannot choose a file path or execute a command. Downloads accept only server-generated `diag-<run_id>.json` and `.txt` names.

## Verification

```powershell
$env:PYTHONDONTWRITEBYTECODE = "1"
python -B -m unittest discover -s tests -v
python -B -m py_compile app.py runner.py
node --check static/debugging-pc.js
node tests/test_browser_smoke.cjs
```

The exact final evidence and limitations are in [REPORT.md](REPORT.md). The requested scenario mapping is in [PC-DIAGNOSTIC-MATRIX.csv](PC-DIAGNOSTIC-MATRIX.csv). Stable package hashes are in [SHA256SUMS.txt](SHA256SUMS.txt).

