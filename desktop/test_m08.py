"""M08 virtual host end-to-end regressions. Synthetic package fixtures only."""
import base64
import json
from pathlib import Path
import tempfile
import time
import os
import subprocess
import sys
import unittest
import uuid

from .m08_service import M08Service
from .app import Gallery, Server
from .test_desktop import request

ROOT = Path(__file__).resolve().parents[1]
VECTORS = ROOT / "build/codex/m083/vectors"


class M08Host(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="m08-r2-")
        self.addCleanup(self.tmp.cleanup)
        self.service = M08Service(Path(self.tmp.name), ROOT)

    def test_http_virtual_mode_and_status_require_local_action(self):
        server = Server(Gallery(Path(self.tmp.name)), 0)
        server.m08 = self.service
        server.timeout = 2
        thread = __import__("threading").Thread(target=server.run, args=(30,), daemon=True)
        thread.start()
        try:
            from urllib.parse import urlsplit
            _, _, cookie = request(server.server_port, urlsplit(server.invitation).path)
            status, body, _ = request(server.server_port, "/api/m08/status", cookie)
            self.assertEqual(status, 200)
            self.assertEqual(json.loads(body)["mode"], "production")
            status, body, _ = request(server.server_port, "/api/m08/virtual/enable", cookie,
                "POST", {"mode":"virtual-test"}, **{"X-Mylo-Mode":"user-action", "Origin": server.origin})
            self.assertEqual(status, 200)
            self.assertEqual(json.loads(body)["mode"], "virtual-test")
            status, body, _ = request(server.server_port, "/api/m08/virtual/enable", cookie,
                "POST", {"mode":"virtual-test"}, **{"Origin": server.origin})
            self.assertEqual(status, 403)
            self.assertIn("\u0434\u0435\u0439\u0441\u0442\u0432\u0438\u0435 \u043f\u043e\u043b\u044c\u0437\u043e\u0432\u0430\u0442\u0435\u043b\u044f", json.loads(body)["error"].lower())
        finally:
            server.closing.set()
            server.server_close()
            thread.join(2)
            self.assertFalse(thread.is_alive(), "M08 HTTP server thread must stop before socket close")

    def finish(self, timeout=10):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            status = self.service.status()
            if not status["job"].get("running"):
                return status
            time.sleep(.02)
        self.fail("M08 host operation timeout")

    def start_file(self, name="valid.mylo-fw", fault=None):
        package = (VECTORS / name).read_bytes()
        return self.service.start(base64.b64encode(package).decode("ascii"), True, uuid.uuid4().hex, fault)

    def test_production_stays_blocked_and_mode_needs_exact_explicit_action(self):
        self.assertEqual(self.service.status()["mode"], "production")
        self.assertFalse(self.service.status()["installAllowed"])
        with self.assertRaises(PermissionError):
            self.start_file()
        with self.assertRaises(ValueError):
            self.service.enable_virtual_from_request({"mode": "virtual-test", "device": "physical"})
        self.assertEqual(self.service.mode, "production")

    def test_full_signed_virtual_flow_and_history_restart(self):
        self.service.enable_virtual()
        self.start_file()
        status = self.finish()
        if not status["job"].get("result"):
            raise AssertionError(f"M08 worker failed: {status['job']}; {self.service.log_path.read_text(encoding='utf-8')}")
        result = status["job"]["result"]
        self.assertEqual(result["phase"], "CONFIRMED")
        self.assertEqual(result["device_id"], "synthetic-camera")
        self.assertEqual(result["version"], "1.1.0")
        self.assertEqual(result["build_id"], "b" * 24)
        self.assertTrue(result["image_sha256"])
        self.assertEqual(len(result["progress"]), 6)
        self.assertEqual(len(status["history"]), 1)
        restarted = M08Service(Path(self.tmp.name), ROOT)
        restarted.enable_virtual()
        self.assertEqual(restarted.status()["history"], status["history"])
        self.assertEqual(restarted.virtual_status()["build_id"], "b" * 24)
        self.assertEqual(restarted.virtual_status()["release_seq"], 11)
        self.assertEqual(restarted.status()["job"]["op_id"], status["job"]["op_id"])
        self.assertEqual(restarted.status()["job"]["result"]["package_id"], status["job"]["result"]["package_id"])

    def test_interrupted_persisted_operation_requires_explicit_reconciliation(self):
        op_id = uuid.uuid4().hex
        self.service.enable_virtual()
        self.service._write_record({"schema":1,"op_id":op_id,"package_id":"1"*64,
                                    "device_id":"synthetic-camera","phase":"RUNNING",
                                    "progress":[{"phase":"Р СџР ВµРЎР‚Р ВµР Т‘Р В°РЎвЂЎР В°"}],"result":None,"error":None})
        restarted = M08Service(Path(self.tmp.name), ROOT)
        restarted.enable_virtual()
        status = restarted.status()
        self.assertEqual(status["job"]["phase"], "RECOVERY_REQUIRED")
        self.assertIsNone(status["job"]["result"])
        self.assertEqual(status["job"]["op_id"], op_id)
        self.assertEqual(status["history"], [])
        self.assertEqual(status["device"]["build_id"], "a" * 24)
        with self.assertRaisesRegex(RuntimeError, "\u0442\u0440\u0435\u0431\u0443\u0435\u0442 \u0441\u0432\u0435\u0440\u043a\u0438"):
            restarted.start(base64.b64encode((VECTORS/"valid.mylo-fw").read_bytes()).decode(), True, uuid.uuid4().hex)
        restarted.reconcile_virtual(op_id, "synthetic-camera")
        self.assertEqual(restarted.status()["job"]["phase"], "FAILED")

    def test_operation_id_replay_is_rejected_and_does_not_change_record(self):
        self.service.enable_virtual()
        package = base64.b64encode((VECTORS/"valid.mylo-fw").read_bytes()).decode()
        op_id = uuid.uuid4().hex
        self.service.start(package, True, op_id)
        first = self.finish()
        self.assertEqual(first["job"]["result"]["op_id"], op_id)
        record_before = self.service.record_path.read_bytes()
        with self.assertRaisesRegex(ValueError, "already used"):
            self.service.start(package, True, op_id)
        self.assertEqual(self.service.record_path.read_bytes(), record_before)

    def test_operation_record_atomic_replace_retries_transient_windows_permission_error(self):
        import unittest.mock
        self.service._write_record({"schema": 1, "op_id": uuid.uuid4().hex, "phase": "STARTING"})
        record = {"schema": 1, "op_id": uuid.uuid4().hex, "phase": "RUNNING"}
        replace = os.replace
        attempts = []
        def intermittent(source, destination):
            attempts.append(1)
            if len(attempts) == 1:
                raise PermissionError(13, "transient rename contention")
            return replace(source, destination)
        with unittest.mock.patch("desktop.m08_service.os.replace", side_effect=intermittent):
            self.service._write_record(record)
        self.assertEqual(len(attempts), 2)
        self.assertEqual(json.loads(self.service.record_path.read_text(encoding="utf-8")), record)

    def test_signature_and_revision_fail_closed(self):
        self.service.enable_virtual()
        self.start_file("signature.mylo-fw")
        bad_signature = self.finish()
        self.assertIsNone(bad_signature["job"]["result"])
        self.assertIn("signature", bad_signature["job"]["error"].lower())
        self.start_file(fault="wrong-revision")
        bad_revision = self.finish()
        self.assertIsNone(bad_revision["job"]["result"])
        self.assertEqual(bad_revision["history"], [])

    def test_unknown_key_and_bad_package_fail_closed(self):
        self.service.enable_virtual()
        self.start_file("unknown-key.mylo-fw")
        unknown = self.finish()
        self.assertIsNone(unknown["job"]["result"])
        self.assertEqual(unknown["history"], [])
        self.start_file("payload.mylo-fw")
        damaged = self.finish()
        self.assertIsNone(damaged["job"]["result"])

    def test_disconnect_device_substitution_and_unconfirmed_result(self):
        self.service.enable_virtual()
        self.start_file(fault="disconnect")
        self.assertIsNone(self.finish()["job"]["result"])
        self.start_file(fault="substitute-device")
        self.assertIsNone(self.finish()["job"]["result"])
        self.start_file(fault="lost-ack")
        lost = self.finish()
        self.assertIsNone(lost["job"]["result"])
        self.assertTrue(lost["job"]["error"])
        self.assertEqual(lost["history"], [])

    def test_repeated_direction_and_rollback_faults(self):
        self.service.enable_virtual()
        self.start_file("valid.mylo-fw")
        self.assertEqual(self.finish()["job"]["result"]["version"], "1.1.0")
        self.start_file("reverse.mylo-fw")
        reverse = self.finish()
        self.assertIsNone(reverse["job"]["result"])
        self.assertIn("DOWNGRADE", reverse["job"]["error"])
        self.assertEqual(len(reverse["history"]), 1)
        self.assertEqual(reverse["history"][0]["version"], "1.1.0")

    def test_start_rejects_invalid_base64_and_size(self):
        self.service.enable_virtual()
        for encoded in ("%%%", "", base64.b64encode(b"tiny").decode(),
                        base64.b64encode(b"x" * 6_557_781).decode()):
            with self.subTest(size=len(encoded)), self.assertRaises(ValueError):
                self.service.start(encoded, True, uuid.uuid4().hex)

    def test_missing_portable_resource_is_reported_before_start(self):
        self.service.enable_virtual()
        self.service.resource_root = Path(self.tmp.name) / "missing"
        with self.assertRaisesRegex(RuntimeError, "\u041d\u0435\u0434\u043e\u0441\u0442\u0430\u044e\u0449\u0438\u0439 \u0440\u0435\u0441\u0443\u0440\u0441 M08"): 
            self.start_file()

    def test_packaged_host_flow_without_system_node_in_cyrillic_path(self):
        freeze_root = ROOT / "build/opencode-usb/m08-r7/freeze"
        exe = freeze_root / "dist/US6-MYLO-M08-R7.exe"
        if not exe.is_file():
            self.skipTest("R7 portable EXE has not been built")
        manifest = freeze_root / "build-inputs.json"
        if not manifest.is_file():
            self.skipTest("R7 portable EXE has no current-source build manifest")
        inputs = json.loads(manifest.read_text(encoding="utf-8-sig"))
        for relative, expected_hash in inputs["source_sha256"].items():
            digest = __import__("hashlib").sha256((ROOT / relative).read_bytes()).hexdigest()
            self.assertEqual(digest, expected_hash, f"portable EXE is stale: {relative}")
        for relative, expected_hash in inputs["test_sha256"].items():
            digest = __import__("hashlib").sha256((ROOT / relative).read_bytes()).hexdigest()
            self.assertEqual(digest, expected_hash, f"portable test input changed: {relative}")
        self.assertEqual(__import__("hashlib").sha256(exe.read_bytes()).hexdigest(), inputs["exe_sha256"])
        self.assertEqual(__import__("hashlib").sha256((ROOT / inputs["node_path"]).read_bytes()).hexdigest(), inputs["node_sha256"])
        parent = Path(tempfile.mkdtemp(prefix="M08 space "))
        original_localappdata = os.environ.get("LOCALAPPDATA")
        try:
            work = parent / "Studio test"
            work.mkdir()
            copied = work / exe.name
            copied.write_bytes(exe.read_bytes())
            data = work / "M08 data"
            data.mkdir()
            env = dict(os.environ)
            env["PATH"] = os.pathsep.join([r"C:\Windows\System32", r"C:\Windows"])
            try:
                os.environ["LOCALAPPDATA"] = str(data)
                env["LOCALAPPDATA"] = str(data)
            except OSError:
                pass
            process = subprocess.Popen([str(copied), "--demo", "--no-browser", "--idle", "60",
                                        "--data", str(data)], env=env, stdout=subprocess.DEVNULL,
                                       stderr=subprocess.DEVNULL)
            try:
                session = data / "session.json"
                end = time.monotonic() + 20
                while time.monotonic() < end and not session.exists():
                    time.sleep(.05)
                self.assertTrue(session.exists(), "portable Studio startup timed out")
                info = json.loads(session.read_text(encoding="utf-8"))
                from http.client import HTTPConnection
                port, secret = info["port"], info["secret"]
                def call(path, method="GET", payload=None, cookie="", extra=None):
                    conn = HTTPConnection("127.0.0.1", port, timeout=15)
                    try:
                        headers = {"Cookie": cookie, "Content-Type": "application/json", "Host": f"127.0.0.1:{port}", **(extra or {})}
                        if method in ("POST", "PUT"):
                            headers.setdefault("Origin", f"http://127.0.0.1:{port}")
                        conn.request(method, path, json.dumps(payload) if payload is not None else None,
                            headers)
                        response = conn.getresponse()
                        return response.status, response.read(), response.getheader("Set-Cookie", "")
                    finally:
                        conn.close()
                code, _, set_cookie = call("/open/" + secret)
                self.assertEqual(code, 303)
                cookie = set_cookie.split(";", 1)[0]
                code, body, _ = call("/api/m08/status", cookie=cookie)
                self.assertEqual(code, 200, body)
                self.assertFalse(json.loads(body)["installAllowed"])
                package = base64.b64encode((VECTORS / "valid.mylo-fw").read_bytes()).decode()
                op_id = uuid.uuid4().hex
                code, body, _ = call("/api/m08/virtual/start", "POST", {"package": package, "consent": True, "op_id": op_id}, cookie,
                                      {"Origin": f"http://127.0.0.1:{port}"})
                self.assertEqual(code, 403, body)
                code, body, _ = call("/api/m08/virtual/enable", "POST", {"mode": "virtual-test"}, cookie,
                                     {"X-Mylo-Mode": "user-action", "Origin": f"http://127.0.0.1:{port}"})
                self.assertEqual(code, 200, body)
                code, body, _ = call("/api/m08/virtual/start", "POST", {"package": package, "consent": True, "op_id": op_id}, cookie,
                                      {"Origin": f"http://127.0.0.1:{port}"})
                self.assertEqual(code, 202, body)
                self.assertEqual(json.loads(body)["job"]["op_id"], op_id)
                self.assertEqual(json.loads(body)["job"]["package_id"], __import__("hashlib").sha256((VECTORS / "valid.mylo-fw").read_bytes()[:10 + int.from_bytes((VECTORS / "valid.mylo-fw").read_bytes()[8:10], "little")]).hexdigest())
                self.assertTrue(json.loads(body)["job"]["running"])
                end = time.monotonic() + 20
                state = json.loads(body)
                while time.monotonic() < end:
                    _, body, _ = call("/api/m08/status", cookie=cookie)
                    state = json.loads(body)
                    if not state["job"].get("running"):
                        break
                    time.sleep(.05)
                self.assertEqual(state["job"]["result"]["phase"], "CONFIRMED", state)
                self.assertEqual(state["job"]["op_id"], op_id)
                time.sleep(.05)
                _, body, _ = call("/api/m08/status", cookie=cookie)
                state = json.loads(body)
                self.assertEqual(state["job"]["result"]["phase"], "CONFIRMED", state)
                self.assertEqual(len(state["history"]), 1)
                code, body, _ = call("/api/m08/virtual/disable", "POST", {}, cookie,
                                     {"Origin": f"http://127.0.0.1:{port}", "X-Mylo-Mode": "user-action"})
                self.assertEqual(code, 200, body)
                code, body, _ = call("/api/m08/status", cookie=cookie)
                self.assertEqual(json.loads(body)["mode"], "production", body)
                self.assertFalse(json.loads(body)["installAllowed"])
                code, body, _ = call("/api/m08/virtual/enable", "POST", {"mode": "virtual-test"}, cookie,
                                     {"X-Mylo-Mode": "user-action", "Origin": f"http://127.0.0.1:{port}"})
                self.assertEqual(code, 200, body)
                _, body, _ = call("/api/m08/status", cookie=cookie)
                self.assertEqual(len(json.loads(body)["history"]), 1, body)
                code, body, _ = call("/api/m08/virtual/disable", "POST", {}, cookie,
                                     {"Origin": f"http://127.0.0.1:{port}", "X-Mylo-Mode": "user-action"})
                self.assertEqual(code, 200, body)
                code, body, _ = call("/api/m08/status", cookie=cookie)
                self.assertEqual(json.loads(body)["mode"], "production", body)
                self.assertFalse(json.loads(body)["installAllowed"])
                code, body, _ = call("/api/m08/virtual/enable", "POST", {"mode": "virtual-test"}, cookie,
                                     {"Origin": f"http://127.0.0.1:{port}", "X-Mylo-Mode": "user-action"})
                self.assertEqual(code, 200, body)
                _, body, _ = call("/api/m08/status", cookie=cookie)
                self.assertEqual(len(json.loads(body)["history"]), 1, body)
            finally:
                if process.poll() is None:
                    try:
                        code, _, _ = call("/api/close", "POST", {}, cookie)
                        self.assertEqual(code, 200)
                    except Exception:
                        process.terminate()
                try:
                    process.wait(timeout=4)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=2)
                lock = data / "instance.lock"
                if lock.exists():
                    lock.unlink()
                self.assertIsNotNone(process.poll())
        finally:
            if original_localappdata is None:
                os.environ.pop("LOCALAPPDATA", None)
            else:
                os.environ["LOCALAPPDATA"] = original_localappdata
            import shutil
            shutil.rmtree(parent, ignore_errors=True)

    def test_stale_status_and_cutover_never_report_success(self):
        self.service.enable_virtual()
        self.start_file(fault="stale-status")
        stale = self.finish()
        self.assertIsNone(stale["job"]["result"])
        self.assertIn("STALE_STATUS", stale["job"]["error"])
        self.service.reconcile_virtual(stale["job"]["op_id"], "synthetic-camera")
        self.start_file(fault="cut-switch")
        cut = self.finish()
        self.assertIsNone(cut["job"]["result"])
        self.assertEqual(cut["history"], [])


if __name__ == "__main__":
    unittest.main()


