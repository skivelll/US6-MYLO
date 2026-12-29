"""Progress is the count of verified source JPEG entries, not frame groups."""
from io import BytesIO
from pathlib import Path
from tempfile import TemporaryDirectory
import hashlib
import unittest

from PIL import Image
from .gallery import LibraryImport


def jpeg(color):
    stream = BytesIO()
    Image.new("RGB", (12, 9), color).save(stream, format="JPEG")
    return stream.getvalue()


class Source:
    def __init__(self, originals, edits, on_read=None):
        self.images = {}
        self.on_read = on_read
        for n in range(1, originals + 1):
            self.images[f"MYLO_{n:06d}.JPG"] = jpeg((n, 10, 20))
        for n, count in edits.items():
            for i in range(1, count + 1):
                self.images[f"MYLO_{n:06d}_EDIT_{i:04d}.JPG"] = jpeg((n, i + 100, 120))

    def state(self):
        return dict(mode="usb", version=1, source_id="synthetic-progress-card",
                    photos=[dict(name=n, size=len(raw),
                                 sha256=hashlib.sha256(raw).hexdigest())
                            for n, raw in self.images.items()])

    def photo(self, name):
        if self.on_read:
            self.on_read(name)
        return self.images[name]


class ImportProgress(unittest.TestCase):
    def setUp(self):
        self.directory = TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.lib = LibraryImport(Path(self.directory.name) / "library")

    def update(self, source):
        self.lib.update(source)
        self.lib.worker.join(20)
        self.assertFalse(self.lib.worker.is_alive())
        return self.lib.state()["library"]

    def assert_status(self, status, done, total, cancelled=False):
        self.assertFalse(status["running"])
        self.assertIsNone(status["error"])
        self.assertEqual(status["cancelled"], cancelled)
        self.assertEqual((status["done"], status["total"]), (done, total))

    def test_mixed_69_originals_11_edits_and_recheck(self):
        source = Source(69, {n: 1 for n in range(1, 12)})
        self.assert_status(self.update(source), 80, 80)
        groups = self.lib._read()["photos"]
        self.assertEqual(len(groups), 69)
        records = [r for group in groups for r in [group["original"], *group["edits"]]]
        self.assertEqual(len(records), 80)
        for record in records:
            self.assertEqual((self.lib.root / record["path"]).read_bytes(),
                             source.images[record["name"]])
        # Cached, verified entries are processed even when no new bytes are needed.
        source.on_read = lambda _: self.fail("unchanged validated entry fetched again")
        self.assert_status(self.update(source), 80, 80)

    def test_intermediate_progress_and_cancel_after_complete_group(self):
        seen = []
        def on_read(name):
            if name == "MYLO_000002.JPG":
                seen.append(self.lib.state()["library"]["done"])
            if name == "MYLO_000002_EDIT_0001.JPG":
                self.lib.cancel()
        source = Source(3, {1: 2, 2: 1}, on_read)
        self.assert_status(self.update(source), 5, 6, cancelled=True)
        self.assertEqual(seen, [3])
        groups = self.lib._read()["photos"]
        self.assertEqual([p["number"] for p in groups], [1, 2])
        self.assertEqual(sum(1 + len(p["edits"]) for p in groups), 5)

    def test_partial_failed_group_not_counted(self):
        def on_read(name):
            if name == "MYLO_000002_EDIT_0001.JPG":
                raise OSError("synthetic disconnect")
        source = Source(3, {1: 1, 2: 1}, on_read)
        status = self.update(source)
        self.assertEqual((status["done"], status["total"]), (2, 5))
        self.assertIn("synthetic disconnect", status["error"])
        self.assertFalse(status["running"])
        self.assertEqual([p["number"] for p in self.lib._read()["photos"]], [1])

    def test_empty_update_resets_previous_count(self):
        self.assert_status(self.update(Source(2, {1: 1})), 3, 3)
        self.assert_status(self.update(Source(0, {})), 0, 0)

    def test_empty_sync_resets_previous_count(self):
        self.assert_status(self.update(Source(2, {})), 2, 2)
        result = self.lib.sync(Source(0, {}))
        self.assertNotIn("error", result)
        self.assert_status(self.lib.state()["library"], 0, 0)

    def test_cancel_before_first_group_counts_zero(self):
        source = Source(2, {1: 1})
        state = source.state
        def cancel_at_state():
            self.lib.cancel()
            return state()
        source.state = cancel_at_state
        self.assert_status(self.update(source), 0, 3, cancelled=True)
        self.assertEqual(self.lib._read()["photos"], [])


if __name__ == "__main__":
    unittest.main()
