# USB charge monitor supervisor

## Intent

Run one locally supervised observation session for the MYLO camera's natural SY6970 charge termination. Preserve enough evidence in the session directory for a later review without requiring the owner to describe serial events from memory.

## Goals

- Keep the existing `usb_charge_monitor.py` entry point and serial-number-based camera discovery.
- Create a distinct, timestamped session directory with complete raw serial bytes, decoded text, event notifications, and a machine-readable final summary.
- Recognize verified controller completion separately from timeout, manual pause, disconnect, stale telemetry, control failure, and charger faults.
- On a detected non-completion safety/control error, send one pause request, record whether the firmware confirmed `hold=1` and inactive charging, alert locally, and stop monitoring. If serial is lost, state clearly that software could not confirm a stop.
- Alert locally on verified completion and write a concise outcome that can be reviewed after the owner reports that monitoring ended.

## Non-goals and constraints

- Never flash, reset, change charger settings, or automatically resume/start charging. The owner explicitly resumes charging only after reviewing initial device state.
- Never terminate unrelated PC processes. A stop action is limited to a single camera pause request and ending this monitor.
- The monitor can only detect errors that firmware exposes in serial output. Battery-cell temperature is not measured by this board.
- Preserve every serial byte and decoded line before classifying events; do not treat a 100% voltage estimate, timer, LED, or zero current alone as controller completion.

## Approaches considered

1. **Extend the existing monitor (selected).** Reuse its port discovery and serial transport, add per-run evidence, line-based event classification, pause-on-error, and local alerts. This avoids competing serial owners and keeps the established entry point.
2. **Add a second observer.** Rejected because duplicated serial ownership risks port contention and splits evidence across tools.

## Design

Use only the Python standard library and the already installed `pyserial`. Each invocation creates a new session directory and writes append-only `serial.log`, byte-exact `serial_raw.bin`, timestamped `events.jsonl`, `serial_commands.txt`, `operator_commands.txt`, and finalized `summary.json`. Preserve partial serial lines in raw capture and flush completed lines for classification. Identify the camera by USB VID/PID and serial, not COM number. Do not start/resume charging on startup; accept only explicit, allow-listed operator commands. Do not toggle DTR/RTS after opening the port, to avoid resetting the board.

Treat completion as verified only when a `CHARGE_END` record says `result=3`, captured register `0x0b` has `(value >> 3) & 3 == 3`, the record is valid and has fresh ADC evidence, valid fault data with no current fault, and verified hold is true. `CHARGE_END` records the controller registers before the stop sequence; require a subsequent `POWER_REGS` record to show register `0x03` CHG disabled and register `0x07` watchdog disabled. Also require the `Complete` (`4`) state with inactive verified control and a fresh held `POWER` status after `CHARGE_END`, without a current fault. Firmware emits its completion transition before `CHARGE_TEST` and `CHARGE_END`; retain that Complete observation. The `i` response emits `POWER_RUNTIME`, `USB_CHARGE`, `CHARGE_TEST`, advisory records, `POWER`, then `POWER_REGS`. The post-termination power status must report `charge=1` (`ChargeState::Held`), `hold=1`, and `fault_current=00`. `UsbChargeState` uses a separate enum: Complete is `4`, Paused is `5`. Do not infer success from Paused or from the completed diagnostic test result alone.

For a fault, unverified control/hold, unexpected timeout or pause, USB loss, serial/I/O failure, or unexpected firmware reboot, request pause at most once if the camera link remains available. Record request, a fresh successful firmware pause acknowledgement, subsequent held/inactive verified state, held power status, CHG/watchdog-disabled registers, and any failure to obtain confirmation. Notify with a Windows-native audible/modal alert and console output; launch the modal alert asynchronously so it cannot block serial capture. After terminal classification, preserve already-read bytes and complete lines, flush files, write the summary, release the port, and exit. Ctrl+C and monitor I/O failures also finalize evidence without pretending that charging was stopped.

## Open to the implementer

Choose a clear timestamped session-folder name and make summary fields stable and easy to inspect. Add focused local tests for log parsing and terminal classification without opening a serial port.
