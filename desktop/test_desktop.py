"""Run from repository root: python -m unittest desktop.test_desktop."""
from http.client import HTTPConnection
from io import BytesIO
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import threading
import unittest
from urllib.parse import urlsplit

from PIL import Image
from .app import Gallery, Server
from .gallery import DEFAULTS, sample


def request(port, path, cookie="", method="GET", payload=None, **extra):
    conn = HTTPConnection("127.0.0.1", port, timeout=4)
    try:
        conn.request(method, path, json.dumps(payload) if payload is not None else None,
                     {"Cookie":cookie, "Content-Type":"application/json", **extra})
        res = conn.getresponse()
        return res.status, res.read(), res.getheader("Set-Cookie", "").split(";")[0]
    finally:
        conn.close()


class Desktop(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.data = Path(tmp.name)
        self.gallery = Gallery(self.data)
        self.server = Server(self.gallery)
        self.port = self.server.server_port
        thread = threading.Thread(target=self.server.run, args=(30,), daemon=True)
        thread.start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(thread.join, 2)
        self.addCleanup(self.server.closing.set)
        code, _, self.cookie = request(self.port, urlsplit(self.server.invitation).path)
        self.assertEqual(code, 303)

    def test_access(self):
        self.assertEqual(request(self.port, "/api/state")[0], 403)
        for extra in ({"Host":"other"}, {"Sec-Fetch-Site":"cross-site"}, {"Origin":"https://other"}):
            self.assertEqual(request(self.port, "/api/state", self.cookie, **extra)[0], 403)
        for path in ("../index.html", "%2e%2e/web/index.html","evil.jpg"):
            self.assertEqual(request(self.port,"/api/photo/"+path,self.cookie)[0],404)
        for path in ("/","/app.js","/style.css","/sounds.js","/splash.js"):
            self.assertEqual(request(self.port,path,self.cookie)[0],200)

    def test_photo(self):
        state = json.loads(request(self.port,"/api/state",self.cookie)[1])
        self.assertEqual(state["mode"], "demo")
        for photo in state["photos"]:
            name = photo["name"]
            full = request(self.port,"/api/photo/"+name,self.cookie)[1]
            self.assertEqual(full, self.gallery.photo(name))
            thumb = request(self.port,"/api/thumb/"+name,self.cookie)[1]
            with Image.open(BytesIO(thumb)) as image:
                image.load()
                self.assertLessEqual(max(image.size),480)

    def test_settings(self):
        def write(values):
            return request(self.port, "/api/settings", self.cookie, "PUT", values, **{"If-Match":'"1"'})[0]
        for key, bad in (("shakal",4),("brightness",9),("volume",101),("filter",6),("muted",1),("other",0),("shutter_sound",8),("charge_sound",-1)):
            self.assertEqual(write(dict(DEFAULTS, **{key:bad})),400)
        changed = dict(DEFAULTS, muted=True, volume=0, shakal=3, shutter_sound=7, charge_sound=4)
        self.assertEqual(write(changed),200)
        self.assertEqual(write(DEFAULTS),409)
        self.assertEqual(Gallery(self.data).state()["settings"],changed)

    def test_http_recipes(self):
        recipe = dict(version=1, name="Клён", p=[-100, 25, 57, 100], base=2)
        def write(body, revision='"1"'):
            return request(self.port, "/api/recipe", self.cookie, "PUT", body, **{"If-Match":revision})
        self.assertEqual(write(dict(slot=1))[0],400)
        self.assertEqual(write(dict(slot=1, recipe=recipe), "")[0],409)
        self.assertEqual(write(dict(slot=1, recipe=dict(recipe, name="*")))[0],400)
        code, response, _ = write(dict(slot=1, recipe=recipe))
        self.assertEqual(code,200)
        self.assertEqual(json.loads(response),dict(version=1, recipes=[None,recipe,None,None], revision=2))
        self.assertEqual(write(dict(slot=1, recipe=None))[0],409)
        self.assertEqual(write(dict(slot=1, recipe=None),'"2"')[0],200)

    def test_folder(self):
        original = self.data / "MYLO_012345.JPG"
        original.write_bytes(sample(0))
        local = Gallery(self.data,self.data)
        self.assertIsNone(local.state()["photos"][0]["date"])
        self.assertEqual(local.photo(original.name),original.read_bytes())
        self.assertFalse((self.data/"demo.json").exists())

    def test_sidecar(self):
        original = self.data / "MYLO_000001.JPG"
        original.write_bytes(sample(0))
        (self.data / "MYLO_000001_EDIT_0004.JPG").write_bytes(original.read_bytes())
        stamp = self.data / "MYLO_000001.JPG.date"
        local = Gallery(self.data, self.data)
        for raw, date in [(b"2024-02-29","2024-02-29"), (b"2026-02-29",None),
                          (b"2026-12-14\n",None), (b"2026-1-014",None)]:
            stamp.write_bytes(raw)
            self.assertEqual([p["date"] for p in local.state()["photos"]], [date,date])

    def test_relaunch_and_idle(self):
        args = [sys.executable,"-m","desktop.app","--demo","--no-browser","--data",str(self.data)]
        with subprocess.Popen(args, stdout=subprocess.PIPE, text=True) as proc:
            try:
                url = proc.stdout.readline().strip()
                again = subprocess.check_output(args, timeout=8, text=True).strip()
                self.assertEqual(again,url)
                port = urlsplit(url).port
                cookie = request(port,urlsplit(url).path)[2]
                self.assertEqual(request(port,"/api/close",cookie,"POST")[0],200)
                self.assertEqual(proc.wait(timeout=5),0)
            finally:
                if proc.poll() is None:
                    proc.kill()
        self.assertFalse((self.data/"session.json").exists())
        with self.assertRaises(OSError):
            request(port,"/api/state")
        subprocess.run(args+["--idle","1"],capture_output=True,check=True,timeout=6)
        self.assertFalse((self.data/"session.json").exists())
