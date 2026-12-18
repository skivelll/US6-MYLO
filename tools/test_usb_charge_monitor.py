import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch
from types import SimpleNamespace
import sys


MONITOR_PATH = Path(__file__).with_name("usb_charge_monitor.py")
SPEC = importlib.util.spec_from_file_location("usb_charge_monitor", MONITOR_PATH)
monitor = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(monitor)


def valid_charge_end():
    return (
        "CHARGE_END sequence=8 result=3 elapsed_ms=321 valid=1 adc_fresh=1 "
        "fault_valid=1 fault_current=00 verified_hold=1 03=1a 04=02 "
        "05=00 06=42 07=8d 08=00 0b=1c 0e=54 11=97 12=02 13=08"
    )


HELD_POWER = "POWER hold=1 available=1 adc_fresh=1 error=none source=1 charge=1 fault_current=00"
HELD_REGS = "POWER_REGS 03=0a 07=0d 0b=1c"
PAUSE_RESPONSE = ("USB_CHARGE pause ok=1 hold=1\nUSB_CHARGE state=5 active=0 verified=1\n" + HELD_POWER + "\n" + HELD_REGS + "\n").encode()


class FakeClock:
    def __init__(self):
        self.now = 0.0

    def monotonic(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


class FakePort:
    def __init__(self, clock, chunks=(), pause_response=PAUSE_RESPONSE, on_read=None):
        self.clock = clock
        self.chunks = list(chunks)
        self.pause_response = pause_response
        self.on_read = on_read
        self.writes = []
        self.is_open = False
        self.in_waiting = 0
        self.port = "COM_FAKE"

    def open(self):
        self.line_state_at_open = (self.dtr, self.rts)
        self.is_open = True

    def close(self):
        self.is_open = False

    def read(self, size):
        self.clock.sleep(0.15)
        if self.on_read:
            self.on_read(self)
        chunk = self.chunks.pop(0) if self.chunks else b""
        if isinstance(chunk, BaseException):
            raise chunk
        return chunk

    def write(self, chunk):
        self.writes.append((self.clock.now, chunk))
        if chunk == b"p" and self.pause_response is not None:
            self.chunks.append(self.pause_response)
        return len(chunk)


class SerialEventClassificationTests(unittest.TestCase):
    def test_parse_fields_reads_text_and_hex_registers(self):
        fields = monitor.parse_fields(
            "CHARGE_END result=3 fault_current=00 0b=1c verified_hold=1"
        )

        self.assertEqual(fields["result"], "3")
        self.assertEqual(fields["fault_current"], "00")
        self.assertEqual(fields["0b"], "1c")
        self.assertEqual(fields["verified_hold"], "1")

    def test_valid_controller_completion_is_only_a_verified_candidate(self):
        event = monitor.classify_line(valid_charge_end())

        self.assertEqual(event["kind"], "charge_end")
        self.assertEqual(event["severity"], "info")
        self.assertFalse(event["terminal"])
        self.assertTrue(event["completion_verified"])
        self.assertEqual(event["completion_failures"], [])

    def test_each_required_charge_end_field_must_be_valid(self):
        invalid_records = (
            valid_charge_end().replace("result=3 ", ""),
            valid_charge_end().replace("result=3", "result=2"),
            valid_charge_end().replace("0b=1c", "0b=14"),
            valid_charge_end().replace("valid=1", "valid=0"),
            valid_charge_end().replace("adc_fresh=1", "adc_fresh=0"),
            valid_charge_end().replace("fault_valid=1", "fault_valid=0"),
            valid_charge_end().replace("fault_current=00", "fault_current=02"),
            valid_charge_end().replace("verified_hold=1", "verified_hold=0"),
            valid_charge_end().replace(" 0b=1c", ""),
        )

        for line in invalid_records:
            with self.subTest(line=line):
                event = monitor.classify_line(line)
                self.assertFalse(event["completion_verified"])
                self.assertTrue(event["completion_failures"])

    def test_register_tokens_must_be_exact_two_hex_digits(self):
        for token in ("11c", "100", "1c0", "0x1c"):
            with self.subTest(token=token):
                event = monitor.classify_line(valid_charge_end().replace("0b=1c", f"0b={token}"))
                self.assertFalse(event["completion_verified"])
                self.assertIn("CHRG_STAT_not_complete", event["completion_failures"])

        event = monitor.classify_line("WIFI_DIAGNOSTIC fault_current=02")
        self.assertFalse(event["terminal"])
        self.assertEqual(event["severity"], "warning")

    def test_control_power_fault_timeout_and_serial_errors_are_terminal(self):
        lines = (
            "POWER_CONTROL_FAILURE error=i2c_read disconnect_usb=1",
            "POWER hold=0 available=1 adc_fresh=1 error=i2c_read source=1 charge=4 charge_current_valid=1 charge_mA=100 config_charge_limit_mA=128 config_target_mV=4096 input_limit_mA=500 fault_history=00 fault_current=00",
            "POWER hold=0 available=1 adc_fresh=1 error=none source=1 charge=6 charge_current_valid=0 charge_mA=0 config_charge_limit_mA=128 config_target_mV=4096 input_limit_mA=500 fault_history=00 fault_current=02",
            "USB_CHARGE state=6 enabled=1 active=0 diagnostic=0 verified=1 software_timeout_only=1",
            "USB_CHARGE transition state=7 active=0 verified=1 hold=1",
            "SERIAL_ERROR USB disconnected",
        )

        for line in lines:
            with self.subTest(line=line):
                self.assertTrue(monitor.classify_line(line)["terminal"])

    def test_error_detectable_in_register_dump_is_terminal(self):
        cases = (
            ("POWER_REGS 03=0a 07=0d 0b=b6 0e=54", False),
            ("POWER_REGS 03=1a 07=8d 0b=b6 0e=54", False),
            ("POWER_REGS 03=1a 07=0d 0b=b6 0e=d4", True),
        )

        for line, expected_terminal in cases:
            with self.subTest(line=line):
                self.assertEqual(monitor.classify_line(line, charging_active=True)["terminal"], expected_terminal)

    def test_power_control_failure_and_power_status_error_are_terminal(self):
        power_error = "POWER hold=1 available=0 adc_fresh=0 error=i2c_read source=0 charge=0 fault_current=00"

        self.assertTrue(monitor.classify_line("POWER_CONTROL_FAILURE error=i2c_read disconnect_usb=1")["terminal"])
        self.assertTrue(monitor.classify_line(power_error)["terminal"])

    def test_charge_end_embedded_in_partial_power_register_line_is_parsed(self):
        line = "POWER_REGS 03=1a 07=8d 0b=1c CHARGE_END sequence=8 result=3 elapsed_ms=321 valid=1 adc_fresh=1 fault_valid=1 fault_current=00 verified_hold=1 03=1a 07=8d 0b=1c"

        event = monitor.classify_line(line)

        self.assertEqual(event["kind"], "charge_end")
        self.assertTrue(event["completion_verified"])

    def test_missing_fault_telemetry_or_changed_profile_while_charging_is_terminal(self):
        base = "POWER hold=0 available=1 adc_fresh=1 error=none source=1 charge=4 charge_current_valid=1 charge_mA=100 config_charge_limit_mA=128 config_target_mV=4096 input_limit_mA=500 fault_history=00 fault_current=00"
        cases = (
            base.replace(" fault_current=00", ""),
            base.replace("config_charge_limit_mA=128", "config_charge_limit_mA=256"),
            base.replace("config_target_mV=4096", "config_target_mV=4208"),
        )

        for line in cases:
            with self.subTest(line=line):
                self.assertTrue(monitor.classify_line(line, charging_active=True)["terminal"])

    def test_stale_measurement_while_charging_is_terminal(self):
        line = "POWER hold=0 available=1 adc_fresh=0 error=none source=1 charge=4 charge_current_valid=0 charge_mA=0 config_charge_limit_mA=128 config_target_mV=4096 input_limit_mA=500 fault_history=00 fault_current=00"

        event = monitor.classify_line(line, charging_active=True)

        self.assertTrue(event["terminal"])
        self.assertIn("stale", event["reason"])

    def test_only_a_changed_runtime_boot_id_is_terminal(self):
        line = "POWER_RUNTIME boot_id=1234abcd uptime_ms=400 reset_reason=0"

        initial = monitor.classify_line(line)
        changed = monitor.classify_line(line, expected_boot_id="deadbeef")

        self.assertFalse(initial["terminal"])
        self.assertTrue(changed["terminal"])
        self.assertEqual(changed["reason"], "unexpected_reboot")

    def test_unrelated_firmware_errors_are_logged_as_nonterminal_warnings(self):
        event = monitor.classify_line("WIFI_AP stop_failed mode_off")

        self.assertEqual(event["severity"], "warning")
        self.assertFalse(event["terminal"])


class SessionEvidenceTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.session_dir = Path(self.temporary.name)
        self.session = monitor.SessionLog(self.session_dir)
        self.addCleanup(self.close_session)

    def close_session(self):
        if not any(stream.closed for stream in (self.session.raw, self.session.log, self.session.events, self.session.commands)):
            self.session.finalize("test", "test_cleanup")

    def test_raw_serial_bytes_and_decoded_records_are_saved(self):
        raw = b"POWER hold=1 error=none\r\n"
        self.session.record_bytes(raw)
        self.session.record_line("POWER hold=1 error=none")
        self.session.finalize("stopped", "test_complete", False)

        self.assertEqual((self.session_dir / "serial_raw.bin").read_bytes(), raw)
        self.assertIn("POWER hold=1 error=none", (self.session_dir / "serial.log").read_text())
        self.assertTrue((self.session_dir / "events.jsonl").is_file())
        summary = monitor.json.loads((self.session_dir / "summary.json").read_text())
        self.assertEqual(summary["reason"], "test_complete")
        self.assertFalse(summary["charge_hold_confirmed"])

    def test_completion_waits_for_power_registers_complete_state_and_held_status(self):
        self.session.record_line("POWER hold=0 available=1 adc_fresh=1 error=none source=1 charge=4 charge_current_valid=1 charge_mA=100 config_charge_limit_mA=128 config_target_mV=4096 input_limit_mA=500 fault_history=00 fault_current=00")
        self.session.record_line(valid_charge_end())

        self.assertFalse(self.session.completion_verified)

        self.session.record_line("POWER_REGS 03=0a 07=0d 0b=1c")
        self.session.record_line("USB_CHARGE transition state=4 active=0 verified=1 hold=1")
        self.session.record_line("POWER hold=1 available=1 adc_fresh=1 error=none source=1 charge=1 charge_current_valid=0 charge_mA=0 config_charge_limit_mA=128 config_target_mV=4096 input_limit_mA=500 fault_history=00 fault_current=00")

        self.assertTrue(self.session.completion_verified)
        self.assertTrue(self.session.finished)

    def test_paused_state_never_claims_completion(self):
        self.session.record_line("POWER hold=0 available=1 adc_fresh=1 error=none source=1 charge=4 charge_current_valid=1 charge_mA=100 config_charge_limit_mA=128 config_target_mV=4096 input_limit_mA=500 fault_history=00 fault_current=00")
        self.session.record_line(valid_charge_end())
        self.session.record_line("POWER_REGS 03=0a 07=0d 0b=1c")
        event = self.session.record_line("USB_CHARGE transition state=5 active=0 verified=1 hold=1")

        self.assertFalse(self.session.completion_verified)
        self.assertFalse(self.session.finished)
        self.assertTrue(event["terminal"])
        self.assertEqual(event["reason"], "charge_paused_before_complete_state")

    def test_completion_requires_subsequent_charge_and_watchdog_disable(self):
        self.session.record_line("POWER hold=0 available=1 adc_fresh=1 error=none source=1 charge=4 charge_current_valid=1 charge_mA=100 config_charge_limit_mA=128 config_target_mV=4096 input_limit_mA=500 fault_history=00 fault_current=00")
        self.session.record_line(valid_charge_end())
        self.session.record_line("POWER_REGS 03=0a 07=3d 0b=1c")
        self.session.record_line("USB_CHARGE transition state=5 active=0 verified=1 hold=1")

        self.assertFalse(self.session.completion_verified)
        self.assertFalse(self.session.finished)

    def test_internal_pause_is_sent_only_once_and_not_replayed_from_command_file(self):
        port = Mock(write=Mock(return_value=1))

        self.session.request_pause(port, "charger_fault")
        self.session.request_pause(port, "charger_fault")

        self.assertEqual(port.write.call_count, 1)
        self.assertEqual(port.write.call_args.args, (b"p",))
        self.assertEqual((self.session_dir / "serial_commands.txt").read_text(), "p\n")
        self.assertEqual(self.session.command_seen, 0)

    def test_completion_requires_fresh_held_power_status(self):
        self.session.record_line("POWER hold=0 available=1 adc_fresh=1 error=none source=1 charge=4 charge_current_valid=1 charge_mA=100 config_charge_limit_mA=128 config_target_mV=4096 input_limit_mA=500 fault_history=00 fault_current=00")
        self.session.record_line(valid_charge_end())
        self.session.record_line("POWER_REGS 03=0a 07=0d 0b=1c")
        self.session.record_line("USB_CHARGE transition state=4 active=0 verified=1 hold=1")
        self.session.record_line("POWER hold=1 available=1 adc_fresh=1 error=none source=1 charge=1 charge_current_valid=0 charge_mA=0 config_charge_limit_mA=128 config_target_mV=4096 input_limit_mA=500 fault_history=00 fault_current=00")

        self.assertTrue(self.session.finished)
        self.assertTrue(self.session.completion_verified)

    def test_owner_stop_records_single_pause_command(self):
        port = Mock(write=Mock(return_value=1))
        self.session.request_pause(port, "owner_requested_stop")

        self.assertEqual(port.write.call_args.args, (b"p",))
        self.assertEqual((self.session_dir / "serial_commands.txt").read_text(), "p\n")

    def test_completion_accepts_firmware_status_order(self):
        self.session.record_line("USB_CHARGE transition state=4 active=0 verified=1 hold=1")
        self.session.record_line(valid_charge_end())
        self.session.record_line("POWER_RUNTIME boot_id=1 uptime_ms=10 reset_reason=0")
        self.session.record_line("USB_CHARGE state=4 active=0 verified=1")
        self.session.record_line("CHARGE_TEST active=0 result=3 verified=1")
        self.session.record_line(HELD_POWER)
        self.session.record_line("POWER_REGS 03=0a 07=0d 0b=1c")

        self.assertTrue(self.session.completion_verified)
        self.assertEqual(self.session.result, "controller_completed")

    def test_charge_end_keeps_complete_transition_seen_before_it(self):
        self.session.record_line("USB_CHARGE transition state=4 active=0 verified=1 hold=1")
        self.session.record_line(HELD_POWER)
        self.session.record_line("CHARGE_TEST result=3 active=0 verified=1 hold=1")
        self.session.record_line(valid_charge_end())
        self.session.record_line(HELD_POWER)
        self.session.record_line(HELD_REGS)

        self.assertTrue(self.session.completion_verified)

    def test_power_before_charge_end_cannot_confirm_completion(self):
        self.session.record_line("USB_CHARGE transition state=4 active=0 verified=1 hold=1")
        self.session.record_line("POWER hold=1 available=1 adc_fresh=1 error=none source=1 charge=1 fault_current=00")
        self.session.record_line("CHARGE_TEST active=0 result=3 verified=1 hold=1")
        self.session.record_line(valid_charge_end())
        self.session.record_line("USB_CHARGE state=4 active=0 verified=1")
        self.session.record_line("POWER_REGS 03=0a 07=0d 0b=1c")
        self.assertFalse(self.session.completion_verified)
        self.session.record_line(HELD_POWER)
        self.assertTrue(self.session.completion_verified)

    def test_power_fault_after_completion_candidate_cannot_become_success(self):
        self.session.record_line(valid_charge_end())
        self.session.record_line("USB_CHARGE state=4 active=0 verified=1")
        fault = self.session.record_line("POWER hold=1 available=1 adc_fresh=1 error=i2c_read source=1 charge=1 fault_current=00")
        self.session.record_line("POWER_REGS 03=0a 07=0d 0b=1c")
        self.assertTrue(fault["terminal"])
        self.assertFalse(self.session.completion_verified)
        self.assertEqual(self.session.result, "error")

    def test_fault_cannot_be_overwritten_by_completion_in_same_batch(self):
        self.session.record_line("POWER_CONTROL_FAILURE error=i2c_read disconnect_usb=1")
        self.session.record_line(valid_charge_end())
        self.session.record_line("POWER_REGS 03=0a 07=0d 0b=1c")
        self.session.record_line("USB_CHARGE transition state=4 active=0 verified=1 hold=1")
        self.session.record_line(HELD_POWER)

        self.assertFalse(self.session.completion_verified)
        self.assertEqual(self.session.result, "error")

    def test_completion_rejects_incomplete_or_unverified_held_status(self):
        for status in (
            "USB_CHARGE state=4 active=0 verified=0",
            "USB_CHARGE state=4 active=0",
            "USB_CHARGE transition state=4 active=0 verified=1 hold=0",
        ):
            with self.subTest(status=status), tempfile.TemporaryDirectory() as temporary:
                session = monitor.SessionLog(Path(temporary))
                self.addCleanup(session.finalize, "test", "test_cleanup")
                session.record_line(valid_charge_end())
                session.record_line(status)
                session.record_line("POWER hold=1 error=none charge=1")
                session.record_line("POWER_REGS 03=0a 07=0d 0b=1c")
                session.finalize("test", "test_cleanup")
                self.assertFalse(session.completion_verified)

    def test_completion_rejects_otg_in_following_register_status(self):
        self.session.record_line(valid_charge_end())
        event = self.session.record_line("POWER_REGS 03=0a 07=0d 0b=e0")
        self.assertTrue(event["terminal"])
        self.session.record_line("USB_CHARGE state=4 active=0 verified=1")
        self.session.record_line(HELD_POWER)
        self.assertFalse(self.session.completion_verified)
        self.assertEqual(self.session.result, "error")

    def test_malformed_following_registers_cannot_confirm_completion(self):
        self.session.record_line(valid_charge_end())
        self.session.record_line("USB_CHARGE state=4 active=0 verified=1 hold=1")
        self.session.record_line(HELD_POWER)
        self.session.record_line("POWER_REGS 03=100 07=100 0b=1c")
        self.assertFalse(self.session.completion_verified)
        self.assertNotEqual(self.session.result, "controller_completed")

    def test_manual_charge_end_is_not_a_completion_candidate(self):
        self.session.record_line(valid_charge_end().replace("result=3", "result=2"))
        self.assertIsNone(self.session.completion_candidate)

    def test_charge_end_error_without_charge_test_line_is_terminal(self):
        event = self.session.record_line(valid_charge_end().replace("result=3", "result=9"))
        self.assertTrue(event["terminal"])
        self.assertEqual(self.session.result, "error")


class FakeSerialRunTests(unittest.TestCase):
    def run_fake(self, root, chunks=(), pause_response=PAUSE_RESPONSE, on_read=None, max_runtime=12):
        clock = FakeClock()
        port = FakePort(clock, chunks, pause_response, on_read)
        fake_serial = SimpleNamespace(SerialException=OSError, Serial=lambda **kwargs: port)
        camera = SimpleNamespace(device="COM_FAKE", hwid="USB VID:PID=303A:1001 SER=1051DB40509C")
        with patch.dict(sys.modules, {"serial": fake_serial}), patch.object(monitor, "discover_camera_ports", return_value=[camera]), patch.object(monitor, "time", clock), patch.object(monitor, "notify") as notification:
            directory = monitor.run_monitor(root, max_runtime=max_runtime)
        self.assertFalse(port.is_open)
        self.assertEqual(notification.call_count, 1)
        summary = monitor.json.loads((directory / "summary.json").read_text())
        return directory, port, summary

    def test_fault_drains_received_batch_then_confirms_pause_in_firmware_order(self):
        payload = b"POWER_CONTROL_FAILURE error=i2c_read disconnect_usb=1\nAFTER_FAULT detail=preserved\nPARTIAL_\xd0"
        response = b"\x90\n" + PAUSE_RESPONSE
        with tempfile.TemporaryDirectory() as temporary:
            directory, port, summary = self.run_fake(Path(temporary), [payload], response)
            self.assertEqual([command for _, command in port.writes], [b"p"])
            self.assertTrue(summary["charge_hold_confirmed"])
            self.assertTrue(summary["pause_acknowledged"])
            self.assertEqual(summary["result"], "error")
            self.assertEqual((directory / "serial_raw.bin").read_bytes(), payload + response)
            text = (directory / "serial.log").read_text(encoding="utf-8")
            self.assertIn("AFTER_FAULT detail=preserved", text)
            self.assertIn("PARTIAL_А", text)

    def test_old_hold_evidence_cannot_confirm_new_pause(self):
        payload = ("USB_CHARGE state=5 active=0 verified=1\n" + HELD_POWER + "\n" + HELD_REGS + "\nPOWER_CONTROL_FAILURE error=i2c_read disconnect_usb=1\n").encode()
        response = b"USB_CHARGE state=5 active=0 verified=1\n"
        with tempfile.TemporaryDirectory() as temporary:
            _, port, summary = self.run_fake(Path(temporary), [payload], response)
            self.assertFalse(summary["charge_hold_confirmed"])
            self.assertEqual([command for _, command in port.writes], [b"p"])

    def test_buffered_status_without_pause_ack_cannot_confirm_stop(self):
        payload = b"POWER_CONTROL_FAILURE error=i2c_read disconnect_usb=1\n"
        stale_response = PAUSE_RESPONSE.replace(b"USB_CHARGE pause ok=1 hold=1\n", b"")
        with tempfile.TemporaryDirectory() as temporary:
            _, _, summary = self.run_fake(Path(temporary), [payload], stale_response)
            self.assertFalse(summary["charge_hold_confirmed"])

    def test_pause_ack_does_not_reuse_status_received_before_ack(self):
        payload = b"POWER_CONTROL_FAILURE error=i2c_read disconnect_usb=1\n"
        response = PAUSE_RESPONSE.replace(b"USB_CHARGE pause ok=1 hold=1\n", b"") + b"USB_CHARGE pause ok=1 hold=1\n"
        with tempfile.TemporaryDirectory() as temporary:
            _, _, summary = self.run_fake(Path(temporary), [payload], response)
            self.assertFalse(summary["charge_hold_confirmed"])

    def test_serial_loss_during_pause_keeps_original_error_and_partial_capture(self):
        payload = b"POWER_CONTROL_FAILURE error=i2c_read disconnect_usb=1\npartial"
        with tempfile.TemporaryDirectory() as temporary:
            directory, port, summary = self.run_fake(Path(temporary), [payload, OSError("unplugged")], None)
            self.assertEqual(summary["reason"], "POWER_CONTROL_FAILURE error=i2c_read disconnect_usb=1")
            self.assertFalse(summary["charge_hold_confirmed"])
            self.assertEqual(len(port.writes), 1)
            self.assertIn("SERIAL_PARTIAL partial", (directory / "serial.log").read_text())

    def test_keyboard_interrupt_requests_one_pause_and_finalizes(self):
        with tempfile.TemporaryDirectory() as temporary:
            _, port, summary = self.run_fake(Path(temporary), [KeyboardInterrupt()])
            self.assertEqual(summary["result"], "interrupted")
            self.assertTrue(summary["charge_hold_confirmed"])
            self.assertEqual([command for _, command in port.writes], [b"p"])

    def test_serial_loss_preserves_bytes_without_claiming_hold(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory, port, summary = self.run_fake(Path(temporary), [b"WIFI_AP stop_failed\ntrailing", OSError("unplugged")], pause_response=None)
            self.assertEqual(summary["reason"], "serial_io_failure:OSError")
            self.assertFalse(summary["charge_hold_confirmed"])
            self.assertEqual([command for _, command in port.writes], [b"p"])
            self.assertEqual((directory / "serial_raw.bin").read_bytes(), b"WIFI_AP stop_failed\ntrailing")

    def test_runtime_stale_measurement_and_current_fault_each_pause_once(self):
        lines = (
            "POWER hold=0 available=1 adc_fresh=0 error=none source=1 charge=4 charge_current_valid=0 charge_mA=0 config_charge_limit_mA=128 config_target_mV=4096 input_limit_mA=500 fault_history=00 fault_current=00",
            "POWER hold=0 available=1 adc_fresh=1 error=none source=1 charge=6 charge_current_valid=0 charge_mA=0 config_charge_limit_mA=128 config_target_mV=4096 input_limit_mA=500 fault_history=00 fault_current=02",
        )
        for line in lines:
            with self.subTest(line=line), tempfile.TemporaryDirectory() as temporary:
                _, port, summary = self.run_fake(Path(temporary), [(line + "\n").encode()])
                self.assertEqual(summary["result"], "error")
                self.assertEqual([command for _, command in port.writes], [b"p"])

    def test_polling_every_five_seconds_is_not_replayed_as_operator_input(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory, port, summary = self.run_fake(Path(temporary))
            polls = [when for when, command in port.writes if command == b"i"]
            self.assertEqual(len(polls), 2)
            self.assertAlmostEqual(polls[1] - polls[0], 5, delta=0.16)
            self.assertTrue(summary["charge_hold_confirmed"])
            self.assertEqual((directory / "operator_commands.txt").read_text(), "")
            self.assertEqual((directory / "serial_commands.txt").read_text().splitlines(), ["i", "i", "p"])

    def test_verified_completion_exits_without_sending_pause(self):
        payload = ("USB_CHARGE transition state=4 active=0 verified=1 hold=1\nCHARGE_TEST result=3 active=0 verified=1 hold=1\n" + valid_charge_end() + "\nPOWER_RUNTIME boot_id=1 uptime_ms=10 reset_reason=0\nUSB_CHARGE state=4 active=0 verified=1\nCHARGE_TEST active=0 result=3 verified=1\n" + HELD_POWER + "\n" + HELD_REGS + "\nFINAL_DIAGNOSTIC\n").encode()
        with tempfile.TemporaryDirectory() as temporary:
            directory, port, summary = self.run_fake(Path(temporary), [payload])
            self.assertEqual(summary["result"], "controller_completed")
            self.assertTrue(summary["controller_completion_verified"])
            self.assertTrue(summary["charge_hold_confirmed"])
            self.assertEqual(port.writes, [])
            self.assertIn("FINAL_DIAGNOSTIC", (directory / "serial.log").read_text())

    def test_operator_commands_are_explicit_and_pause_exits_once(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            def queue_commands(port):
                if not port.writes:
                    directory = next((root / "usb_charge_sessions").iterdir())
                    (directory / "operator_commands.txt").write_text("v\ng\np\np\n")
            directory, port, summary = self.run_fake(root, on_read=queue_commands)
            self.assertEqual(summary["reason"], "owner_requested_pause")
            self.assertTrue(summary["charge_hold_confirmed"])
            self.assertEqual([command for _, command in port.writes], [b"v", b"p"])
            self.assertIn("REJECTED_COMMAND", (directory / "serial.log").read_text())

    def test_repeated_safety_errors_send_one_pause_and_notify_once(self):
        payload = b"USB_CHARGE state=3 active=1 verified=0\n" * 3
        with tempfile.TemporaryDirectory() as temporary:
            _, port, summary = self.run_fake(Path(temporary), [payload])
            self.assertEqual(summary["result"], "error")
            self.assertEqual(summary["reason"], "unverified_control")
            self.assertEqual([command for _, command in port.writes], [b"p"])

    def test_completion_confirmation_has_a_deadline(self):
        with tempfile.TemporaryDirectory() as temporary:
            _, port, summary = self.run_fake(Path(temporary), [(valid_charge_end() + "\n").encode()], max_runtime=30)
            self.assertEqual(summary["reason"], "completion_confirmation_timeout")
            self.assertFalse(summary["controller_completion_verified"])
            self.assertEqual(sum(command == b"p" for _, command in port.writes), 1)

    def test_status_timeout_requests_pause(self):
        with tempfile.TemporaryDirectory() as temporary:
            _, port, summary = self.run_fake(Path(temporary), max_runtime=30)
            self.assertEqual(summary["reason"], "power_status_timeout")
            self.assertEqual(sum(command == b"p" for _, command in port.writes), 1)

    def test_usb_open_asserts_dtr_for_telemetry_without_enabling_rts(self):
        with tempfile.TemporaryDirectory() as temporary:
            _, port, _ = self.run_fake(Path(temporary), [OSError("unplugged")])
            self.assertEqual(port.line_state_at_open, (True, False))
            self.assertEqual((port.dtr, port.rts), (True, False))

    def test_serial_open_failure_is_terminal_without_retry_loop(self):
        with tempfile.TemporaryDirectory() as temporary:
            clock = FakeClock()
            port = FakePort(clock)
            port.open = Mock(side_effect=OSError("port is busy"))
            fake_serial = SimpleNamespace(SerialException=OSError, Serial=lambda **kwargs: port)
            camera = SimpleNamespace(device="COM_FAKE", hwid="USB VID:PID=303A:1001 SER=1051DB40509C")
            with patch.dict(sys.modules, {"serial": fake_serial}), patch.object(monitor, "discover_camera_ports", return_value=[camera]), patch.object(monitor, "time", clock), patch.object(monitor, "notify"):
                directory = monitor.run_monitor(Path(temporary), max_runtime=100)
            summary = monitor.json.loads((directory / "summary.json").read_text())
            self.assertEqual(summary["reason"], "serial_open_failure:OSError")
            self.assertEqual(port.open.call_count, 1)

    def test_sessions_have_distinct_directories(self):
        with tempfile.TemporaryDirectory() as temporary:
            first, _, _ = self.run_fake(Path(temporary), [OSError("unplugged")])
            second, _, _ = self.run_fake(Path(temporary), [OSError("unplugged")])
            self.assertNotEqual(first, second)


    def test_stop_file_finalizes_with_confirmed_hold(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            def create_stop(port):
                directory = next((root / "usb_charge_sessions").iterdir())
                (directory / "monitor.stop").touch()
            _, port, summary = self.run_fake(root, on_read=create_stop)
            self.assertEqual(summary["reason"], "owner_requested_stop")
            self.assertTrue(summary["charge_hold_confirmed"])
            self.assertEqual([command for _, command in port.writes], [b"p"])

    def test_runtime_error_sends_one_pause_and_writes_session_summary(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            fake_port = Mock()
            fake_port.is_open = True
            fake_port.write.return_value = 1
            fake_port.in_waiting = 0
            fake_port.read.return_value = b"POWER_CONTROL_FAILURE error=i2c_read disconnect_usb=1\r\n"
            fake_port.port = "COM_FAKE"
            fake_serial = SimpleNamespace(SerialException=OSError, Serial=lambda **kwargs: fake_port)
            camera = SimpleNamespace(device="COM_FAKE", hwid="USB VID:PID=303A:1001 SER=1051DB40509C")

            original_discover = monitor.discover_camera_ports
            original_notify = monitor.notify
            try:
                import sys

                original_serial = sys.modules.get("serial")
                sys.modules["serial"] = fake_serial
                monitor.discover_camera_ports = lambda: [camera]
                monitor.notify = lambda *args, **kwargs: None
                session_dir = monitor.run_monitor(root, max_runtime=2)
            finally:
                monitor.discover_camera_ports = original_discover
                monitor.notify = original_notify
                if original_serial is None:
                    sys.modules.pop("serial", None)
                else:
                    sys.modules["serial"] = original_serial

            self.assertEqual(fake_port.write.call_args_list[0].args, (b"p",))
            self.assertEqual(fake_port.write.call_count, 1)
            self.assertTrue(fake_port.close.called)
            self.assertTrue((session_dir / "serial_raw.bin").is_file())
            self.assertTrue((session_dir / "serial.log").is_file())
            summary = monitor.json.loads((session_dir / "summary.json").read_text())
            self.assertEqual(summary["reason"], "POWER_CONTROL_FAILURE error=i2c_read disconnect_usb=1")
            self.assertTrue(summary["pause_requested"])
            self.assertFalse(summary["charge_hold_confirmed"])


class NotificationTests(unittest.TestCase):
    def test_windows_alert_launches_without_waiting_for_dialog(self):
        with patch.object(monitor.os, "name", "nt"), patch.object(monitor.subprocess, "Popen") as launch:
            monitor.notify("Test alert")
        self.assertEqual(launch.call_count, 1)
        launch.return_value.wait.assert_not_called()
        self.assertIn("MessageBoxW", launch.call_args.args[0][2])

    def test_console_fallback_when_windows_notification_fails(self):
        with patch.object(monitor.os, "name", "nt"), patch.object(monitor.subprocess, "Popen", side_effect=OSError("unavailable")):
            monitor.notify("Test console fallback")

    def test_legacy_positional_root_is_supported(self):
        with tempfile.TemporaryDirectory() as temporary, patch.object(monitor, "run_monitor", return_value=Path(temporary)) as run:
            self.assertEqual(monitor.main([temporary]), 0)
            self.assertEqual(run.call_args.args[0], Path(temporary).resolve())


if __name__ == "__main__":
    unittest.main()
