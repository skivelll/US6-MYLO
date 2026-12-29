"""Independent synthetic checks for the Cam 2 Studio host wave."""
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import threading
import time
import unittest
from zipfile import ZipFile
from io import BytesIO

from desktop.gallery import Gallery, LocalLibrary, sample


class Source:
    def __init__(self, files, source_id="synthetic-card"):
        self.files = dict(files)
        self.source_id = source_id
        self.calls = 0
        self.delay = 0

    def state(self):
        return {"source_id": self.source_id, "photos": [
            {"name": name, "size": len(raw), "sha256": hashlib.sha256(raw).hexdigest()}
            for name, raw in sorted(self.files.items())]}

    def photo(self, name):
        self.calls += 1
        if self.delay:
            time.sleep(self.delay)
        return self.files[name]


class StudioNext(unittest.TestCase):
    def wait(self, library):
        library.library.worker.join(10)
        self.assertFalse(library.library.worker.is_alive())
        return library.library.state()["library"]

    def test_first_import_changed_same_name_and_original_preservation(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp) / "library"
            first = sample(0)
            second = sample(1)
            source = Source({"MYLO_000001.JPG": first})
            library = LocalLibrary(root, source)
            library.update(); self.wait(library)
            original_sha = hashlib.sha256(first).hexdigest()
            original_path = next(root.rglob("*.JPG"))
            source.files["MYLO_000001.JPG"] = second
            library.update(); status = self.wait(library)
            self.assertEqual(status["error"], None)
            self.assertEqual(library.library.state()["photos"][0]["sha256"], original_sha)
            self.assertEqual(original_path.read_bytes(), first)
            data = library.library._read()["photos"][0]
            self.assertEqual(len(data["versions"]), 1)

    def test_cancel_checkpoint_resume_and_restart_offline(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp) / "library"
            files = {f"MYLO_{i:06d}.JPG": sample(i % 4) for i in range(1, 7)}
            source = Source(files); source.delay = .03
            library = LocalLibrary(root, source)
            library.update(); time.sleep(.05); library.cancel_update(); cancelled = self.wait(library)
            self.assertTrue(cancelled["cancelled"])
            completed = cancelled["done"]
            library.update(); resumed = self.wait(library)
            self.assertIsNone(resumed["error"])
            self.assertEqual(resumed["done"], 6)
            reopened = LocalLibrary(root, Source(files))
            reopened.source = None
            state = reopened.library.state()
            self.assertEqual(len(state["photos"]), 6)
            self.assertGreaterEqual(completed, 0)

    def test_edit_history_binding_and_bundle_index(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp) / "library"
            source = Source({"MYLO_000001.JPG": sample(0)})
            library = LocalLibrary(root, source)
            library.update(); self.wait(library)
            original = library.library.state()["photos"][0]
            edited = sample(1)
            result = library.edit(original["id"], edited)
            self.assertEqual(result["sha256"], hashlib.sha256(edited).hexdigest())
            reopened = LocalLibrary(root, Source({}))
            state = reopened.library.state()
            edit = next(photo for photo in state["photos"] if photo["kind"] == "edit")
            self.assertEqual(edit["original_sha256"], original["sha256"])
            self.assertEqual(reopened.photo(edit["id"]), edited)
            with ZipFile(BytesIO(reopened.export_bundle())) as archive:
                names = set(archive.namelist())
                self.assertIn("library.json", names)
                self.assertGreaterEqual(len(names), 3)
                manifest = json.loads(archive.read("library.json"))
                self.assertEqual(manifest["version"], 2)

    def test_missing_source_and_duplicate_source_are_blocked(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp) / "library"
            missing = Source({"MYLO_000001_EDIT_0001.JPG": sample(0)})
            library = LocalLibrary(root, missing)
            library.update(); status = self.wait(library)
            self.assertIn("отсутствует оригинал", status["error"])
            duplicate = Source({"MYLO_000001.JPG": sample(0), "MYLO_000001.jpg": sample(1)})
            library = LocalLibrary(Path(tmp) / "duplicate", duplicate)
            library.update(); status = self.wait(library)
            self.assertTrue(status["error"])


if __name__ == "__main__":
    unittest.main()
