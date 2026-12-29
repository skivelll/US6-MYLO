import json
import sys
import threading
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from diagnostic_core import DiagnosticError, DiagnosticRun, ResourceBusy, ResourceOwner, Step, TestDataCapability, export_json, export_text
from adapters import safe_steps
from schema_validation import validate


class FakeAdapter:
    def discovery(self): return {"available": True}
    def status(self): return {"state": "idle"}
    def catalog(self): return {"count": 0}
    def thumbnail(self, name): return {"name": name}
    def original(self, name): return {"name": name}
    def checksum(self, name): return {"sha256": "synthetic"}


class DiagnosticCoreTests(unittest.TestCase):
    def test_schema_has_contract_enums_and_required_fields(self):
        schema=json.loads((ROOT / "DIAGNOSTIC-SCHEMA.json").read_text(encoding="utf-8"))
        step=schema["$defs"]["step"]
        self.assertIn("evidence", step["required"])
        self.assertIn("evidence_data", step["required"])
        self.assertIn("attempts", step["properties"])
        self.assertIn("timed_out", schema["$defs"]["status"]["enum"])
        sample=DiagnosticRun([Step("valid", "Valid", "", "api", "host", "", lambda ctx: "ok")]).run()
        self.assertEqual(validate(sample,schema), [])
        sample["steps"][0]["status"]="unknown"
        self.assertTrue(validate(sample,schema))

    def test_safe_suite_is_ordered_and_read_only(self):
        steps=safe_steps(FakeAdapter())
        self.assertEqual([s.id for s in steps], ["discovery.read", "status.read", "catalog.read"])
        self.assertTrue(all(not s.destructive and not s.requires_hardware for s in steps))
        self.assertEqual(DiagnosticRun(steps).run()["summary"]["passed"], 3)

    def test_timeout_preserves_step(self):
        def slow(ctx): time.sleep(.15)
        report=DiagnosticRun([Step("slow", "Slow", "", "api", "host", "", slow)], timeout_s=.01).run()
        self.assertEqual(report["steps"][0]["status"], "timed_out")
        self.assertEqual(report["steps"][0]["error_code"], "TIMEOUT")

    def test_timed_out_noncooperative_action_keeps_resource_until_exit(self):
        release=threading.Event(); owner=ResourceOwner()
        run=DiagnosticRun([Step("stuck", "Stuck", "", "api", "host", "", lambda ctx: release.wait(.5))], owner=owner, resource="shared", timeout_s=.01)
        run.run()
        with self.assertRaises(ResourceBusy): owner.acquire("shared")
        release.set(); time.sleep(.03); owner.acquire("shared"); owner.release("shared")

    def test_cancellation_marks_active_step(self):
        started=threading.Event()
        def wait(ctx):
            started.set()
            while not ctx.cancel_event.is_set(): time.sleep(.005)
            ctx.check_cancelled()
        run=DiagnosticRun([Step("wait", "Wait", "", "api", "host", "", wait)], timeout_s=1)
        worker=threading.Thread(target=run.run); worker.start(); self.assertTrue(started.wait(1)); run.stop(); worker.join(1)
        self.assertEqual(run.report()["steps"][0]["status"], "cancelled")

    def test_retry_preserves_previous_failure(self):
        calls=[]
        def fail_then_pass(ctx):
            calls.append(1)
            if len(calls)==1: raise DiagnosticError("SYNTHETIC", "first failure")
            return {"ok": True}
        step=Step("retry", "Retry", "", "api", "host", "", fail_then_pass)
        run=DiagnosticRun([step]); run.run(); run.retry("retry")
        self.assertEqual(step.status, "passed"); self.assertEqual(len(step.attempts), 1)
        self.assertEqual(step.attempts[0]["error_code"], "SYNTHETIC")

    def test_bounded_reconnect_records_each_attempt_and_recovers(self):
        class Reconnector:
            def __init__(self): self.calls=[]
            def reconnect(self, attempt): self.calls.append(attempt); return attempt == 2
        reconnector=Reconnector()
        step=Step("reconnect", "Reconnect", "", "api", "host", "", lambda ctx: {"connected": ctx.reconnect_bounded() == 2})
        report=DiagnosticRun([step], reconnect=reconnector, reconnect_limit=3).run()
        self.assertEqual(report["steps"][0]["status"], "passed")
        self.assertEqual(reconnector.calls, [1,2])
        self.assertEqual(report["steps"][0]["evidence_data"]["reconnect_attempts"], [{"attempt":1,"connected":False},{"attempt":2,"connected":True}])

    def test_lost_connection_fails_after_bounded_reconnect(self):
        class Reconnector:
            def reconnect(self, attempt): return False
        step=Step("lost", "Lost", "", "api", "host", "", lambda ctx: ctx.reconnect_bounded())
        result=DiagnosticRun([step], reconnect=Reconnector(), reconnect_limit=2).run()["steps"][0]
        self.assertEqual(result["status"], "failed"); self.assertEqual(result["error_code"], "RECONNECT_EXHAUSTED")
        self.assertEqual(len(result["evidence_data"]["reconnect_attempts"]), 2)

    def test_duplicate_start_is_blocked_by_resource_owner(self):
        owner=ResourceOwner(); gate=threading.Event()
        def wait(ctx): gate.wait(1)
        first=DiagnosticRun([Step("one", "One", "", "api", "host", "", wait)], owner=owner, resource="same")
        thread=threading.Thread(target=first.run); thread.start(); time.sleep(.02)
        with self.assertRaises(DiagnosticError): DiagnosticRun([], owner=owner, resource="same").run()
        gate.set(); thread.join(1)

    def test_manual_confirmation_and_explicit_skip(self):
        step=Step("manual", "Manual", "", "manual", "host", "", lambda ctx: "done", manual_instruction="Подтвердите проверку.")
        run=DiagnosticRun([step]); run.run(); self.assertEqual(step.status, "manual_required")
        run.skip_manual("manual"); self.assertEqual(step.status, "skipped")
        step2=Step("manual2", "Manual", "", "manual", "host", "", lambda ctx: "done", manual_instruction="Подтвердите.")
        run2=DiagnosticRun([step2]); run2.run(); run2.confirm_manual("manual2"); run2.run(); self.assertEqual(step2.status, "passed")

    def test_destructive_and_hardware_are_blocked(self):
        destructive=Step("delete", "Delete", "", "api", "host", "", lambda ctx: "bad", destructive=True)
        hardware=Step("usb", "USB", "", "hardware", "hardware", "", lambda ctx: "bad", requires_hardware=True)
        report=DiagnosticRun([destructive, hardware]).run()
        self.assertEqual([s["status"] for s in report["steps"]], ["blocked", "blocked"])
        self.assertEqual(report["summary"]["blocked"], 2)

    def test_destructive_requires_test_data_capability_and_explicit_confirmation(self):
        step=Step("delete", "Delete", "", "api", "host", "Delete exactly synthetic fixture A", lambda ctx: "synthetic deletion", destructive=True, read_only=False, idempotent=False)
        run=DiagnosticRun([step], test_data_capability=TestDataCapability("fixture-a", frozenset({"delete"}))); run.run(); self.assertEqual(step.status, "blocked")
        with self.assertRaises(ValueError): run.authorize_destructive("delete", "Удалить что-нибудь")
        run.authorize_destructive("delete", "fixture-a|delete|Delete exactly synthetic fixture A")
        run.run(); self.assertEqual(step.status, "passed")

    def test_redaction_and_json_txt_export(self):
        step=Step("secret", "Secret", "", "api", "host", "", lambda ctx: {"token": "abc", "path": "C:/private/photo.jpg", "safe": "ok"})
        report=DiagnosticRun([step]).run()
        self.assertEqual(report["steps"][0]["evidence_data"]["token"], "[REDACTED]")
        with self.subTest("exports"):
            import tempfile
            with tempfile.TemporaryDirectory() as td:
                jp=Path(td)/"report.json"; tp=Path(td)/"report.txt"; export_json(report,jp); export_text(report,tp)
                self.assertEqual(json.loads(jp.read_text(encoding="utf-8"))["run_id"], report["run_id"])
                text=tp.read_text(encoding="utf-8")
                self.assertIn(report["run_id"], text); self.assertIn("secret | passed", text)

    def test_partial_results_are_preserved_after_stop(self):
        started=threading.Event()
        def wait(ctx): started.set(); ctx.cancel_event.wait(1); ctx.check_cancelled()
        steps=[Step("done", "Done", "", "api", "host", "", lambda ctx: "ok"), Step("wait", "Wait", "", "api", "host", "", wait), Step("later", "Later", "", "api", "host", "", lambda ctx: "bad")]
        run=DiagnosticRun(steps); worker=threading.Thread(target=run.run); worker.start(); self.assertTrue(started.wait(1)); run.stop(); worker.join(1)
        report=run.report(); self.assertEqual([s["status"] for s in report["steps"][:2]], ["passed", "cancelled"]); self.assertEqual(report["steps"][2]["status"], "pending")

    def test_manual_observation_redaction(self):
        run=DiagnosticRun([]); run.record_manual_observation("token=secret C:/private/photo.jpg")
        self.assertNotIn("secret", json.dumps(run.report()["manual_observations"]))
        self.assertNotIn("C:/private", json.dumps(run.report()["manual_observations"]))

    def test_report_order_and_hardware_cannot_pass_from_fixture(self):
        steps=[Step("b", "B", "", "api", "host", "", lambda ctx: "b"), Step("a", "A", "", "api", "host", "", lambda ctx: "a")]
        report=DiagnosticRun(steps).run(); self.assertEqual([x["id"] for x in report["steps"]], ["b", "a"])
        hardware=Step("h", "H", "", "hardware", "hardware", "", lambda ctx: "fixture", requires_hardware=True)
        self.assertEqual(DiagnosticRun([hardware]).run()["steps"][0]["status"], "blocked")


if __name__ == "__main__": unittest.main()
