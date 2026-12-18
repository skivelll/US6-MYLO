"""Observe MYLO USB charging and preserve a complete evidence bundle per run."""

import argparse
import codecs
import datetime
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path


CAMERA_SERIAL = "1051DB40509C"
STATUS_INTERVAL_SECONDS = 5
POWER_TIMEOUT_SECONDS = 20
PAUSE_TIMEOUT_SECONDS = 4
COMMANDS = frozenset(("i", "p", "v", "s"))
REGISTER_FIELDS = frozenset(("0b", "03", "07", "0e"))
CURRENT_FAULT_RE = re.compile(r"\bfault_current=(?!00\b)[0-9a-fA-F]{2}\b")
SERIAL_FAILURE_RE = re.compile(r"\b(?:SERIAL_ERROR|SERIAL_EXCEPTION|PORT_ERROR)\b")
UNRELATED_ERROR_RE = re.compile(r"(?:^|[\s_])(?:failed|failure|error|fault|rejected)(?:$|[\s_])", re.IGNORECASE)


def parse_fields(line: str) -> dict[str, str]:
    """Parse whitespace-separated key=value fields from a firmware record."""
    return dict(re.findall(r"([^\s=]+)=([^\s]+)", line))


def _register(fields: dict[str, str], name: str) -> int | None:
    value = fields.get(name)
    if not isinstance(value, str) or re.fullmatch(r"[0-9a-fA-F]{2}", value) is None:
        return None
    return int(value, 16)


def _completion_failures(fields: dict[str, str]) -> list[str]:
    failures = []
    if fields.get("result") != "3":
        failures.append("controller_result_not_completed")
    status = _register(fields, "0b")
    if status is None or (status >> 3) & 3 != 3:
        failures.append("CHRG_STAT_not_complete")
    if fields.get("valid") != "1":
        failures.append("end_registers_invalid")
    if fields.get("adc_fresh") != "1":
        failures.append("end_ADC_not_fresh")
    if fields.get("fault_valid") != "1":
        failures.append("current_fault_not_valid")
    if fields.get("fault_current", "").lower() != "00":
        failures.append("current_fault_present_or_unknown")
    if fields.get("verified_hold") != "1":
        failures.append("charge_hold_not_verified")
    return failures


