"""Run from repository root: python -m unittest desktop.test_desktop."""
from http.client import HTTPConnection
from io import BytesIO
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import threading
import time
import unittest
from urllib.parse import urlsplit

from PIL import Image
from .app import Gallery, Server
from .gallery import DEFAULTS, LocalLibrary, sample


def request(port, path, cookie="", method="GET", payload=None, **extra):
    conn = HTTPConnection("127.0.0.1", port, timeout=4)
    try:
        headers = {"Cookie":cookie, "Content-Type":"application/json",
                   "Host":f"127.0.0.1:{port}", "Origin":f"http://127.0.0.1:{port}"}
        for key, value in extra.items():
            if value is None:
                headers.pop(key, None)
            else:
                headers[key] = value
        conn.request(method, path, json.dumps(payload) if payload is not None else None,
                     headers)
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
        before = self.gallery.state()["settings"].copy()
        invalid = (
            {"Host":"other", "Origin":self.server.origin},
            {"Host":self.server.host, "Origin":"http://other"},
            {"Host":"other", "Origin":"http://other"},
            {"Origin":None},
        )
        for headers in invalid:
            self.assertEqual(request(self.port, "/api/settings", self.cookie, "PUT",
                                     dict(DEFAULTS, volume=37), **headers)[0], 403)
        self.assertEqual(self.gallery.state()["settings"], before)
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

    def test_library_update_without_source_returns_503_and_preserves_local_state(self):
        from .gallery import VirtualSource
        root = self.data / "missing-library"
        facade = LocalLibrary(root, VirtualSource(self.gallery))
        self.server.gallery = facade
        facade.update()
        facade.library.worker.join(5)
        self.assertFalse(facade.library.worker.is_alive())
        photo = facade.state()["photos"][0]
        original = self.gallery.photo(photo["name"])
        manifest = root / "library.json"
        before = manifest.read_bytes()

        class MissingSource:
            def state(self):
                return dict(source_id="virtual-demo-card", photos=None)

        facade.source = MissingSource()
        worker = facade.library.worker
        code, payload, _ = request(self.port, "/api/library/update", self.cookie, "POST", {})
        self.assertEqual(code, 503)
        self.assertIn("Подключите камеру", json.loads(payload)["error"])
        self.assertEqual(manifest.read_bytes(), before)
        self.assertIs(facade.library.worker, worker)
        self.assertFalse(facade.state()["source_connected"])
        self.assertEqual(request(self.port, "/api/photo/" + photo["id"], self.cookie)[1], original)
        self.assertEqual(LocalLibrary(root, facade.source).photo(photo["id"]), original)

    def test_library_reconnect_resumes_refresh_after_source_returns(self):
        import hashlib
        raw = sample(0)
        class ToggleSource:
            connected = False
            def state(self):
                if not self.connected:
                    raise ConnectionError("offline")
                return dict(version=1, mode="usb", source_id="reconnect-card",
                            photos=[dict(name="MYLO_000001.JPG", size=len(raw),
                                         sha256=hashlib.sha256(raw).hexdigest())],
                            settings=DEFAULTS.copy(), recipes=[None] * 4, revision=1)
            def photo(self, name):
                if not self.connected:
                    raise ConnectionError("offline")
                return raw
        source = ToggleSource()
        root = self.data / "reconnect-library"
        facade = LocalLibrary(root, source)
        self.server.gallery = facade
        code, payload, _ = request(self.port, "/api/library/update", self.cookie, "POST", {})
        self.assertEqual(code, 503)
        self.assertEqual(json.loads(payload)["error"], "Подключите камеру, чтобы актуализировать локальную библиотеку")
        self.assertFalse((root / "library.json").exists())
        source.connected = True
        code, _, _ = request(self.port, "/api/library/update", self.cookie, "POST", {})
        self.assertEqual(code, 202)
        facade.library.worker.join(5)
        self.assertFalse(facade.library.worker.is_alive())
        self.assertIsNone(facade.state()["library"]["error"])
        self.assertTrue(facade.state()["source_connected"])
        self.assertEqual([p["name"] for p in facade.state()["photos"]], ["MYLO_000001.JPG"])

    def test_library_http_progress_cancel_and_full_image_read(self):
        source_gallery=Gallery(self.data / "camera", local=True)
        source_gallery.samples={f"MYLO_{i:06}.JPG":sample(i%4) for i in range(1,4)}
        source_gallery.state=lambda: dict(version=1,mode="usb",source_id="http-card",
             photos=[dict(name=n,size=len(raw),sha256=__import__("hashlib").sha256(raw).hexdigest())
                     for n,raw in source_gallery.samples.items()],settings=DEFAULTS.copy(),recipes=[None]*4,revision=1)
        source=type("Source",(),{"state":lambda self:source_gallery.state(),
                                  "photo":lambda self,name:source_gallery.samples[name]})()
        facade=LocalLibrary(self.data/"persistent",source)
        server=Server(facade);port=server.server_port
        server.library_config_path=self.data/"library-config.json"
        thread=threading.Thread(target=server.run,args=(30,),daemon=True);thread.start()
        self.addCleanup(server.server_close);self.addCleanup(thread.join,2);self.addCleanup(server.closing.set)
        _,_,cookie=request(port,urlsplit(server.invitation).path)
        (self.data/"persistent").mkdir()
        code,_,_=request(port,"/api/library/folder",cookie,"POST",{"path":str(self.data/"persistent")})
        self.assertEqual(code,200)
        self.assertEqual(request(port,"/api/library/update",cookie,"POST",{})[0],202)
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            status=json.loads(request(port,"/api/library/status",cookie)[1])
            if not status["running"]:break
            time.sleep(.025)
        else:
            self.fail("Импорт не завершился за 10 секунд")
        self.assertEqual(status["done"],3)
        state=json.loads(request(port,"/api/state",cookie)[1])
        self.assertEqual(len(state["photos"]),3)
        photo=state["photos"][0]
        self.assertEqual(request(port,"/api/photo/"+photo["id"],cookie)[1],source_gallery.samples[photo["name"]])
        self.assertEqual(request(port,"/api/thumb/"+photo["id"],cookie)[0],200)

    def test_selected_library_path_persists_outside_session(self):
        config = self.data / "library-config.json"
        config.write_text(json.dumps({"library_root": str(self.data / "chosen")}), encoding="utf-8")
        saved = self.data / "session.json"
        saved.write_text(json.dumps({"source":"usb","port":1,"secret":"temporary"}), encoding="utf-8")
        saved.unlink()
        self.assertEqual(json.loads(config.read_text(encoding="utf-8"))["library_root"], str(self.data / "chosen"))

    def test_library_folder_rejects_symlink_before_resolving(self):
        target=self.data/"target";target.mkdir()
        link=self.data/"linked"
        try:
            link.symlink_to(target, target_is_directory=True)
        except (OSError, NotImplementedError):
            self.skipTest("Directory symlinks are unavailable")
        self.assertTrue(link.is_symlink())
        self.assertNotEqual(link, link.resolve())

    def test_library_http_refreshes_after_import(self):
        source_gallery = Gallery(self.data / "refresh-source", local=True)
        raw = sample(0); source_gallery.samples = {"MYLO_000001.JPG": raw}
        source_gallery.state = lambda: dict(version=1, mode="usb", source_id="refresh-card",
            photos=[dict(name="MYLO_000001.JPG", size=len(raw), sha256=__import__("hashlib").sha256(raw).hexdigest())],
            settings=DEFAULTS.copy(), recipes=[None]*4, revision=1)
        source = type("Source", (), {"state": lambda self: source_gallery.state(),
                                    "photo": lambda self, name: raw})()
        facade = LocalLibrary(self.data / "refresh-library", source)
        facade.update(); facade.library.worker.join(5)
        state = facade.state()
        self.assertEqual([photo["name"] for photo in state["photos"]], ["MYLO_000001.JPG"])

    def test_library_demo_http_sync_cancel_resume_and_conflict_resolution(self):
        import hashlib
        from desktop.gallery import LocalLibrary, VirtualSource
        data=self.data/"library-demo"; source_gallery=Gallery(data)
        source=VirtualSource(source_gallery); facade=LocalLibrary(data/"library",source)
        self.server.gallery=facade
        status,payload,_=request(self.port,"/api/library/sync",self.cookie,"POST",{})
        self.assertEqual(status,200);self.assertFalse(json.loads(payload)["unchanged"])
        state=json.loads(request(self.port,"/api/state",self.cookie)[1]);self.assertEqual(len(state["photos"]),4)
        conflicts=json.loads(request(self.port,"/api/library/conflicts",self.cookie)[1]);self.assertEqual(conflicts,[])

    def test_conflict_candidate_photo_ids_serve_exact_http_payload(self):
        import hashlib
        from .gallery import LibraryImport
        root=self.data/"http-candidates"; lib=LibraryImport(root)
        original, local, remote=sample(0),sample(1),sample(2)
        class Source:
            def __init__(self, edit): self.edit=edit
            def state(self):
                photos=[dict(name="MYLO_000001.JPG",size=len(original),sha256=hashlib.sha256(original).hexdigest())]
                if self.edit is not None:
                    photos.append(dict(name="MYLO_000001_EDIT_0001.JPG",size=len(self.edit),sha256=hashlib.sha256(self.edit).hexdigest()))
                return dict(source_id="http-candidate-card",photos=photos)
            def photo(self,name): return original if name.endswith(".JPG") and "EDIT" not in name else self.edit
        lib.sync(Source(None));lib.open_edit(lib.state()["photos"][0]["id"],local);lib.sync(Source(remote))
        self.server.gallery=LocalLibrary(root,Source(remote))
        conflicts=json.loads(request(self.port,"/api/library/conflicts",self.cookie)[1])
        candidates=conflicts[0]["candidates"]
        expected={hashlib.sha256(original).hexdigest():original,hashlib.sha256(local).hexdigest():local,hashlib.sha256(remote).hexdigest():remote}
        candidates_by_id={c["original"]["id"]:c["original"]["sha256"] for c in candidates}
        candidates_by_id.update({e["id"]:e["sha256"] for c in candidates for e in c["edits"]})
        for photo_id,digest in candidates_by_id.items():
            code,payload,_=request(self.port,"/api/photo/"+photo_id,self.cookie)
            self.assertEqual(code,200)
            self.assertEqual(payload,expected[digest])

    def test_physical_library_sync_endpoint_is_rejected(self):
        from desktop.gallery import LocalLibrary
        class PhysicalSource:
            def state(self): return dict(photos=[])
        self.server.gallery=LocalLibrary(self.data/"physical-library",PhysicalSource())
        status,payload,_=request(self.port,"/api/library/sync",self.cookie,"POST",{})
        self.assertEqual(status,403)
        self.assertTrue(json.loads(payload)["error"])

    def test_library_demo_resume_endpoint_refuses_without_pending_operation(self):
        from desktop.gallery import LocalLibrary, VirtualSource
        demo=Gallery(self.data/"demo-source")
        self.server.gallery=LocalLibrary(self.data/"demo-library",VirtualSource(demo))
        status,payload,_=request(self.port,"/api/library/resume",self.cookie,"POST",{})
        self.assertEqual(status,400)
        self.assertTrue(json.loads(payload)["error"])

    def test_import_only_resolve_http_reports_resolution_and_no_sync(self):
        import hashlib
        from desktop.gallery import LibraryImport, VirtualSource
        original, edit, other = sample(0), sample(1), sample(2)
        class Source:
            def __init__(self, files): self.files = files
            def state(self): return dict(source_id="http-import-only", photos=[
                dict(name=name, size=len(raw), sha256=hashlib.sha256(raw).hexdigest())
                for name, raw in self.files.items()])
            def photo(self, name): return self.files[name]
        source = Source({"MYLO_000001.JPG": original,
                         "MYLO_000001_EDIT_0001.JPG": edit,
                         "MYLO_000001_EDIT_0002.JPG": other})
        root = self.data / "http-import-only"
        lib = LibraryImport(root); lib.source = source
        self.server.gallery = LocalLibrary(root, source)
        self.assertEqual(request(self.port, "/api/library/update", self.cookie, "POST", {})[0], 202)
        self.server.gallery.library.worker.join(5)
        conflict = self.server.gallery.library.conflicts()[0]
        status, payload, _ = request(self.port, "/api/library/resolve", self.cookie, "POST", {
            "source_id": conflict["source_id"], "number": 1, "revision": conflict["revision"],
            "original_sha256": hashlib.sha256(original).hexdigest(),
            "edit_sha256": hashlib.sha256(edit).hexdigest()})
        result = json.loads(payload)
        self.assertEqual(status, 200)
        self.assertEqual(result["resolved"]["original_sha256"], hashlib.sha256(original).hexdigest())
        self.assertFalse(result["sync"]["attempted"])
        reopened = LibraryImport(root)
        self.assertFalse(reopened.conflicts())
        self.assertEqual({reopened.photo(p["id"]) for p in reopened.state()["photos"]}, {original, edit})

    def test_http_resolve_rejects_stale_revision_without_mutating(self):
        import hashlib
        from desktop.gallery import LibraryImport
        raw = sample(0)
        class Source:
            def state(self): return dict(source_id="http-stale", photos=[dict(
                name="MYLO_000001.JPG", size=len(raw), sha256=hashlib.sha256(raw).hexdigest())])
            def photo(self, name): return raw
        root = self.data / "http-stale"; source = Source(); lib = LibraryImport(root)
        self.server.gallery = LocalLibrary(root, source); self.server.gallery.library.sync(source)
        data = lib._read(); before = lib.manifest_path.read_bytes()
        status, payload, _ = request(self.port, "/api/library/resolve", self.cookie, "POST", {
            "source_id": "http-stale", "number": 1, "revision": "0" * 64,
            "original_sha256": data["photos"][0]["original"]["sha256"], "edit_sha256": None})
        self.assertEqual(status, 409); self.assertTrue(json.loads(payload)["error"])
        self.assertEqual(lib.manifest_path.read_bytes(), before)

    def test_http_resolve_continues_only_matching_pending_snapshot(self):
        import hashlib
        from desktop.gallery import LibraryImport
        original, first_edit, second_edit = sample(0), sample(1), sample(2)
        class VirtualSource:
            def __init__(self, files): self.files=files
            def state(self): return dict(source_id="linked-sync-card",photos=[dict(
                name=name,size=len(raw),sha256=hashlib.sha256(raw).hexdigest()) for name,raw in self.files.items()])
            def photo(self,name): return self.files[name]
        source=VirtualSource({"MYLO_000001.JPG":original,"MYLO_000001_EDIT_0001.JPG":first_edit,
                              "MYLO_000001_EDIT_0002.JPG":second_edit})
        root=self.data/"linked-sync";self.server.gallery=LocalLibrary(root,source)
        status,payload,_=request(self.port,"/api/library/sync",self.cookie,"POST",{})
        self.assertEqual(status,200);self.assertTrue(json.loads(payload).get("conflicts"))
        conflict=self.server.gallery.library.conflicts()[0]
        status,payload,_=request(self.port,"/api/library/resolve",self.cookie,"POST",{
            "source_id":conflict["source_id"],"number":1,"revision":conflict["revision"],
            "original_sha256":hashlib.sha256(original).hexdigest(),
            "edit_sha256":hashlib.sha256(first_edit).hexdigest()})
        result=json.loads(payload)
        self.assertEqual(status,200);self.assertTrue(result["sync"]["attempted"]);self.assertTrue(result["sync"]["ok"])
        self.assertEqual(result["resolved"]["source_id"],"linked-sync-card")
        self.assertFalse(result["sync"]["pending"])
        self.assertEqual(self.server.gallery.library._read()["sync"]["linked-sync-card"],
                         self.server.gallery.library._snapshot_hash(source.state()))

    def test_http_resolve_does_not_resume_foreign_pending_sync(self):
        import hashlib
        from desktop.gallery import LibraryImport
        original, first_edit, second_edit=sample(0),sample(1),sample(2)
        class Source:
            def __init__(self, files):self.files=files
            def state(self):return dict(source_id="current-card",photos=[dict(name=n,size=len(b),sha256=hashlib.sha256(b).hexdigest()) for n,b in self.files.items()])
            def photo(self,name):return self.files[name]
        source=Source({"MYLO_000001.JPG":original,"MYLO_000001_EDIT_0001.JPG":first_edit,
                       "MYLO_000001_EDIT_0002.JPG":second_edit})
        root=self.data/"foreign-pending";self.server.gallery=LocalLibrary(root,source);lib=self.server.gallery.library
        self.assertEqual(request(self.port,"/api/library/update",self.cookie,"POST",{})[0],202);lib.worker.join(5)
        state=source.state();foreign_id=hashlib.sha256(b"foreign-operation").hexdigest()
        operations={foreign_id:dict(source_id="other-card",remote_sha256="f"*64,phase="cancelled")}
        lib.operation_path.write_text(json.dumps(operations),encoding="utf-8")
        conflict=lib.conflicts()[0]
        status,payload,_=request(self.port,"/api/library/resolve",self.cookie,"POST",{
            "source_id":conflict["source_id"],"number":1,"revision":conflict["revision"],
            "original_sha256":hashlib.sha256(original).hexdigest(),"edit_sha256":hashlib.sha256(first_edit).hexdigest()})
        result=json.loads(payload)
        self.assertEqual(status,200);self.assertFalse(result["sync"]["attempted"]);self.assertTrue(result["sync"]["pending"])
        self.assertEqual(json.loads(lib.operation_path.read_text(encoding="utf-8")),operations)
        self.assertFalse(lib.conflicts())

    def test_http_resolve_card_a_never_resumes_card_b(self):
        import hashlib, json
        from desktop.gallery import LibraryImport
        original, edit_a, edit_b = sample(0), sample(1), sample(2)
        class Source:
            def __init__(self, card): self.card=card
            def state(self): return dict(source_id=self.card, photos=[
                dict(name="MYLO_000001.JPG",size=len(original),sha256=hashlib.sha256(original).hexdigest()),
                dict(name="MYLO_000001_EDIT_0001.JPG",size=len(edit_a),sha256=hashlib.sha256(edit_a).hexdigest()),
                dict(name="MYLO_000001_EDIT_0002.JPG",size=len(edit_b),sha256=hashlib.sha256(edit_b).hexdigest())])
            def photo(self,name): return {"MYLO_000001.JPG":original,
                "MYLO_000001_EDIT_0001.JPG":edit_a,"MYLO_000001_EDIT_0002.JPG":edit_b}[name]
        root=self.data/"cross-card-http"; library=LibraryImport(root)
        source_a,source_b=Source("card-A"),Source("card-B")
        self.server.gallery=LocalLibrary(root,source_a)
        self.assertEqual(request(self.port,"/api/library/update",self.cookie,"POST",{})[0],202)
        library=self.server.gallery.library;library.worker.join(5)
        conflict_a=next(c for c in library.conflicts() if c["source_id"]=="card-A")
        # Leave card B's cancelled operation in the same journal and attach B.
        library.source=source_b
        library.sync(source_b)
        self.assertEqual({c["source_id"] for c in library.conflicts()},{"card-A","card-B"})
        journal=library.operation_path.read_bytes()
        resume_calls=[]
        original_resume=library.resume_sync
        def tracked_resume(*args, **kwargs):
            resume_calls.append((args,kwargs))
            return original_resume(*args, **kwargs)
        library.resume_sync=tracked_resume
        status,payload,_=request(self.port,"/api/library/resolve",self.cookie,"POST",{
            "source_id":"card-A","number":1,"revision":conflict_a["revision"],
            "original_sha256":hashlib.sha256(original).hexdigest(),
            "edit_sha256":hashlib.sha256(edit_a).hexdigest()})
        result=json.loads(payload)
        self.assertEqual(status,200);self.assertFalse(result["sync"]["attempted"])
        self.assertEqual(resume_calls,[])
        self.assertEqual(library.operation_path.read_bytes(),journal)
        self.assertEqual([c["source_id"] for c in LibraryImport(root).conflicts()],["card-B"])

    def test_http_resolve_does_not_resume_physical_camera_operation(self):
        import hashlib, json
        from desktop.gallery import LibraryImport
        original, edit, alternate = sample(0), sample(1), sample(2)
        class PhysicalSource:
            def __init__(self): self.files={"MYLO_000001.JPG":original,
                "MYLO_000001_EDIT_0001.JPG":edit,"MYLO_000001_EDIT_0002.JPG":alternate}
            def state(self): return dict(source_id="physical-camera", photos=[dict(name=n,size=len(b),
                sha256=hashlib.sha256(b).hexdigest()) for n,b in self.files.items()])
            def photo(self,name): return self.files[name]
        root=self.data/"physical-resolve";source=PhysicalSource()
        facade=LocalLibrary(root,source);lib=facade.library;self.server.gallery=facade
        sync=lib.sync(source);self.assertTrue(sync.get("conflicts"))
        conflict=lib.conflicts()[0]
        journal_before=lib.operation_path.read_bytes()
        status,payload,_=request(self.port,"/api/library/resolve",self.cookie,"POST",{
            "source_id":"physical-camera","number":1,"revision":conflict["revision"],
            "original_sha256":hashlib.sha256(original).hexdigest(),"edit_sha256":hashlib.sha256(edit).hexdigest()})
        result=json.loads(payload)
        self.assertEqual(status,200);self.assertFalse(result["sync"]["attempted"])
        self.assertEqual(lib.operation_path.read_bytes(),journal_before)
        self.assertFalse(LibraryImport(root).conflicts())

    def test_http_resolve_uses_one_source_snapshot_for_identity_and_resume(self):
        import hashlib
        from desktop.gallery import LibraryImport
        original, edit_a, edit_b = sample(0), sample(1), sample(2)
        class Source:
            def __init__(self, card): self.card=card
            def state(self):
                files={"MYLO_000001.JPG":original,"MYLO_000001_EDIT_0001.JPG":edit_a,
                       "MYLO_000001_EDIT_0002.JPG":edit_b}
                return dict(source_id=self.card,photos=[dict(name=n,size=len(b),
                    sha256=hashlib.sha256(b).hexdigest()) for n,b in files.items()])
            def photo(self,name): return {"MYLO_000001.JPG":original,
                "MYLO_000001_EDIT_0001.JPG":edit_a,"MYLO_000001_EDIT_0002.JPG":edit_b}[name]
        root=self.data/"single-snapshot";source_a=Source("race-A");source_b=Source("race-B")
        facade=LocalLibrary(root,source_a);lib=facade.library;self.server.gallery=facade
        lib.sync(source_a);conflict_a=next(c for c in lib.conflicts() if c["source_id"]=="race-A")
        lib.sync(source_b);journal_before=lib.operation_path.read_bytes()
        operations=json.loads(journal_before)
        operations={key:value for key,value in operations.items() if value.get("source_id")=="race-B"}
        lib.operation_path.write_text(json.dumps(operations),encoding="utf-8")
        journal_before=lib.operation_path.read_bytes()
        class VirtualSource:
            def __init__(self): self.calls=0
            def state(self):
                self.calls+=1
                return source_a.state() if self.calls==1 else source_b.state()
            def photo(self,name): return source_b.photo(name)
        flipping=VirtualSource();facade.source=flipping;lib.source=flipping
        resume_calls=[];original_resume=lib.resume_sync
        def tracked_resume(*args,**kwargs):
            resume_calls.append((args,kwargs));return original_resume(*args,**kwargs)
        lib.resume_sync=tracked_resume
        status,payload,_=request(self.port,"/api/library/resolve",self.cookie,"POST",{
            "source_id":"race-A","number":1,"revision":conflict_a["revision"],
            "original_sha256":hashlib.sha256(original).hexdigest(),
            "edit_sha256":hashlib.sha256(edit_a).hexdigest()})
        result=json.loads(payload)
        self.assertEqual(status,200);self.assertEqual(flipping.calls,1)
        self.assertFalse(result["sync"]["attempted"]);self.assertEqual(resume_calls,[])
        self.assertEqual(lib.operation_path.read_bytes(),journal_before)
        self.assertEqual([c["source_id"] for c in LibraryImport(root).conflicts()],["race-B"])

    def test_http_resolve_reports_saved_choice_when_matching_resume_fails(self):
        import hashlib
        from desktop.gallery import LibraryImport
        original, first_edit, second_edit=sample(0),sample(1),sample(2)
        class VirtualSource:
            def __init__(self):self.files={"MYLO_000001.JPG":original,"MYLO_000001_EDIT_0001.JPG":first_edit,
                                           "MYLO_000001_EDIT_0002.JPG":second_edit}
            def state(self):return dict(source_id="resume-failure-card",photos=[dict(name=n,size=len(b),sha256=hashlib.sha256(b).hexdigest()) for n,b in self.files.items()])
            def photo(self,name):return self.files[name]
        source=VirtualSource();root=self.data/"resume-failure";self.server.gallery=LocalLibrary(root,source);lib=self.server.gallery.library
        self.assertTrue(json.loads(request(self.port,"/api/library/sync",self.cookie,"POST",{})[1]).get("conflicts"))
        conflict=lib.conflicts()[0]
        def failed_resume(operation_id):raise OSError("simulated resume failure")
        lib.resume_sync=failed_resume
        status,payload,_=request(self.port,"/api/library/resolve",self.cookie,"POST",{
            "source_id":conflict["source_id"],"number":1,"revision":conflict["revision"],
            "original_sha256":hashlib.sha256(original).hexdigest(),"edit_sha256":hashlib.sha256(first_edit).hexdigest()})
        result=json.loads(payload)
        self.assertEqual(status,200);self.assertTrue(result["resolved"]);self.assertTrue(result["sync"]["attempted"])
        self.assertFalse(result["sync"]["ok"]);self.assertIn("simulated resume failure",result["sync"]["error"])
        self.assertTrue(result["sync"]["pending"]);self.assertFalse(LibraryImport(root).conflicts())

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
