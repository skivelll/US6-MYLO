"""Isolated loopback harness for the PC diagnostic UI; not product integration."""
from __future__ import annotations

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
from urllib.parse import urlsplit

from runner import DiagnosticController, PACKAGE

STATIC = PACKAGE / "static"
_SAFE_EXPORT = re.compile(r"^diag-[0-9a-f]{32}\.(json|txt)$")


def gate_enabled() -> bool:
    return os.environ.get("MYLO_DIAGNOSTIC_BUILD", "").strip() == "1"


class DiagnosticHTTPServer(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, address, handler):
        super().__init__(address, handler)
        self.controller = DiagnosticController()

    @classmethod
    def start_for_test(cls):
        return cls(("127.0.0.1", 0), Handler)


class Handler(BaseHTTPRequestHandler):
    server: DiagnosticHTTPServer

    def log_message(self, format, *args):
        return

    def _reply(self, status: int, body: bytes, content_type: str = "application/json; charset=utf-8"):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Content-Security-Policy", "default-src 'self'; img-src 'self' data:; style-src 'self'; script-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'")
        self.end_headers()
        self.wfile.write(body)

    def _json(self, status: int, value):
        return self._reply(status, json.dumps(value, ensure_ascii=False).encode("utf-8"))

    def _body(self):
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            raise ValueError("Invalid content length")
        if not 0 <= length <= 8192:
            raise ValueError("Request body too large")
        data = self.rfile.read(length) if length else b"{}"
        value = json.loads(data.decode("utf-8"))
        if not isinstance(value, dict):
            raise ValueError("JSON object required")
        return value

    def _dispatch(self):
        if not gate_enabled():
            return self._reply(404, b"Not found", "text/plain; charset=utf-8")
        path = urlsplit(self.path).path
        if path == "/favicon.ico" and self.command == "GET":
            self.send_response(204)
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            return
        if path == "/debugging-pc" or path == "/debugging-pc/":
            if self.command != "GET":
                return self._reply(405, b"Method not allowed", "text/plain; charset=utf-8")
            page = STATIC / "debugging-pc.html"
            return self._reply(200, page.read_bytes(), "text/html; charset=utf-8")
        assets = {
            "/debugging-pc/static/debugging-pc.css": ("debugging-pc.css", "text/css; charset=utf-8"),
            "/debugging-pc/static/debugging-pc.js": ("debugging-pc.js", "text/javascript; charset=utf-8"),
        }
        if path in assets and self.command == "GET":
            filename, mime = assets[path]
            return self._reply(200, (STATIC / filename).read_bytes(), mime)
        if path == "/debugging-pc/api/report" and self.command == "GET":
            return self._json(200, self.server.controller.report())
        if path == "/debugging-pc/api/status" and self.command == "GET":
            active = self.server.controller._worker is not None and self.server.controller._worker.is_alive()
            return self._json(200, {"running": active, "report": self.server.controller.report()})
        if path == "/debugging-pc/api/start" and self.command == "POST":
            try:
                body = self._body()
                if body:
                    return self._json(400, {"error": "request options are not accepted"})
                return self._json(202, self.server.controller.start_run())
            except RuntimeError as exc:
                return self._json(409, {"error": "RUN_BUSY", "message": str(exc)})
        if path == "/debugging-pc/api/run" and self.command == "POST":
            try:
                self._body()
                return self._json(200, self.server.controller.run_all())
            except Exception as exc:
                return self._json(409, {"error": type(exc).__name__, "message": str(exc)})
        if path == "/debugging-pc/api/step" and self.command == "POST":
            try:
                body = self._body()
                if set(body) != {"step_id"} or not isinstance(body["step_id"], str):
                    raise ValueError("Expected step_id only")
                return self._json(202, self.server.controller.start_step(body["step_id"]))
            except KeyError:
                return self._json(404, {"error": "UNKNOWN_STEP"})
            except Exception as exc:
                return self._json(400, {"error": type(exc).__name__, "message": str(exc)})
        if path == "/debugging-pc/api/stop" and self.command == "POST":
            self.server.controller.stop()
            return self._json(200, self.server.controller.report())
        if path in ("/debugging-pc/api/retry", "/debugging-pc/api/manual/confirm", "/debugging-pc/api/manual/skip") and self.command == "POST":
            try:
                body = self._body()
                if set(body) != {"step_id"} or not isinstance(body["step_id"], str):
                    raise ValueError("Expected step_id only")
                if path.endswith("/retry"):
                    value = self.server.controller.retry(body["step_id"])
                elif path.endswith("/confirm"):
                    value = self.server.controller.confirm_manual(body["step_id"])
                else:
                    value = self.server.controller.skip_manual(body["step_id"])
                return self._json(200, value)
            except (KeyError, ValueError) as exc:
                return self._json(400, {"error": type(exc).__name__, "message": str(exc)})
        if path == "/debugging-pc/api/authorize-synthetic" and self.command == "POST":
            try:
                body = self._body()
                if set(body) != {"step_id", "dataset_id", "action"}:
                    raise ValueError("Expected step_id, dataset_id and action only")
                value = self.server.controller.authorize_synthetic(body["step_id"], body["dataset_id"], body["action"])
                return self._json(200, value)
            except (KeyError, ValueError) as exc:
                return self._json(400, {"error": type(exc).__name__, "message": str(exc)})
        if path == "/debugging-pc/api/export" and self.command == "POST":
            try:
                body = self._body()
                if body:
                    return self._json(400, {"error": "client path or options are not accepted"})
                return self._json(200, self.server.controller.export(PACKAGE / "runtime"))
            except Exception as exc:
                return self._json(500, {"error": type(exc).__name__})
        if path.startswith("/debugging-pc/api/download/") and self.command == "GET":
            name = path.rsplit("/", 1)[-1]
            if not _SAFE_EXPORT.fullmatch(name):
                return self._reply(404, b"Not found", "text/plain; charset=utf-8")
            path_on_disk = PACKAGE / "runtime" / "reports" / name
            if not path_on_disk.is_file():
                return self._reply(404, b"Not found", "text/plain; charset=utf-8")
            mime = "application/json; charset=utf-8" if name.endswith(".json") else "text/plain; charset=utf-8"
            return self._reply(200, path_on_disk.read_bytes(), mime)
        return self._reply(404, b"Not found", "text/plain; charset=utf-8")

    def do_GET(self):
        self._dispatch()

    def do_POST(self):
        self._dispatch()

    def do_PUT(self):
        self._dispatch()

    def do_DELETE(self):
        self._dispatch()


def main():
    if not gate_enabled():
        raise SystemExit("Diagnostic route disabled. Set MYLO_DIAGNOSTIC_BUILD=1 for this isolated harness.")
    server = DiagnosticHTTPServer(("127.0.0.1", 8765), Handler)
    try:
        print("Serving isolated diagnostics at http://127.0.0.1:8765/debugging-pc")
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()

