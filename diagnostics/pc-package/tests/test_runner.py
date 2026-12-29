import json
import sys
import threading
import time
import unittest
from pathlib import Path

PACKAGE = Path(__file__).resolve().parents[1]
CORE = PACKAGE.parent / "core"
sys.path.insert(0, str(PACKAGE))
sys.path.insert(0, str(CORE))

from runner import DiagnosticController, STEP_IDS, make_steps


class RunnerContractTests(unittest.TestCase):
    def test_pc_scenarios_are_present_in_stable_order(self):
        self.assertEqual(STEP_IDS, [
            "discovery.read", "catalog.read", "thumbnails.read", "originals.read",
            "integrity.check", "transfer.speed", "local_import.verify",
            "edit.sandbox", "export.sandbox", "reopen.verify", "original.immutable",
            "resync.verify", "conflict.detect", "disconnect.synthetic",
            "filters.manual", "splash.manual", "sounds.manual",
        ])
        steps = make_steps()
        self.assertEqual([step.id for step in steps], STEP_IDS)
        self.assertTrue(all(step.title and step.description for step in steps))
        self.assertTrue(all(any("Аа" in field or "".join(ch for ch in field if ch.isalpha()).lower() != "".join(ch for ch in field if ch.isalpha()) for field in (step.title, step.description)) for step in steps))

    def test_safe_suite_contains_only_non_mutating_non_hardware_host_steps(self):
        controller = DiagnosticController(timeout_s=1)
        report = controller.run_all()
        self.assertEqual(report["schema"], "mylo.diagnostic.report.v1")
        self.assertTrue(report["build"]["diagnostic"])
        self.assertEqual(report["summary"]["blocked"], 2)  # sandbox writes are visible as blocked
        self.assertEqual(report["summary"]["passed"], 12)
        self.assertEqual(report["summary"]["manual_required"], 1)
        self.assertEqual(sum(step["status"] == "pending" for step in report["steps"]), 2)
        for step in report["steps"]:
            self.assertIn(step["status"], ("passed", "blocked", "manual_required", "pending"))
            self.assertNotEqual(step["evidence"], "hardware")

    def test_report_matches_cam3_reference_schema(self):
        from schema_validation import validate

        schema_path = CORE / "DIAGNOSTIC-SCHEMA.json"
        schema = json.loads(schema_path.read_text(encoding="utf-8"))
        report = DiagnosticController(timeout_s=1).report()
        self.assertEqual(validate(report, schema), [])

    def test_sandbox_actions_are_blocked_and_original_fixture_is_unchanged(self):
        controller = DiagnosticController(timeout_s=1)
        before = controller.adapter.original_sha()
        report = controller.run_all()
        blocked = {step["id"]: step for step in report["steps"] if step["status"] == "blocked"}
        self.assertEqual(set(blocked), {"edit.sandbox", "export.sandbox"})
        self.assertEqual(controller.adapter.original_sha(), before)

    def test_manual_step_requires_confirmation_or_explicit_skip(self):
        controller = DiagnosticController(timeout_s=1)
        first = controller.run_step("filters.manual")
        self.assertEqual(first["status"], "manual_required")
        self.assertIn("Откройте", first["manual_instruction"])
        skipped = controller.skip_manual("filters.manual")
        self.assertEqual(skipped["status"], "skipped")

    def test_export_is_json_and_text_with_same_run_id(self):
        controller = DiagnosticController(timeout_s=1)
        controller.run_all()
        exported = controller.export(Path("ignored-by-controller"))
        json_path = PACKAGE / "runtime" / "reports" / exported["json"]
        text_path = PACKAGE / "runtime" / "reports" / exported["txt"]
        data = json.loads(json_path.read_text(encoding="utf-8"))
        self.assertEqual(data["run_id"], controller.report()["run_id"])
        self.assertIn(data["run_id"], text_path.read_text(encoding="utf-8"))
        json_path.unlink()
        text_path.unlink()

    def test_core_timeout_and_stop_keep_partial_results(self):
        from diagnostic_core import DiagnosticRun, Step

        started = threading.Event()

        def wait(ctx):
            started.set()
            while not ctx.cancel_event.is_set():
                time.sleep(0.001)
            ctx.check_cancelled()

        run = DiagnosticRun([Step("wait", "Ожидание", "", "api", "host", "", wait)], timeout_s=1)
        worker = threading.Thread(target=run.run)
        worker.start()
        self.assertTrue(started.wait(1))
        run.stop()
        worker.join(1)
        self.assertEqual(run.report()["steps"][0]["status"], "cancelled")

    def test_scoped_synthetic_confirmation_runs_copy_action_only(self):
        controller = DiagnosticController(timeout_s=1)
        before = controller.adapter.original_sha()
        result = controller.authorize_synthetic("edit.sandbox", "diag-synthetic-readonly-1", "edit.sandbox")
        self.assertEqual(result["status"], "passed")
        self.assertIn("synthetic_copy_created", result["evidence_data"])
        self.assertEqual(controller.adapter.original_sha(), before)
        copies = list((PACKAGE / "runtime" / "sandbox").rglob("synthetic-edit-copy.bin"))
        self.assertEqual(len(copies), 1)
        copies[0].unlink()
        copies[0].parent.rmdir()

    def test_retry_keeps_previous_failure_in_attempt_history(self):
        controller = DiagnosticController(timeout_s=1)
        step = next(item for item in controller.run.steps if item.id == "catalog.read")
        original_action = step.action
        step.action = lambda ctx: (_ for _ in ()).throw(RuntimeError("synthetic first failure"))
        first = controller.run_step("catalog.read")
        self.assertEqual(first["status"], "failed")
        step.action = original_action
        second = controller.retry("catalog.read")
        self.assertEqual(second["status"], "passed")
        self.assertEqual(len(second["attempts"]), 1)
        self.assertEqual(second["attempts"][0]["status"], "failed")

    def test_safe_suite_does_not_advance_past_unconfirmed_manual_step(self):
        controller = DiagnosticController(timeout_s=1)
        first = controller.run_all()
        self.assertEqual(first["steps"][14]["status"], "manual_required")
        second = controller.run_all()
        self.assertEqual(second["steps"][14]["status"], "manual_required")
        self.assertEqual(second["steps"][15]["status"], "pending")

    def test_async_controller_stop_marks_active_step_cancelled(self):
        controller = DiagnosticController(timeout_s=1)
        step = controller.run.steps[0]
        entered = threading.Event()

        def wait(ctx):
            entered.set()
            while not ctx.cancel_event.is_set():
                time.sleep(0.001)
            ctx.check_cancelled()

        step.action = wait
        controller.start_run()
        self.assertTrue(entered.wait(1))
        controller.stop()
        controller._worker.join(1)
        self.assertEqual(controller.report()["steps"][0]["status"], "cancelled")


if __name__ == "__main__":
    unittest.main()
