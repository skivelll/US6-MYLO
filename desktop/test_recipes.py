"""Offline recipe bank, virtual USB and local file invariants."""
import json
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest
import zlib

from .gallery import Conflict, DEFAULTS, Gallery, LocalLibrary, check_update, sample
from .usb_link import SimulatedUsb


RECIPE = dict(version=1, name="Клён", base=2, p=[-100,25,57,100])


class Recipes(unittest.TestCase):
    def test_sound_settings_and_legacy_defaults(self):
        from .gallery import validate
        for key in ("shutter_sound", "charge_sound"):
            for invalid in (-1, 8, True, 256):
                with self.assertRaises(ValueError):
                    validate(dict(DEFAULTS, **{key: invalid}))
        legacy = {k: v for k, v in DEFAULTS.items() if k not in ("shutter_sound", "charge_sound")}
        (self.data / "demo.json").write_text(json.dumps(dict(settings=legacy, revision=1)))
        gallery = Gallery(self.data)
        self.assertEqual(gallery.state()["settings"], DEFAULTS)
        selected = dict(DEFAULTS, shutter_sound=7, charge_sound=4)
        gallery.settings(selected, 1)
        self.assertEqual(Gallery(self.data).state()["settings"], selected)

    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.data = Path(temp.name)

    def test_virtual_bank(self):
        camera = SimulatedUsb(Gallery(self.data))
        self.assertEqual(camera.state()["recipes"], [None]*4)
        with self.assertRaises(ValueError):
            camera.settings(dict(DEFAULTS, filter=8),1)
        bank = camera.recipe(2, RECIPE, 1)
        self.assertEqual(bank["revision"],2)
        self.assertEqual(bank["recipes"][2],RECIPE)
        with self.assertRaises(Conflict):
            camera.recipe(2,None,1)
        camera.settings(dict(DEFAULTS,filter=8),2)
        restarted = SimulatedUsb(Gallery(self.data))
        self.assertEqual(restarted.state()["settings"]["filter"],8)
        restarted.recipe(2,None,3)
        self.assertEqual(restarted.state()["settings"]["filter"],0)
        self.assertEqual(Gallery(self.data).state()["recipes"], [None]*4)

    def test_invalid(self):
        for key, bad in [("version",True), ("extra",0), ("version",2), ("base",6),
                         ("base",-1), ("base",True), ("name",""), ("name","X "),
                         ("name"," А"), ("name","ё"*17), ("name","💜"),
                         ("p",[0,0,0]), ("p",[0,True,0,0]), ("p",[0,-101,0,0])]:
            with self.subTest(key=key, value=bad), self.assertRaises(ValueError):
                check_update(0, dict(RECIPE, **{key:bad}),1)
        for i in [False, -1, 4, "0"]:
            with self.assertRaises(ValueError):
                check_update(i, RECIPE, 1)

    def test_backup_and_simulator(self):
        path = self.data / "demo.json"
        path.write_text(json.dumps(dict(settings=DEFAULTS,revision=85)))
        camera = Gallery(self.data, local=True)
        self.assertEqual(camera.state()["photos"], [])
        camera.recipe(0, RECIPE,85)
        raw = (self.data / "demo-recipes.bin").read_bytes()
        self.assertEqual(len(raw),164)
        self.assertEqual(raw[:8],b"MYR1"+struct.pack("<I",86))
        self.assertEqual(struct.unpack_from("<33sB4b",raw,8),("Клён".encode().ljust(33,b"\0"),2,-100,25,57,100))
        self.assertEqual(raw[46:160],bytes(114))
        self.assertEqual(raw[-4:],struct.pack("<I",zlib.crc32(raw[:-4])))
        camera.recipe(1,RECIPE,86)
        path.write_bytes(path.read_bytes().replace(b"100",b"099"))
        self.assertEqual(Gallery(self.data,local=True).state()["revision"],86)

    def test_large_virtual_session(self):
        gallery = Gallery(self.data, local=True)
        content = sample(0)
        gallery.samples = {f"MYLO_{i:06}.JPG":content for i in range(2049)}
        link = SimulatedUsb(gallery)
        self.assertEqual(len(link.state()["photos"]),2049)
        self.assertEqual(link.sequence,17)

    def test_single_jpeg(self):
        path = self.data / "мой кадр.jpeg"
        original = sample(1)
        path.write_bytes(original)
        gallery = Gallery(self.data, path, local=True)
        item, = gallery.state()["photos"]
        self.assertTrue(item["oriented"])
        self.assertEqual(gallery.photo(item["name"]),original)
        with self.assertRaises(FileNotFoundError):
            gallery.photo("MYLO_000002.JPG")

    def test_persistent_library_duplicate_numbers_and_offline_restart(self):
        library_root = self.data / "library"
        def import_card(source_id, content):
            camera = Gallery(self.data / source_id, local=True)
            camera.samples = {"MYLO_000001.JPG": content}
            camera.state = lambda: dict(version=1, mode="usb", source_id=source_id,
                                        photos=[dict(name="MYLO_000001.JPG", size=len(content),
                                                     sha256=__import__("hashlib").sha256(content).hexdigest())],
                                        settings=DEFAULTS.copy(), recipes=[None]*4, revision=1)
            client = type("Source", (), {"state": lambda self: camera.state(),
                                           "photo": lambda self, name: content})()
            facade = LocalLibrary(library_root, client)
            facade.update()
            facade.library.worker.join(3)
            return facade
        a, b = sample(0), sample(1)
        first = import_card("card-a", a)
        second = import_card("card-b", b)
        self.assertEqual(len(second.state()["photos"]), 2)
        ids=[p["id"] for p in second.state()["photos"]]
        self.assertEqual({second.photo(photo_id) for photo_id in ids}, {a,b})
        index = __import__("json").loads((library_root / "library.json").read_text())
        self.assertEqual({entry["source_id"] for entry in index["photos"]}, {"card-a", "card-b"})
        restarted = LocalLibrary(library_root, type("Offline", (), {"state": lambda self: (_ for _ in ()).throw(OSError()),
                                                                     "close": lambda self: None})())
        self.assertEqual(restarted.state()["photos"], second.state()["photos"])
        self.assertEqual({restarted.photo(photo_id) for photo_id in ids}, {a,b})
        self.assertTrue(restarted.library.thumbnail(ids[0]).startswith(b"\xff\xd8"))
        self.assertIn("library.json", __import__("zipfile").ZipFile(__import__("io").BytesIO(restarted.export_bundle())).namelist())

    def test_library_interrupted_import_resumes_without_losing_completed_files(self):
        root = self.data / "library"
        contents = {f"MYLO_{i:06}.JPG": sample(i % 4) for i in range(1, 4)}
        class Interrupted:
            def state(self):
                return dict(source_id="card", photos=[dict(name=n, size=len(d), sha256=__import__("hashlib").sha256(d).hexdigest()) for n,d in contents.items()])
            def photo(self, name):
                if name == "MYLO_000003.JPG" and not getattr(self, "resumed", False):
                    raise OSError("USB оборван")
                return contents[name]
        source=Interrupted(); library=LocalLibrary(root, source)
        library.update(); library.library.worker.join(3)
        self.assertIn("USB оборван", library.library.state()["library"]["error"])
        self.assertEqual(len(library.state()["photos"]), 2)
        source.resumed=True
        library.update(); library.library.worker.join(3)
        self.assertIsNone(library.library.state()["library"]["error"])
        self.assertEqual(len(library.state()["photos"]), 3)
        hashes=[p["original"]["sha256"] for p in __import__("json").loads((root/"library.json").read_text())["photos"]]
        self.assertEqual(len(hashes),3)

    def test_unknown_card_is_not_silently_merged(self):
        root=self.data/"library"
        class Source:
            def __init__(self, raw): self.raw=raw
            def state(self): return dict(photos=[dict(name="MYLO_000001.JPG",size=len(self.raw))])
            def photo(self, name): return self.raw
        first=LocalLibrary(root,Source(sample(0)));first.update();first.library.worker.join(3)
        second=LocalLibrary(root,Source(sample(1)));second.update();second.library.worker.join(3)
        self.assertIn("не передаёт ID карты",second.library.state()["library"]["error"])
        self.assertEqual(len(second.state()["photos"]),1)

    def test_library_import_original_and_edit_in_both_orders(self):
        import hashlib
        import json
        from desktop.gallery import LibraryImport

        original, edit = sample(0), sample(1)
        summaries = []
        for order in (("MYLO_000001.JPG", "MYLO_000001_EDIT_0001.JPG"),
                      ("MYLO_000001_EDIT_0001.JPG", "MYLO_000001.JPG")):
            with self.subTest(order=order):
                root = self.data / ("lib-" + str(len(list(self.data.iterdir()))))
                by_name = {"MYLO_000001.JPG": original,
                           "MYLO_000001_EDIT_0001.JPG": edit}
                class Source:
                    def state(self):
                        return dict(source_id="same-card", photos=[
                            dict(name=name, size=len(by_name[name]),
                                 sha256=hashlib.sha256(by_name[name]).hexdigest())
                            for name in order])
                    def photo(self, name): return by_name[name]

                service = LibraryImport(root)
                source = Source()
                service.update(source)
                service.worker.join(3)
                self.assertIsNone(service.state()["library"]["error"])
                state = service.state()
                self.assertEqual({photo["name"] for photo in state["photos"]}, set(order))
                index = json.loads((root / "library.json").read_text(encoding="utf-8"))
                self.assertEqual(len(index["photos"]), 1)
                self.assertEqual(index["photos"][0]["original"]["sha256"], hashlib.sha256(original).hexdigest())
                self.assertEqual(len(index["photos"][0]["edits"]), 1)
                for name, raw in by_name.items():
                    self.assertEqual(service.photo(name), raw)
                # The same result is independent of import order, down to index structure.
                summaries.append((index["photos"][0]["original"]["sha256"],
                                  tuple(e["sha256"] for e in index["photos"][0]["edits"])))
        self.assertEqual(summaries[0], summaries[1])

    def test_library_preserves_edit_on_changed_source_and_keeps_card_hashes(self):
        import hashlib
        import json
        from desktop.gallery import LibraryImport

        root = self.data / "library-preserve"
        original_a, original_b, local_edit = sample(0), sample(1), sample(2)
        class Source:
            def __init__(self, source_id, raw): self.source_id, self.raw = source_id, raw
            def state(self): return dict(source_id=self.source_id, photos=[dict(
                name="MYLO_000001.JPG", size=len(self.raw), sha256=hashlib.sha256(self.raw).hexdigest())])
            def photo(self, name): return self.raw

        service = LibraryImport(root)
        service.update(Source("card-a", original_a)); service.worker.join(3)
        first = service.state()["photos"][0]["id"]
        service.open_edit(first, local_edit)
        service.update(Source("card-b", original_b)); service.worker.join(3)
        state = service.state()
        index = json.loads((root / "library.json").read_text(encoding="utf-8"))
        self.assertEqual({item["source_id"] for item in index["photos"]}, {"card-a", "card-b"})
        self.assertEqual(service.photo(first), original_a)
        self.assertEqual(service.photo(index["photos"][0]["local_edit"]["name"]), local_edit)
        self.assertEqual(len(state["photos"]), 3)

    def test_library_corrupt_manifest_recovers_backup_without_dropping_photos(self):
        import json
        from desktop.gallery import LibraryImport

        root = self.data / "library-recovery"
        raw = sample(0)
        class Source:
            def state(self): return dict(source_id="card", photos=[dict(
                name="MYLO_000001.JPG", size=len(raw), sha256=__import__("hashlib").sha256(raw).hexdigest())])
            def photo(self, name): return raw

        service = LibraryImport(root)
        service.update(Source()); service.worker.join(3)
        self.assertEqual(len(service.state()["photos"]), 1)
        service.update(Source()); service.worker.join(3)  # create a known-good backup generation
        service.manifest_path.write_text('{broken', encoding="utf-8")
        recovered = service.state()
        self.assertEqual(len(recovered["photos"]), 1)
        self.assertEqual(service.photo("MYLO_000001.JPG"), raw)
        self.assertTrue(service.manifest_path.with_suffix(".json.bak").exists())

    def test_library_concurrent_import_is_serialized_and_idempotent(self):
        import hashlib
        import json
        import threading
        from desktop.gallery import Conflict, LibraryImport

        root = self.data / "library-concurrent"
        raw = sample(0)
        entered, release = threading.Event(), threading.Event()
        class Source:
            def state(self): return dict(source_id="card", photos=[dict(
                name="MYLO_000001.JPG", size=len(raw), sha256=hashlib.sha256(raw).hexdigest())])
            def photo(self, name): entered.set(); release.wait(2); return raw

        service = LibraryImport(root)
        service.update(Source())
        self.assertTrue(entered.wait(2))
        with self.assertRaises(Conflict): service.update(Source())
        release.set(); service.worker.join(3)
        service.update(Source()); service.worker.join(3)
        self.assertEqual(len(service.state()["photos"]), 1)
        self.assertEqual(len(json.loads(service.manifest_path.read_text())["photos"]), 1)

    def test_library_local_edit_is_saved_and_reprocessed_from_immutable_original(self):
        import hashlib
        import json
        from desktop.gallery import LibraryImport

        root = self.data / "library-edit"
        original, edit_a, edit_b = sample(0), sample(1), sample(2)
        class Source:
            def state(self): return dict(source_id="edit-card", photos=[dict(name="MYLO_000001.JPG",
                size=len(original), sha256=hashlib.sha256(original).hexdigest())])
            def photo(self, name): return original
        service = LibraryImport(root); service.update(Source()); service.worker.join(3)
        original_id = service.state()["photos"][0]["id"]
        service.open_edit(original_id, edit_a)
        service.open_edit(original_id, edit_b)
        index = json.loads(service.manifest_path.read_text(encoding="utf-8"))
        item = index["photos"][0]
        self.assertEqual(service.photo(original_id), original)
        self.assertEqual(service.photo(item["local_edit"]["name"]), edit_b)
        self.assertEqual(item["local_edit"]["sha256"], hashlib.sha256(edit_b).hexdigest())
        self.assertEqual(hashlib.sha256(Path(root / item["original"]["path"]).read_bytes()).hexdigest(),
                         hashlib.sha256(original).hexdigest())

    def test_library_edit_survives_restart_and_bundle_export(self):
        import hashlib, zipfile
        from io import BytesIO
        from desktop.gallery import LibraryImport
        root=self.data/"restart-export";original,edited=sample(0),sample(1)
        class Source:
            def state(self):return dict(source_id="restart-card",photos=[dict(
                name="MYLO_000001.JPG",size=len(original),sha256=hashlib.sha256(original).hexdigest())])
            def photo(self,name):return original
        first=LibraryImport(root);first.sync(Source());original_id=first.state()["photos"][0]["id"]
        first.open_edit(original_id,edited);original_sha=hashlib.sha256(original).hexdigest()
        restarted=LibraryImport(root);state=restarted.state()
        self.assertEqual([p["kind"] for p in state["photos"]],["original","edit"])
        self.assertEqual(restarted.photo(original_id),original)
        self.assertEqual(restarted.photo(next(p["id"] for p in state["photos"] if p["kind"]=="edit")),edited)
        self.assertEqual(state["photos"][0]["sha256"],original_sha)
        with zipfile.ZipFile(BytesIO(restarted.export_bundle())) as bundle:
            self.assertIn("library.json",bundle.namelist())
            payloads=[bundle.read(name) for name in bundle.namelist() if name.lower().endswith(".jpg")]
        self.assertIn(original,payloads);self.assertIn(edited,payloads)

    def test_library_offline_edit_reconnects_without_losing_active_pair(self):
        import hashlib, zipfile
        from io import BytesIO
        from desktop.gallery import LibraryImport
        root=self.data/"offline-reconnect";original,edited=sample(0),sample(1)
        class Source:
            def __init__(self):self.connected=True
            def state(self):
                if not self.connected: raise OSError("source disconnected")
                return dict(source_id="offline-card",photos=[dict(name="MYLO_000001.JPG",
                    size=len(original),sha256=hashlib.sha256(original).hexdigest())])
            def photo(self,name):
                if not self.connected: raise OSError("source disconnected")
                return original
        source=Source();service=LibraryImport(root);service.sync(source)
        original_id=service.state()["photos"][0]["id"];service.open_edit(original_id,edited)
        source.connected=False
        offline=LibraryImport(root);offline.source=source
        self.assertEqual(offline.photo(original_id),original)
        edit_id=next(p["id"] for p in offline.state()["photos"] if p["kind"]=="edit")
        self.assertEqual(offline.photo(edit_id),edited)
        with zipfile.ZipFile(BytesIO(offline.export_bundle())) as bundle:
            self.assertIn(original,bundle.read(next(n for n in bundle.namelist() if n.endswith(".JPG"))))
            self.assertEqual(len([n for n in bundle.namelist() if n.endswith(".JPG")]),2)
        source.connected=True
        result=offline.sync(source)
        self.assertTrue(result.get("unchanged") or result.get("conflicts"))
        state=offline.state()
        self.assertEqual([p["sha256"] for p in state["photos"] if p["kind"]=="original"],
                         [hashlib.sha256(original).hexdigest()])

    def test_library_sync_resumes_idempotently_and_reports_conflict_candidates(self):
        import hashlib
        from desktop.gallery import LibraryImport

        root = self.data / "library-sync"
        first, changed, local_edit = sample(0), sample(1), sample(2)
        class Source:
            def __init__(self, raw): self.raw=raw
            def state(self): return dict(source_id="sync-card", photos=[dict(name="MYLO_000001.JPG",
                size=len(self.raw), sha256=hashlib.sha256(self.raw).hexdigest())])
            def photo(self, name): return self.raw
        service=LibraryImport(root)
        one=service.sync(Source(first)); repeat=service.sync(Source(first))
        self.assertFalse(one["unchanged"]); self.assertTrue(repeat["unchanged"])
        original_id=service.state()["photos"][0]["id"]
        service.open_edit(original_id, local_edit)
        changed_result=service.sync(Source(changed))
        self.assertIsNone(changed_result.get("error"))
        self.assertTrue(service.conflicts())
        self.assertFalse(service.sync(Source(changed))["unchanged"])
        self.assertEqual(len([p for p in service.state()["photos"] if p["source_id"] == "sync-card"]), 2)
        self.assertIn(local_edit, [service.photo(p["id"]) for p in service.state()["photos"] if "EDIT" in p["name"]])
        conflict=service.conflicts()[0]
        local_base=next(c for c in conflict["candidates"] if c["original"]["sha256"]==hashlib.sha256(first).hexdigest())
        service.resolve(conflict["source_id"], conflict["number"], conflict["revision"],
                        local_base["original"]["sha256"], hashlib.sha256(local_edit).hexdigest())

    def test_library_sync_cancellation_does_not_commit_cursor(self):
        import hashlib
        import threading
        from desktop.gallery import LibraryImport
        raw = sample(0); entered=threading.Event(); release=threading.Event()
        class Source:
            def state(self): return dict(source_id="cancel-card", photos=[dict(name="MYLO_000001.JPG",
                size=len(raw), sha256=hashlib.sha256(raw).hexdigest())])
            def photo(self, name): entered.set(); release.wait(3); return raw
        service=LibraryImport(self.data / "library-cancel")
        result=[]
        thread=threading.Thread(target=lambda: result.append(service.sync(Source())))
        thread.start(); self.assertTrue(entered.wait(2)); service.cancel(); release.set(); thread.join(5)
        self.assertTrue(result[0].get("cancelled"))
        data=service._read()
        self.assertNotIn("cancel-card", data["sync"])

    def test_cancel_after_last_fetch_before_cursor_commit_does_not_advance(self):
        import hashlib
        import threading
        from desktop.gallery import LibraryImport
        raw=sample(0); entered=threading.Event(); release=threading.Event()
        class Source:
            def state(self): return dict(source_id="late-cancel-card",photos=[dict(name="MYLO_000001.JPG",
                size=len(raw),sha256=hashlib.sha256(raw).hexdigest())])
            def photo(self,name): return raw
        service=LibraryImport(self.data/"library-late-cancel")
        original_run=service._run_locked
        def paused_run(source, snapshot=None):
            original_run(source, snapshot)
            entered.set(); release.wait(3)
        service._run_locked=paused_run
        result=[];worker=threading.Thread(target=lambda:result.append(service.sync(Source())))
        worker.start();self.assertTrue(entered.wait(2));service.cancel();release.set();worker.join(5)
        self.assertTrue(result[0].get("cancelled"))
        self.assertNotIn("late-cancel-card",service._read()["sync"])

    def test_cancelled_virtual_sync_resumes_after_service_recreation(self):
        import hashlib, threading
        from desktop.gallery import LibraryImport
        raw=sample(0); entered=threading.Event(); release=threading.Event()
        class VirtualSource:
            def __init__(self, pause=False): self.pause=pause
            def state(self): return dict(source_id="restart-card",photos=[dict(name="MYLO_000001.JPG",size=len(raw),sha256=hashlib.sha256(raw).hexdigest())])
            def photo(self,name):
                if self.pause: entered.set(); release.wait(3)
                return raw
        root=self.data/"library-resume"
        first=LibraryImport(root);first.source=VirtualSource(pause=True)
        result=[];worker=threading.Thread(target=lambda:result.append(first.sync(first.source)))
        worker.start();self.assertTrue(entered.wait(2));first.cancel();release.set();worker.join(5)
        self.assertTrue(result[0]["cancelled"])
        resumed=LibraryImport(root);resumed.source=VirtualSource()
        outcome=resumed.resume_sync()
        self.assertNotIn("error",outcome);self.assertNotIn("cancelled",outcome)
        self.assertEqual(resumed.photo("MYLO_000001.JPG"),raw)
        self.assertIn("restart-card",resumed._read()["sync"])

    def test_resume_rejects_different_source_id(self):
        import hashlib, json
        from desktop.gallery import LibraryImport
        raw=sample(0)
        class Source:
            def __init__(self, source_id): self.source_id=source_id
            def state(self): return dict(source_id=self.source_id, photos=[dict(name="MYLO_000001.JPG",
                size=len(raw), sha256=hashlib.sha256(raw).hexdigest())])
            def photo(self,name): return raw
        root=self.data/"library-source-check"; service=LibraryImport(root)
        service.source=Source("card-a")
        operations={"op":dict(source_id="card-a",remote_sha256="0"*64,phase="cancelled")}
        root.mkdir(parents=True,exist_ok=True)
        service.operation_path.write_text(json.dumps(operations),encoding="utf-8")
        service.pending_operation_id="op"
        service.resume_source=Source("card-b")
        with self.assertRaisesRegex(ValueError,"другой источник"):
            service.resume_sync()

    def test_pending_operation_matches_source_and_snapshot_only(self):
        import hashlib, json
        from desktop.gallery import LibraryImport
        raw = sample(0)
        class Source:
            def __init__(self, source_id, extra=b""): self.source_id, self.extra = source_id, extra
            def state(self):
                photos=[dict(name="MYLO_000001.JPG", size=len(raw), sha256=hashlib.sha256(raw).hexdigest())]
                if self.extra:
                    photos.append(dict(name="MYLO_000001_EDIT_0001.JPG", size=len(self.extra), sha256=hashlib.sha256(self.extra).hexdigest()))
                return dict(source_id=self.source_id, photos=photos)
            def photo(self, name): return self.extra if "EDIT" in name else raw
        root=self.data/"pending-match"; service=LibraryImport(root)
        source=Source("matching-card"); service.source=source
        snapshot=source.state(); remote_hash=service._snapshot_hash(snapshot)
        operation_id=hashlib.sha256(("matching-card"+remote_hash).encode()).hexdigest()
        root.mkdir(parents=True,exist_ok=True)
        service.operation_path.write_text(json.dumps({operation_id:dict(source_id="matching-card",remote_sha256=remote_hash,phase="cancelled")}),encoding="utf-8")
        self.assertEqual(service._matching_pending_sync(source),operation_id)
        self.assertIsNone(service._matching_pending_sync(Source("other-card")))
        self.assertIsNone(service._matching_pending_sync(Source("matching-card",sample(1))))
        service.operation_path.unlink()
        self.assertIsNone(service._matching_pending_sync(source))

    def test_manifest_rejects_paths_outside_library(self):
        import hashlib, json
        from desktop.gallery import LibraryImport
        root=self.data/"library-path"; service=LibraryImport(root); root.mkdir()
        record=dict(name="MYLO_000001.JPG",size=1,sha256=hashlib.sha256(b"x").hexdigest(),path="../../outside.jpg")
        (root/"library.json").write_text(json.dumps(dict(version=2,photos=[dict(source_id="card",number=1,
            original=record,edits=[],conflicts=[])])),encoding="utf-8")
        with self.assertRaises(ValueError):
            service.state()

    def test_stale_conflict_revision_rejected_without_manifest_change(self):
        import hashlib, json
        from desktop.gallery import Conflict, LibraryImport
        original, incoming, edit=sample(0),sample(1),sample(2)
        class Source:
            def __init__(self,raw): self.raw=raw
            def state(self): return dict(source_id="stale-card",photos=[dict(name="MYLO_000001.JPG",size=len(self.raw),sha256=hashlib.sha256(self.raw).hexdigest())])
            def photo(self,name): return self.raw
        service=LibraryImport(self.data/"stale-conflict")
        service.sync(Source(original));service.open_edit(service.state()["photos"][0]["id"],edit);service.sync(Source(incoming))
        conflict=service.conflicts()[0]; stale=conflict["revision"]
        # Add a distinct candidate between list and submit; the old token must not mutate state.
        data=service._read(); item=data["photos"][0]
        extra=sample(3); rel="photos/extra.JPG";path=service.root/rel;path.parent.mkdir(parents=True,exist_ok=True);path.write_bytes(extra)
        item.setdefault("versions",[]).append(dict(original=dict(name="MYLO_000001.JPG",size=len(extra),sha256=hashlib.sha256(extra).hexdigest(),path=rel,kind="original"),edits=[]))
        service._save(data); before=service.manifest_path.read_bytes()
        with self.assertRaises(Conflict):
            service.resolve("stale-card",1,stale,hashlib.sha256(original).hexdigest(),None)
        self.assertEqual(service.manifest_path.read_bytes(),before)

    def test_unchanged_sync_detects_missing_or_corrupt_local_blob(self):
        import hashlib
        from desktop.gallery import LibraryImport
        raw=sample(0)
        class Source:
            def state(self): return dict(source_id="blob-card",photos=[dict(name="MYLO_000001.JPG",size=len(raw),sha256=hashlib.sha256(raw).hexdigest())])
            def photo(self,name): return raw
        service=LibraryImport(self.data/"blob-check");service.sync(Source())
        record=service._read()["photos"][0]["original"];path=service.root/record["path"];path.unlink()
        result=service.sync(Source())
        self.assertIn("error",result)
        self.assertFalse(result.get("unchanged",False))

    def test_conflict_resolution_preserves_both_selected_payloads_and_completes_cursor(self):
        import hashlib, json
        from desktop.gallery import LibraryImport
        original, edit, incoming = sample(0), sample(1), sample(2)
        class Source:
            def __init__(self, raw): self.raw=raw
            def state(self): return dict(source_id="resolve-card",photos=[dict(name="MYLO_000001.JPG",size=len(self.raw),sha256=hashlib.sha256(self.raw).hexdigest())])
            def photo(self,name): return self.raw
        service=LibraryImport(self.data/"library-resolve")
        service.sync(Source(original)); original_id=service.state()["photos"][0]["id"]
        service.open_edit(original_id,edit)
        result=service.sync(Source(incoming)); self.assertTrue(result["conflicts"])
        conflict=service.conflicts()[0]
        candidate=next(c for c in conflict["candidates"] if c["original"]["sha256"]==hashlib.sha256(original).hexdigest())
        resumed=service.resolve_and_resume(conflict["source_id"],1,conflict["revision"],
                                           candidate["original"]["sha256"],hashlib.sha256(edit).hexdigest())
        self.assertFalse(resumed.get("conflicts",False))
        self.assertEqual({original,edit},{service.photo(p["id"]) for p in service.state()["photos"]})
        archived_id=service._photo_id("resolve-card","MYLO_000001.JPG",hashlib.sha256(incoming).hexdigest())
        self.assertEqual(service.photo(archived_id),incoming)
        self.assertIn(edit,[service.photo(p["id"]) for p in service.state()["photos"] if p["kind"]=="edit"])
        data=json.loads(service.manifest_path.read_text(encoding="utf-8"))
        self.assertIn("resolve-card",data["sync"])

    def test_both_conflict_choices_select_matching_original_edit_pair(self):
        import hashlib
        from desktop.gallery import LibraryImport
        original, edit, incoming=sample(0),sample(1),sample(2)
        class Source:
            def __init__(self,raw):self.raw=raw
            def state(self):return dict(source_id="choices-card",photos=[dict(name="MYLO_000001.JPG",size=len(self.raw),sha256=hashlib.sha256(self.raw).hexdigest())])
            def photo(self,name):return self.raw
        for choose_remote in (False,True):
            root=self.data/("choice-remote" if choose_remote else "choice-local")
            service=LibraryImport(root);service.sync(Source(original));service.open_edit(service.state()["photos"][0]["id"],edit);service.sync(Source(incoming))
            conflict=service.conflicts()[0]
            chosen_hash=hashlib.sha256(incoming if choose_remote else original).hexdigest()
            service.resolve("choices-card",1,conflict["revision"],chosen_hash,None)
            state=LibraryImport(root).state()["photos"]
            self.assertEqual([p["sha256"] for p in state if p["kind"]=="original"],[chosen_hash])

    def test_local_and_remote_edits_require_resolution_and_keep_active_pair_after_restart(self):
        import hashlib
        from desktop.gallery import LibraryImport
        original, local_edit, remote_edit = sample(0), sample(1), sample(2)
        class Source:
            def __init__(self, edit): self.edit=edit
            def state(self):
                photos=[dict(name="MYLO_000001.JPG",size=len(original),sha256=hashlib.sha256(original).hexdigest())]
                if self.edit: photos.append(dict(name="MYLO_000001_EDIT_0001.JPG",size=len(self.edit),sha256=hashlib.sha256(self.edit).hexdigest()))
                return dict(source_id="pair-card",photos=photos)
            def photo(self,name): return original if "EDIT" not in name else self.edit
        service=LibraryImport(self.data/"library-pair")
        service.sync(Source(None)); base_id=service.state()["photos"][0]["id"]
        service.open_edit(base_id,local_edit)
        result=service.sync(Source(remote_edit))
        self.assertTrue(result.get("conflicts"))
        self.assertNotIn("pair-card",service._read()["sync"])
        conflict=service.conflicts()[0]
        self.assertEqual({e["sha256"] for c in conflict["candidates"] for e in c["edits"]},
                         {hashlib.sha256(local_edit).hexdigest(),hashlib.sha256(remote_edit).hexdigest()})
        candidate=next(c for c in conflict["candidates"] if c["original"]["sha256"]==hashlib.sha256(original).hexdigest())
        service.resolve(conflict["source_id"],1,conflict["revision"],candidate["original"]["sha256"],hashlib.sha256(local_edit).hexdigest())
        restarted=LibraryImport(self.data/"library-pair")
        active=restarted.state()["photos"]
        self.assertEqual({p["kind"] for p in active},{"original","edit"})
        self.assertEqual({restarted.photo(p["id"]) for p in active},{original,local_edit})

        again = restarted.sync(Source(remote_edit))
        self.assertFalse(again.get("error") or again.get("conflicts"))
        self.assertIn("pair-card", restarted._read()["sync"])
        self.assertEqual({restarted.photo(p["id"]) for p in restarted.state()["photos"]},
                         {original, local_edit})
        self.assertTrue(restarted.sync(Source(remote_edit))["unchanged"])

    def test_remote_edit_choice_is_stable_on_replay(self):
        import hashlib
        from desktop.gallery import LibraryImport
        base, local, remote = sample(0), sample(1), sample(2)
        original_name = "MYLO_000001.JPG"
        edit_name = "MYLO_000001_EDIT_0001.JPG"
        digest = lambda raw: hashlib.sha256(raw).hexdigest()

        class Source:
            files = {original_name:base}
            def state(self):
                return dict(source_id="card", photos=[
                    dict(name=n, sha256=digest(b), size=len(b)) for n,b in self.files.items()])
            def photo(self, name):
                return self.files[name]

        src = Source()
        root = self.data / "remote-choice"
        lib = LibraryImport(root)
        lib.sync(src)
        original_id = lib.state()["photos"][0]["id"]
        lib.open_edit(original_id, local)
        src.files[edit_name] = remote
        self.assertTrue(lib.sync(src)["conflicts"])
        conflict, = lib.conflicts()
        self.assertEqual(len(conflict["candidates"][0]["edits"]), 2)
        candidate = conflict["candidates"][0]
        payloads = {digest(base): base, digest(local): local, digest(remote): remote}
        self.assertEqual(lib.photo(candidate["original"]["id"]), base)
        for edit_candidate in candidate["edits"]:
            self.assertEqual(lib.photo(edit_candidate["id"]), payloads[edit_candidate["sha256"]])
        result = lib.resolve_and_resume("card", 1, conflict["revision"], digest(base), digest(remote))
        self.assertFalse(result.get("error") or result.get("conflicts"))
        restarted = LibraryImport(root)
        self.assertTrue(restarted.sync(src)["unchanged"])
        self.assertEqual({restarted.photo(p["id"]) for p in restarted.state()["photos"]}, {base,remote})
        self.assertEqual(restarted.photo(lib._photo_id("card", edit_name, digest(local))), local)

    def test_first_sync_with_multiple_remote_edits_is_conflict_until_selected(self):
        import hashlib
        from desktop.gallery import LibraryImport
        original, edit_a, edit_b=sample(0),sample(1),sample(2)
        class Source:
            def state(self): return dict(source_id="legacy-edits",photos=[
                dict(name="MYLO_000001.JPG",size=len(original),sha256=hashlib.sha256(original).hexdigest()),
                dict(name="MYLO_000001_EDIT_0001.JPG",size=len(edit_a),sha256=hashlib.sha256(edit_a).hexdigest()),
                dict(name="MYLO_000001_EDIT_0002.JPG",size=len(edit_b),sha256=hashlib.sha256(edit_b).hexdigest())])
            def photo(self,name): return {"MYLO_000001.JPG":original,"MYLO_000001_EDIT_0001.JPG":edit_a,"MYLO_000001_EDIT_0002.JPG":edit_b}[name]
        service=LibraryImport(self.data/"legacy-edits")
        result=service.sync(Source())
        self.assertTrue(result.get("conflicts"))
        self.assertNotIn("legacy-edits",service._read()["sync"])
        self.assertEqual(len(service.conflicts()[0]["candidates"][0]["edits"]),2)
