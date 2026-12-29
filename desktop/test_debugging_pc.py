import json
import os
from http.client import HTTPConnection
from pathlib import Path
import threading
import unittest

from desktop.app import Server
from desktop.gallery import Gallery


class DebuggingPcProductRouteTests(unittest.TestCase):
    def setUp(self):
        self.previous = os.environ.get("MYLO_DIAGNOSTIC_BUILD")
        os.environ["MYLO_DIAGNOSTIC_BUILD"] = "1"
        self.data = Path(__file__).resolve().parent / "test-runtime-debugging-pc"
        self.data.mkdir(exist_ok=True)
        self.server = Server(Gallery(self.data, local=True), 0)
        self.server.session_data.update(port=self.server.server_port, secret=self.server.secret)
        self.server.session_data["source"] = "local"
        self.server.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.server.thread.start()
        self.client = HTTPConnection("127.0.0.1", self.server.server_port, timeout=5)

    def tearDown(self):
        self.client.close()
        self.server.stop()
        for path in self.data.glob("*"):
            if path.is_file():
                path.unlink()
        self.data.rmdir()
        if self.previous is None:
            os.environ.pop("MYLO_DIAGNOSTIC_BUILD", None)
        else:
            os.environ["MYLO_DIAGNOSTIC_BUILD"] = self.previous

    def open_session(self):
        self.client.request("GET", "/open/" + self.server.secret, headers={"Host": self.server.host})
        response = self.client.getresponse()
        cookie = response.getheader("Set-Cookie")
        response.read()
        self.assertEqual(response.status, 303)
        return cookie.split(";", 1)[0]

    def request(self, method, path, cookie=None, body=None):
        headers = {"Host": self.server.host, "Sec-Fetch-Site": "same-origin"}
        headers["Origin"] = self.server.origin
        if cookie:
            headers["Cookie"] = cookie
        if body is not None:
            headers["Content-Type"] = "application/json"
        self.client.request(method, path, json.dumps(body).encode() if body is not None else None, headers)
        response = self.client.getresponse()
        payload = response.read()
        return response.status, payload

    def test_route_uses_real_studio_session_and_shared_report(self):
        cookie = self.open_session()
        status, body = self.request("GET", "/debugging-pc", cookie)
        self.assertEqual(status, 200)
        self.assertIn(b"MYLO PC Diagnostics", body)
        self.assertNotIn(b'href="/debugging-pc"', body)
        status, body = self.request("POST", "/debugging-pc/api/run", cookie, {})
        self.assertEqual(status, 200, body.decode(errors="replace"))
        report = json.loads(body)
        self.assertEqual(report["schema"], "mylo.diagnostic.report.v1")
        self.assertTrue(report["build"]["diagnostic"])

    def test_route_requires_existing_session(self):
        status, _ = self.request("GET", "/debugging-pc")
        self.assertEqual(status, 403)

    def test_gate_disables_page_and_api(self):
        os.environ["MYLO_DIAGNOSTIC_BUILD"] = "0"
        cookie = self.open_session()
        status, _ = self.request("GET", "/debugging-pc", cookie)
        self.assertEqual(status, 404)
        status, _ = self.request("GET", "/debugging-pc/api/report", cookie)
        self.assertEqual(status, 404)


if __name__ == "__main__":
    unittest.main()
