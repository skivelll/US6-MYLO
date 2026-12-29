import json
import os
import sys
import threading
import unittest
from http.client import HTTPConnection
from pathlib import Path

PACKAGE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PACKAGE))

from app import DiagnosticHTTPServer, gate_enabled  # noqa: E402


class HttpHarnessTests(unittest.TestCase):
    def setUp(self):
        self.previous = os.environ.get("MYLO_DIAGNOSTIC_BUILD")
        os.environ["MYLO_DIAGNOSTIC_BUILD"] = "1"
        self.server = DiagnosticHTTPServer.start_for_test()
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.client = HTTPConnection(self.server.server_address[0], self.server.server_address[1], timeout=2)

    def tearDown(self):
        self.client.close()
        self.server.shutdown()
        self.server.server_close()
        if self.previous is None:
            os.environ.pop("MYLO_DIAGNOSTIC_BUILD", None)
        else:
            os.environ["MYLO_DIAGNOSTIC_BUILD"] = self.previous

    def request(self, method, path, body=None):
        headers = {"Content-Type": "application/json"} if body is not None else {}
        self.client.request(method, path, json.dumps(body).encode() if body is not None else None, headers)
        response = self.client.getresponse()
        raw = response.read()
        return response.status, raw, response.getheader("Content-Type", "")

    def test_enabled_direct_route_and_no_normal_navigation(self):
        status, body, mime = self.request("GET", "/debugging-pc")
        self.assertEqual(status, 200)
        self.assertIn(b"/debugging-pc", body)
        self.assertIn(b"MYLO PC Diagnostics", body)
        self.assertNotIn(b"href=\"/debugging-pc\"", body)

    def test_api_runs_safe_suite_and_returns_diag_report(self):
        status, body, mime = self.request("POST", "/debugging-pc/api/run", {})
        self.assertEqual(status, 200)
        report = json.loads(body)
        self.assertEqual(report["schema"], "mylo.diagnostic.report.v1")
        self.assertIn("summary", report)
        self.assertEqual(report["build"]["diagnostic"], True)

    def test_async_run_accepts_stop_without_blocking_request_thread(self):
        status, body, _ = self.request("POST", "/debugging-pc/api/start", {})
        self.assertEqual(status, 202)
        self.assertTrue(json.loads(body)["accepted"])
        status, body, _ = self.request("POST", "/debugging-pc/api/stop", {})
        self.assertEqual(status, 200)
        report = json.loads(body)
        self.assertTrue(any(step["status"] in ("cancelled", "passed", "manual_required") for step in report["steps"]))

    def test_unknown_paths_and_client_export_paths_are_rejected(self):
        status, _, _ = self.request("GET", "/debugging-pc/../../desktop/app.py")
        self.assertIn(status, (403, 404))
        status, body, _ = self.request("POST", "/debugging-pc/api/export", {"path": "C:/outside/report.json"})
        self.assertEqual(status, 400)
        self.assertIn(b"path", body.lower())

    def test_gate_is_process_configuration_only(self):
        os.environ["MYLO_DIAGNOSTIC_BUILD"] = "0"
        self.assertFalse(gate_enabled())
        server = DiagnosticHTTPServer.start_for_test()
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            client = HTTPConnection(server.server_address[0], server.server_address[1], timeout=2)
            client.request("GET", "/debugging-pc")
            response = client.getresponse()
            self.assertIn(response.status, (403, 404))
            response.read()
            client.close()
        finally:
            server.shutdown()
            server.server_close()


if __name__ == "__main__":
    unittest.main()