def classify_line(
    line: str,
    expected_boot_id: str | None = None,
    charging_active: bool = False,
) -> dict[str, object]:
    """Classify one firmware line without serial or filesystem access."""
    stripped = line.strip()
    if "CHARGE_END " in stripped:
        stripped = stripped[stripped.index("CHARGE_END "):]
    event: dict[str, object] = {
        "kind": "diagnostic",
        "severity": "info",
        "terminal": False,
        "reason": "firmware_diagnostic",
    }

    if not stripped:
        event.update(kind="empty", reason="empty_line")
        return event

    if stripped.startswith("CHARGE_END "):
        fields = parse_fields(stripped)
        if fields.get("result") not in ("2", "3"):
            return dict(classify_line("CHARGE_TEST result=" + fields.get("result", "invalid")),
                        terminal=True, severity="error", reason="charge_end_failure", fields=fields,
                        completion_verified=False, completion_failures=["controller_result_not_completed"])
        failures = _completion_failures(fields)
        event.update(
            kind="charge_end",
            severity="error" if failures and fields.get("result") == "3" else "info",
            terminal=bool(failures and fields.get("result") == "3"),
            completion_verified=not failures,
            completion_failures=failures,
            fields=fields,
            reason="controller_completion_candidate" if not failures else "invalid_completion_record",
        )
        return event

    if stripped.startswith("POWER_RUNTIME "):
        fields = parse_fields(stripped)
        boot_id = fields.get("boot_id")
        event.update(kind="power_runtime", boot_id=boot_id, reason="runtime_status")
        if expected_boot_id is not None and boot_id != expected_boot_id:
            event.update(severity="error", terminal=True, reason="unexpected_reboot")
        return event

    if stripped.startswith("POWER_CONTROL_FAILURE "):
        event.update(kind="control_failure", severity="error", terminal=True, reason=stripped)
        return event

    if SERIAL_FAILURE_RE.search(stripped):
        event.update(kind="serial_failure", severity="error", terminal=True, reason=stripped)
        return event

    if stripped.startswith("POWER "):
        fields = parse_fields(stripped)
        if fields.get("error", "none") != "none":
            event.update(kind="power_control_error", severity="error", terminal=True, reason=fields["error"])
        elif CURRENT_FAULT_RE.search(stripped) or fields.get("fault_current", "00").lower() != "00":
            event.update(kind="charger_fault", severity="error", terminal=True, reason="current_fault")
        elif charging_active and fields.get("adc_fresh") != "1":
            event.update(kind="stale_measurement", severity="error", terminal=True, reason="stale_measurement")
        elif charging_active and fields.get("fault_current") is None:
            event.update(kind="missing_fault_telemetry", severity="error", terminal=True, reason="missing_fault_telemetry")
        elif charging_active and fields.get("available") != "1":
            event.update(kind="power_unavailable", severity="error", terminal=True, reason="power_unavailable")
        elif charging_active and fields.get("source") != "1":
            event.update(kind="usb_source_lost", severity="error", terminal=True, reason="usb_source_lost")
        elif charging_active and (fields.get("config_charge_limit_mA") != "128" or fields.get("config_target_mV") != "4096"):
            event.update(kind="charge_profile_mismatch", severity="error", terminal=True, reason="charge_profile_mismatch")
        else:
            event.update(kind="power_status", severity="info", reason="power_status")
        return event

    if stripped.startswith("CHARGE_TEST "):
        fields = parse_fields(stripped)
        if "result" not in fields:
            return event
        try:
            result = int(fields.get("result", "-1"))
        except ValueError:
            result = -1
        if result == 3:
            event.update(kind="charge_test_completed", severity="info", reason="charge_test_completed")
        elif result == 2:
            if charging_active:
                event.update(kind="unexpected_charge_pause", severity="error", terminal=True, reason="charge_paused_before_completion")
            else:
                event.update(kind="manual_pause", severity="info", reason="manual_pause")
        elif result in (4, 5, 6, 7, 8, 9, 10, 11):
            reasons = {
                4: "charge_timeout",
                5: "charge_prerequisite_failure",
                6: "power_io_error",
                7: "charge_configuration_changed",
                8: "usb_source_lost",
                9: "charger_fault",
                10: "stale_measurement",
                11: "adc_timeout",
            }
            event.update(kind="charge_test_failure", severity="error", terminal=True, reason=reasons[result])
        else:
            event.update(kind="charge_test_status", severity="info", reason="charge_test_status")
        return event

    if stripped.startswith("USB_CHARGE state=") or stripped.startswith("USB_CHARGE transition "):
        fields = parse_fields(stripped)
        try:
            state = int(fields.get("state", "-1"))
        except ValueError:
            state = -1
        if fields.get("verified") != "1":
            event.update(kind="unverified_control", severity="error", terminal=True, reason="unverified_control")
        elif state == 4 and fields.get("active") != "0":
            event.update(kind="complete_state_still_active", severity="error", terminal=True, reason="complete_state_still_active")
        elif state == 4 and fields.get("hold", "1") != "1":
            event.update(kind="unverified_control", severity="error", terminal=True, reason="unverified_control")
        elif state == 4:
            event.update(kind="controller_complete_state", severity="info", reason="controller_complete_state")
        elif state == 6:
            event.update(kind="charge_fault", severity="error", terminal=True, reason="charger_fault_state")
        elif state == 7:
            event.update(kind="charge_timeout", severity="error", terminal=True, reason="charge_timeout")
        elif state == 5 and charging_active:
            event.update(kind="unexpected_charge_pause", severity="error", terminal=True, reason="charge_paused_before_completion")
        else:
            event.update(kind="charge_state", state=state, reason="charge_state")
        return event

    if stripped.startswith("POWER_REGS "):
        fields = parse_fields(stripped)
        register = _register(fields, "0e")
        if register is not None and register & 0x80:
            event.update(kind="thermal_regulation", severity="error", terminal=True, reason="thermal_regulation")
        return event

    if UNRELATED_ERROR_RE.search(stripped):
        event.update(severity="warning", reason="unrelated_firmware_warning")
    return event


