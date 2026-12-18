# USB Charge Monitor Supervisor Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Extend the existing USB charge monitor to keep complete per-session evidence, detect verified charge completion and observable faults, pause once on unsafe charge conditions, and notify the owner of the outcome.

**Architecture:** Keep `hardware/power_20261209/usb_charge_monitor.py` as the entry point. Add pure standard-library parsers/classifiers that can be imported for offline unit tests, then use them in the existing single-owner serial loop to write session artifacts, issue only allow-listed commands, and finalize a machine-readable summary.

**Tech Stack:** Python 3, standard library, existing `pyserial` for the live serial connection; `unittest` for offline tests.

**Spec:** `docs/superpowers/specs/2026-12-18-usb-charge-monitor-supervisor-design.md`

## Global Constraints

- Identify the camera by USB VID/PID and serial `1051DB40509C`, never by a fixed COM number.
- Never flash, reset, alter charger settings, or automatically start/resume charging.
- On a relevant non-completion safety/control error, send at most one `p` pause command and record whether the firmware confirms a safe hold.
- Only accept the explicit serial commands `i`, `p`, `v`, and `s`; do not terminate unrelated PC processes.
- Preserve raw serial bytes and decoded text; never call timer, LED, zero-current, or estimated percentage alone a verified completion.
- Completion requires `CHARGE_END result=3`, register `0x0b` charge status `3`, valid/fresh end evidence, valid fault data with no current fault, and verified hold. Retain the preceding `UsbChargeState::Complete` (`4`) transition with inactive verified control; require subsequent fresh `POWER charge=1` (`ChargeState::Held`) without a current fault and `POWER_REGS` with register `0x03` CHG and `0x07` watchdog bits clear.
- Use only standard-library additions; temperature at the battery cell is not available from this hardware.

## Review Focus

- A malformed or incomplete `CHARGE_END` must never be reported as verified completion; test every required completion field, and check CHG/watchdog bits only in a subsequent `POWER_REGS` line because `CHARGE_END` captures the pre-stop register state.
- A stale/invalid measurement, current fault, or unverified control must request pause once and must not produce a successful-completion summary; test all three.
- USB/serial loss during a pause request must preserve evidence and state that the hold could not be confirmed; test disconnected-port classification and summary.
- Unrelated firmware diagnostic errors must be logged without being mistaken for charge completion or indiscriminately treated as charger faults; test event severity and terminal/non-terminal classification.
- Repeated identical status lines must not create repeated pause commands or notifications; test event de-duplication.

---

### Task 1: Pure serial event parsing and classification

**Files:**
- Modify: `E:/US6CAM/hardware/power_20261209/usb_charge_monitor.py`
- Create: `E:/US6CAM/hardware/power_20261209/test_usb_charge_monitor.py`

**Interfaces:**
- Produce `parse_fields(line: str) -> dict[str, str]` for whitespace-separated `key=value` records.
- Produce `classify_line(line: str) -> dict[str, object]` returning event kind, severity, terminal flag, and any completion verification result without serial I/O.
- Keep serial imports and monitor startup behind `main()` so the test module imports without opening a port.

- [x] Add `unittest` cases for each `CHARGE_END` acceptance field: result `3`, `(REG0B >> 3) & 3 == 3`, `valid=1`, `adc_fresh=1`, `fault_valid=1`, `fault_current=00`, and `verified_hold=1`. Require subsequent `POWER_REGS` values with `REG03` CHG bit clear and `REG07` watchdog bits clear.
- [x] Assert that independently removing or falsifying any required field rejects completion and returns a concrete reason.
- [x] Add status-line cases for `POWER_CONTROL_FAILURE`, power error, nonzero `fault_current`, USB charge states `6`/`7`, serial errors, unexpected boot-ID change, and generic unrelated firmware diagnostics; only charge-safety events classify as terminal.
- [x] Run `python -m unittest -v test_usb_charge_monitor` from `E:/US6CAM/hardware/power_20261209`; tests must pass without an attached camera.
- [x] Implement the smallest pure parsing/classification helpers and a guarded script entry point; rerun the same test command.

### Task 2: Session evidence, pause-on-error, and local notifications

**Files:**
- Modify: `E:/US6CAM/hardware/power_20261209/usb_charge_monitor.py`
- Modify: `E:/US6CAM/hardware/power_20261209/test_usb_charge_monitor.py`

**Interfaces:**
- The monitor creates a new timestamped session directory under `usb_charge_sessions/` for every invocation.
- Each session contains append-only `serial_raw.bin`, timestamped `serial.log`, `events.jsonl`, `serial_commands.txt`, and finalized `summary.json`.
- Expose one session-finalization function used by success, terminal error, Ctrl+C, and serial failure paths.

- [x] Add fake-port/temporary-directory tests proving byte-exact raw capture, complete decoded lines, status polling every five seconds, and a per-invocation summary with final reason and artifact paths.
- [x] Test that verified completion retains a preceding state `Complete` (`4`) transition and waits for fresh held/no-current-fault power status and disabled CHG/watchdog registers after `CHARGE_END`; state `Paused` (`5`) must never be presented as completion.
- [x] Test that safety/control faults issue exactly one `p`, log acknowledgement or lack of confirmation, notify once, and stop; generic diagnostics remain logged and non-terminal.
- [x] Test USB/port loss and Ctrl+C finalization: flush evidence, release serial ownership, and never claim the charger was paused when no acknowledgement arrived.
- [x] Add console plus Windows audible/modal notification for verified completion and terminal errors, with a console fallback if notification is unavailable; ensure a notification cannot stall serial capture.
- [x] Run `python -m unittest -v test_usb_charge_monitor`; then run a short fake-serial end-to-end session and inspect all generated artifacts before using the physical camera.

## Self-review

- Spec coverage: unique evidence directory, raw/text/event/summary artifacts, line parsing, strict completion evidence, one-shot pause on safety errors, local alerting, safe serial-loss handling, and no automatic charging controls are covered in Tasks 1 and 2.
- Review focus is mapped to parser tests and fake-port session tests in the owning tasks.
- The implementation and tests are versioned as `tools/usb_charge_monitor.py` and `tools/test_usb_charge_monitor.py`. Run `python -m unittest discover -s tools -p test_usb_charge_monitor.py` from the repository root for offline verification. For live monitoring, pass `--root` with the external hardware evidence directory so session artifacts stay outside Git. The original local entry point is retained under `E:/US6CAM/hardware/power_20261209`.