def create_session(root: Path) -> Path:
    sessions = root / "usb_charge_sessions"
    timestamp = datetime.datetime.now().astimezone().strftime("%Y%m%d_%H%M%S_%f")
    session = sessions / timestamp
    session.mkdir(parents=True, exist_ok=False)
    return session


def notify(message: str, completed: bool = False) -> None:
    print(f"\n{message}", file=sys.stderr if not completed else sys.stdout, flush=True)
    if os.name != "nt":
        return
    try:
        subprocess.Popen(
            [sys.executable, "-c",
             "import ctypes,sys,winsound; "
             "winsound.MessageBeep(); "
             "ctypes.windll.user32.MessageBoxW(None,sys.argv[1],'MYLO charging monitor',int(sys.argv[2]))",
             message, "64" if completed else "48"],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
    except OSError as error:
        print(f"Windows notification unavailable: {error}", file=sys.stderr, flush=True)


class SessionLog:
    def __init__(self, directory: Path):
        self.directory = directory
        self.log = (directory / "serial.log").open("a", encoding="utf-8", buffering=1)
        self.raw = (directory / "serial_raw.bin").open("ab", buffering=0)
        self.events = (directory / "events.jsonl").open("a", encoding="utf-8", buffering=1)
        self.commands = (directory / "serial_commands.txt").open("a", encoding="utf-8", buffering=1)
        (directory / "operator_commands.txt").touch()
        self.decoder = codecs.getincrementaldecoder("utf-8")(errors="replace")
        self.pending_text = ""
        self.started_at = datetime.datetime.now().astimezone().isoformat(timespec="seconds")
        self.last_status_at = time.monotonic()
        self.initial_status_seen = False
        self.expected_boot_id: str | None = None
        self.charging_active = False
        self.current_registers: dict[str, int] = {}
        self.completion_candidate: dict[str, object] | None = None
        self.completion_verified = False
        self.completion_registers_seen = False
        self.completion_register_values: dict[str, int] = {}
        self.completion_state_seen = False
        self.completion_started_at: float | None = None
        self.post_completion_power_seen = False
        self.complete_state_seen = False
        self.pause_requested = False
        self.pause_acknowledged = False
        self.pause_sent = False
        self.pause_state_seen = False
        self.pause_power_seen = False
        self.pause_registers_seen = False
        self.charge_hold_confirmed = False
        self.notified = False
        self.command_seen = 0
        self.terminal_reason: str | None = None
        self.result: str | None = None
        self.finished = False
        self.finalized = False
        self.note("SESSION_START")

    def note(self, message: str) -> None:
        entry = {
            "timestamp": datetime.datetime.now().astimezone().isoformat(timespec="milliseconds"),
            "event": message,
        }
        self.events.write(json.dumps(entry, ensure_ascii=False) + "\n")
        self.log.write(f"[{entry['timestamp']}] {message}\n")
        print(f"[{entry['timestamp']}] {message}", flush=True)

    def record_bytes(self, chunk: bytes) -> None:
        self.raw.write(chunk)

    def receive(self, chunk: bytes) -> None:
        self.record_bytes(chunk)
        self.pending_text += self.decoder.decode(chunk)
        while "\n" in self.pending_text:
            line, self.pending_text = self.pending_text.split("\n", 1)
            self.record_line(line.rstrip("\r"))

    def send_command(self, port, command: str) -> None:
        self.commands.write(command + "\n")
        self.commands.flush()
        self.note("TX " + command)
        if port.write(command.encode("ascii")) != 1:
            raise OSError("incomplete serial command write")

    def record_line(self, line: str) -> dict[str, object]:
        timestamp = datetime.datetime.now().astimezone().isoformat(timespec="milliseconds")
        self.log.write(f"[{timestamp}] {line}\n")
        if "CHARGE_END " in line:
            line = line[line.index("CHARGE_END "):]
        event = classify_line(line, self.expected_boot_id, self.charging_active)
        fields = parse_fields(line)
        if event.get("kind") == "charge_end" and fields.get("result") == "3":
            if self.completion_started_at is None:
                self.completion_started_at = time.monotonic()
            self.completion_candidate = event
            self.completion_registers_seen = False
            self.completion_register_values = {}
            self.completion_state_seen = self.complete_state_seen
            self.post_completion_power_seen = False
            self.charging_active = False
        if line.startswith("POWER_RUNTIME "):
            runtime = parse_fields(line)
            boot_id = runtime.get("boot_id")
            if self.expected_boot_id is None:
                self.expected_boot_id = boot_id
                event = classify_line(line)
                event["boot_id"] = boot_id
            else:
                event = classify_line(line, self.expected_boot_id, self.charging_active)
        elif line.startswith("POWER_REGS "):
            self.current_registers = {
                name: value
                for name in REGISTER_FIELDS
                if (value := _register(parse_fields(line), name)) is not None
            }
            if self.completion_candidate is not None:
                self.completion_registers_seen = True
                self.completion_register_values = dict(self.current_registers)
                input_status = self.current_registers.get("0b")
                if input_status is None or ((input_status >> 5) & 0x07) == 0x07:
                    event = dict(event, kind="completion_input_invalid", severity="error", terminal=True, reason="invalid_or_otg_input_after_completion")
            if self.charging_active and not self.pause_requested:
                config = self.current_registers.get("03")
                timer = self.current_registers.get("07")
                fault = self.current_registers.get("0b")
                if config is None or timer is None or fault is None:
                    event = dict(event, kind="incomplete_register_telemetry", severity="error", terminal=True, reason="incomplete_register_telemetry")
                elif not config & 0x10 or timer & 0x30 or ((fault >> 5) & 0x07) == 0x07:
                    event = dict(event, kind="charge_control_or_input_fault", severity="error", terminal=True, reason="charge_control_or_input_fault")
            if self.pause_acknowledged:
                self.pause_registers_seen = self._registers_held(self.current_registers)
        elif line.startswith("USB_CHARGE transition ") or line.startswith("USB_CHARGE state="):
            fields = parse_fields(line)
            try:
                state = int(fields.get("state", "-1"))
            except ValueError:
                state = -1
            was_charging = self.charging_active
            self.charging_active = fields.get("active") == "1"
            self.complete_state_seen = state == 4 and fields.get("active") == "0" and fields.get("verified") == "1" and fields.get("hold", "1") == "1"
            if self.complete_state_seen and self.completion_started_at is None:
                self.completion_started_at = time.monotonic()
            if self.completion_candidate is not None:
                self.completion_state_seen = self.complete_state_seen
            if state in (6, 7):
                event = classify_line(line, self.expected_boot_id, self.charging_active)
            if state == 5 and self.completion_candidate is not None and not self.pause_requested:
                event = dict(event, terminal=True, severity="error", kind="unverified_completion", reason="charge_paused_before_complete_state")
            elif state == 5 and was_charging and not self.pause_requested:
                event = dict(event, terminal=True, severity="error", kind="unexpected_charge_pause", reason="charge_paused_before_completion")
            if self.pause_acknowledged:
                self.pause_state_seen = fields.get("active") == "0" and fields.get("verified") == "1" and fields.get("hold", "1") == "1"
        elif line.startswith("POWER "):
            fields = parse_fields(line)
            self.last_status_at = time.monotonic()
            self.initial_status_seen = True
            self.charging_active = fields.get("hold") == "0" and fields.get("error") == "none" and not self.complete_state_seen
            event = classify_line(line, self.expected_boot_id, self.charging_active)
            if self.completion_candidate is not None and fields.get("hold") == "0" and not self.pause_requested:
                event = dict(event, terminal=True, severity="error", kind="completion_not_stopped", reason="completion_without_verified_charge_hold")
            if self.completion_candidate is not None and self.completion_state_seen:
                self.post_completion_power_seen = self._held_power(fields, fresh=True)
                if self.complete_state_seen and fields.get("charge") != "1":
                    event = dict(event, terminal=True, severity="error", kind="completion_power_not_held", reason="completion_power_not_held")
            if self.pause_acknowledged:
                self.pause_power_seen = self._held_power(fields, fresh=False)
        elif line.startswith("USB_CHARGE pause "):
            self.pause_acknowledged = self.pause_sent and fields.get("ok") == "1" and fields.get("hold") == "1"
            self.pause_state_seen = self.pause_power_seen = self.pause_registers_seen = False
            self.note("PAUSE_ACKNOWLEDGED" if self.pause_acknowledged else "PAUSE_NOT_ACKNOWLEDGED")

        if event.get("terminal") and self.result != "error":
            self.result = "error"
            self.terminal_reason = str(event["reason"])
            self.completion_verified = False
            self.finished = False
        self._verify_completion()
        self.charge_hold_confirmed = self.pause_acknowledged and self.pause_state_seen and self.pause_power_seen and self.pause_registers_seen
        self.events.write(json.dumps({"timestamp": timestamp, **event}, ensure_ascii=False) + "\n")
        self.events.flush()
        self.log.flush()
        return event

    @staticmethod
    def _held_power(fields: dict[str, str], fresh: bool) -> bool:
        required = {"hold": "1", "available": "1", "error": "none", "source": "1", "charge": "1", "fault_current": "00"}
        if fresh:
            required["adc_fresh"] = "1"
        return all(fields.get(name) == value for name, value in required.items())

    @staticmethod
    def _registers_held(registers: dict[str, int]) -> bool:
        return all(name in registers and not registers[name] & mask for name, mask in (("03", 0x10), ("07", 0x30)))

    def _verify_completion(self) -> None:
        candidate = self.completion_candidate
        if self.result in ("error", "controller_completed") or self.pause_requested or not candidate or not candidate.get("completion_verified"):
            return
        self.completion_verified = (
            self.completion_registers_seen
            and self._registers_held(self.completion_register_values)
            and self.completion_state_seen
            and self.post_completion_power_seen
        )
        if self.completion_verified:
            self.result = "controller_completed"
            self.terminal_reason = "verified_controller_completion"
            self.finished = True

    def request_pause(self, port, reason: str) -> bool:
        if self.pause_requested:
            return self.pause_sent
        self.pause_requested = True
        self.note(f"PAUSE_REQUEST reason={reason}")
        try:
            self.send_command(port, "p")
            self.pause_sent = True
            self.pause_acknowledged = False
            self.pause_state_seen = self.pause_power_seen = self.pause_registers_seen = False
            self.charge_hold_confirmed = False
            return True
        except Exception as error:
            self.note(f"PAUSE_SEND_FAILED error={type(error).__name__}: {error}")
            return False

    def notify_once(self, message: str, completed: bool = False) -> None:
        if self.notified:
            return
        self.notified = True
        self.note(f"NOTIFICATION {message}")
        notify(message, completed)

    def finalize(self, result: str, reason: str, hold_confirmed: bool | None = None) -> None:
        if self.finalized:
            return
        self.pending_text += self.decoder.decode(b"", final=True)
        if self.pending_text:
            self.note("SERIAL_PARTIAL " + self.pending_text)
            self.pending_text = ""
        if self.finished and self.result == "controller_completed":
            result = self.result
            reason = self.terminal_reason or reason
            hold_confirmed = True
        self.result = result
        self.terminal_reason = reason
        for stream in (self.raw, self.log, self.events, self.commands):
            stream.flush()
        summary = {
            "started_at": self.started_at,
            "finished_at": datetime.datetime.now().astimezone().isoformat(timespec="seconds"),
            "result": self.result,
            "reason": self.terminal_reason,
            "controller_completion_verified": self.completion_verified,
            "charge_hold_confirmed": hold_confirmed if hold_confirmed is not None else self.charge_hold_confirmed,
            "pause_requested": self.pause_requested,
            "pause_acknowledged": self.pause_acknowledged,
            "last_boot_id": self.expected_boot_id,
            "artifacts": {
                name: str((self.directory / name).resolve())
                for name in ("serial_raw.bin", "serial.log", "events.jsonl", "serial_commands.txt", "operator_commands.txt")
            },
        }
        path = self.directory / "summary.json"
        path.write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        self.note(f"SESSION_END result={self.result} reason={self.terminal_reason} summary={path.resolve()}")
        for stream in (self.raw, self.log, self.events, self.commands):
            stream.flush()
            stream.close()
        self.finalized = True


def discover_camera_ports():
    from serial.tools.list_ports import comports

    return [
        port
        for port in comports()
        if (port.vid, port.pid) == (0x303A, 0x1001)
        and (port.serial_number or "").replace(":", "").upper() == CAMERA_SERIAL
    ]


def _request_operator_pause(session: SessionLog, port, reason: str, timeout: float | None = None) -> bool:
    if port is not None:
        try:
            while port.in_waiting:
                chunk = port.read(port.in_waiting)
                if not chunk:
                    break
                session.receive(chunk)
        except (OSError, AttributeError) as error:
            session.note(f"PAUSE_PRE_REQUEST_DRAIN_FAILED {type(error).__name__}: {error}")
    if not session.request_pause(port, reason):
        return False
    deadline = time.monotonic() + (PAUSE_TIMEOUT_SECONDS if timeout is None else timeout)
    while time.monotonic() < deadline:
        try:
            chunk = port.read(max(1, port.in_waiting))
        except (OSError, KeyboardInterrupt) as error:
            session.note(f"PAUSE_CONFIRMATION_FAILED {type(error).__name__}: {error}")
            return False
        if chunk:
            session.receive(chunk)
        if session.charge_hold_confirmed:
            session.note("PAUSE_HOLD_CONFIRMED")
            return True
    session.note("PAUSE_CONFIRMATION_TIMEOUT")
    return False


def run_monitor(root: Path, max_runtime: float | None = None) -> Path:
    session_dir = create_session(root)
    session = SessionLog(session_dir)
    port = None
    deadline = None if max_runtime is None else time.monotonic() + max_runtime
    outcome = "error"
    reason = "monitor_exception"
    confirmed = False
    try:
        import serial

        session.note("MONITOR_START; no automatic start or resume; create monitor.stop to stop")
        stop_file = session_dir / "monitor.stop"
        next_status = time.monotonic() + 2
        inventory = None
        while not session.finished:
            if stop_file.exists():
                reason = "owner_requested_stop"
                session.note("STOP_FILE_DETECTED")
                if port is not None:
                    confirmed = _request_operator_pause(session, port, reason)
                else:
                    confirmed = False
                outcome = "stopped"
                break
            if deadline is not None and time.monotonic() >= deadline:
                reason = "attended_observation_limit"
                confirmed = _request_operator_pause(session, port, reason) if port is not None else False
                outcome = "stopped"
                break

            ports = discover_camera_ports()
            current = [(item.device, item.hwid) for item in ports]
            if current != inventory:
                session.note("PORTS " + json.dumps(current))
                inventory = current
            if port is None:
                if len(ports) > 1:
                    reason = "multiple_matching_camera_ports"
                    break
                if len(ports) == 1:
                    try:
                        port = serial.Serial(port=None, baudrate=115200, timeout=0.15, write_timeout=2)
                        port.port = ports[0].device
                        # USB CDC sends diagnostics only with DTR asserted. Set
                        # it before opening, without the RTS reset sequence.
                        port.dtr = True
                        port.rts = False
                        port.open()
                        session.note("OPEN " + port.port)
                        next_status = time.monotonic() + 2
                        session.last_status_at = time.monotonic()
                    except (serial.SerialException, OSError) as error:
                        session.note(f"OPEN_ERROR {type(error).__name__}: {error}")
                        if port is not None:
                            port.close()
                        port = None
                        reason = f"serial_open_failure:{type(error).__name__}"
                        break
                time.sleep(0.2)
                continue

            try:
                chunk = port.read(max(1, port.in_waiting))
                if chunk:
                    session.receive(chunk)
                if session.result == "error":
                    reason = session.terminal_reason or "firmware_error"
                    confirmed = _request_operator_pause(session, port, reason)
                    break
                if session.finished:
                    outcome = "controller_completed"
                    reason = "verified_controller_completion"
                    confirmed = True
                    break

                if session.completion_started_at is not None and time.monotonic() - session.completion_started_at > POWER_TIMEOUT_SECONDS:
                    reason = "completion_confirmation_timeout"
                    confirmed = _request_operator_pause(session, port, reason)
                    break

                if time.monotonic() - session.last_status_at > POWER_TIMEOUT_SECONDS and session.completion_candidate is None:
                    reason = "power_status_timeout"
                    confirmed = _request_operator_pause(session, port, reason)
                    break

                if time.monotonic() >= next_status:
                    session.send_command(port, "i")
                    next_status = time.monotonic() + STATUS_INTERVAL_SECONDS

                command_path = session_dir / "operator_commands.txt"
                command_text = command_path.read_text(encoding="utf-8")
                command_lines = command_text.splitlines(keepends=True)
                if command_lines and not command_lines[-1].endswith("\n"):
                    command_lines.pop()
                pending_commands = command_lines[session.command_seen:]
                session.command_seen = len(command_lines)
                for command in pending_commands:
                    command = command.strip()
                    if command not in COMMANDS:
                        session.note("REJECTED_COMMAND " + repr(command))
                        continue
                    if command in ("p", "s"):
                        reason = "owner_requested_pause" if command == "p" else "owner_requested_stop"
                        confirmed = _request_operator_pause(session, port, reason)
                        outcome = "stopped"
                        break
                    session.send_command(port, command)
                if outcome == "stopped":
                    break

            except (serial.SerialException, OSError) as error:
                reason = f"serial_io_failure:{type(error).__name__}"
                session.note(f"SERIAL_ERROR {type(error).__name__}: {error}")
                if not session.pause_requested:
                    confirmed = _request_operator_pause(session, port, reason)
                break

    except KeyboardInterrupt:
        outcome = "interrupted"
        reason = "keyboard_interrupt"
        if port is not None:
            confirmed = _request_operator_pause(session, port, "keyboard_interrupt")
        else:
            confirmed = False
    except Exception as error:
        reason = f"monitor_exception:{type(error).__name__}"
        session.note(f"MONITOR_ERROR {type(error).__name__}: {error}")
        if port is not None:
            confirmed = _request_operator_pause(session, port, "monitor_exception")
        else:
            confirmed = False
    finally:
        try:
            if port is not None and port.is_open:
                port.close()
                session.note("SERIAL_PORT_RELEASED")
        except OSError as error:
            session.note(f"SERIAL_CLOSE_ERROR {error}")
        if outcome == "controller_completed":
            message = "Controller-reported charge completion verified."
        else:
            message = f"Monitor ended: {reason}. Charge hold confirmed: {confirmed}."
            if not confirmed:
                message += " Software could not confirm that charging stopped."
        try:
            session.notify_once(message, completed=outcome == "controller_completed")
        finally:
            session.finalize(outcome, reason, confirmed)
    return session_dir


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", nargs="?", type=Path, help="session parent directory (legacy positional form)")
    parser.add_argument("--root", type=Path, help="session parent directory")
    parser.add_argument("--max-runtime", type=float, help="stop after this many seconds (for attended sessions/tests)")
    args = parser.parse_args(argv)
    root = args.root or args.directory or Path(__file__).parent
    session = run_monitor(root.resolve(), args.max_runtime)
    print(f"Session evidence: {session.resolve()}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
