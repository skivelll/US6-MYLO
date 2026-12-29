"""Reproducible MYL1 fault injection; these tests never enumerate USB devices."""
import hashlib
from itertools import chain
from io import BytesIO
import json
from pathlib import Path
import tempfile
import time
import unittest
from types import SimpleNamespace
from PIL import Image

from .gallery import Gallery, LibraryImport, DEFAULTS, SLOTS
from .serial_camera import SerialCamera
from .usb_link import CHUNK, HEADER, CameraError, UsbLink, pack, read_frame


def synthetic_jpeg(size):
    """Create an exact-size, decodable synthetic JPEG using valid COM segments."""
    image = Image.new("RGB", (64, 64), (25, 90, 145))
    encoded = BytesIO()
    image.save(encoded, "JPEG", quality=80)
    base = encoded.getvalue()
    if size < len(base):
        raise ValueError("Requested JPEG size is smaller than synthetic base")
    extra = size - len(base)
    if not extra:
        return base
    count = (extra + 65536) // 65537
    payload_bytes = extra - 4 * count
    if payload_bytes < 0:
        raise ValueError("Cannot exactly pad JPEG")
    segments = bytearray()
    remaining = payload_bytes
    for index in range(count):
        amount = min(65533, remaining)
        segments.extend(b"\xff\xfe" + (amount + 2).to_bytes(2, "big") + bytes([index & 255]) * amount)
        remaining -= amount
    return base[:-2] + bytes(segments) + base[-2:]


class FaultTransport:
    def __init__(self, gallery, fault=None, cut_after=0):
        self.gallery, self.fault, self.cut_after = gallery, fault, cut_after
        self.sequence = 0
        self.response_frames = iter(())
        self.current = BytesIO()
        self.calls = 0
        self.response_bytes = 0

    def read(self, count):
        if self.fault == "delay":
            import time
            time.sleep(.01)
        if self.fault == "disconnect" and self.response_bytes >= self.cut_after:
            return b""
        amount = min(count, 73 if self.fault in ("partial", "repeat") else count)
        if self.fault == "disconnect":
            amount = min(amount, max(1, self.cut_after-self.response_bytes))
        output = bytearray()
        while len(output) < amount:
            block = self.current.read(amount-len(output))
            if not block:
                try:
                    self.current = BytesIO(next(self.response_frames))
                except StopIteration:
                    break
                continue
            if self.fault == "corrupt" and self.response_bytes >= 40 and not output:
                block = bytes([block[0] ^ 1]) + block[1:]
            output.extend(block)
            self.response_bytes += len(block)
        return bytes(output)

    def write(self, packet):
        self.calls += 1
        self.sequence += 1
        if self.fault == "repeat" and self.calls > 1:
            return len(packet)
        request = json.loads(read_frame(BytesIO(packet), self.sequence, 1024))
        if self.fault == "lost":
            self.response = BytesIO()
            return len(packet)
        name = request.get("name")
        photo = self.gallery.photo(name) if request["op"] == "photo" else b""
        if request["op"] == "photo":
            metadata = pack(self.sequence, json.dumps(dict(version=1, name=name, size=len(photo),
                sha256=hashlib.sha256(photo).hexdigest())).encode())
            def frames():
                yield metadata
                for offset in range(0, len(photo), CHUNK):
                    yield pack(self.sequence, photo[offset:offset+CHUNK])
        else:
            state = self.gallery.state()
            frame = pack(self.sequence, json.dumps(dict(state, version=1)).encode())
            def frames():
                yield frame
        stream = frames()
        self.response_frames = chain(stream, frames()) if self.fault == "repeat" else stream
        self.current = BytesIO()
        self.response_bytes = 0
        return len(packet)


class SerialPeer:
    """Tiny in-memory pyserial-shaped endpoint; no port discovery or OS handle."""
    def __init__(self, fault=None):
        self.port = "VIRTUAL-COM"
        self.fault = fault
        self.file = synthetic_jpeg(256 * 1024)
        self.sequence = 0
        self.buf = BytesIO()
        self.closed = False
    def reset_input_buffer(self):
        self.buf = BytesIO()
    @property
    def in_waiting(self):
        return len(self.buf.getvalue()) - self.buf.tell()
    def read(self, count):
        return self.buf.read(min(count, 97))
    def close(self):
        self.closed = True
    def write(self, data):
        if data in (b"Y", b"Z"):
            self.buf = BytesIO(b"MYLO/2 READY\n")
            return 1
        request_seq = HEADER.unpack_from(data)[1]
        request = json.loads(read_frame(BytesIO(data), request_seq, 1024))
        self.sequence = request_seq
        meta = dict(version=1, name=request["name"], size=len(self.file),
                    sha256=("0"*64 if self.fault == "sha" else hashlib.sha256(self.file).hexdigest()))
        frames = [pack(self.sequence, json.dumps(meta).encode())]
        frames.extend(pack(self.sequence, self.file[i:i+CHUNK]) for i in range(0, len(self.file), CHUNK))
        if self.fault == "lost":
            self.buf = BytesIO()
        else:
            self.buf = BytesIO(b"".join(frames))
        return len(data)


class UsbFaultTests(unittest.TestCase):
    def test_missing_ready_between_requests_blocks_binary_write(self):
        from .serial_camera import Session

        class ReadyDropPeer:
            def __init__(self):
                self.sequence = 0
                self.ready_calls = 0
                self.binary_writes = 0
                self.buf = BytesIO()

            def reset_input_buffer(self):
                self.buf = BytesIO()

            @property
            def in_waiting(self):
                return len(self.buf.getvalue()) - self.buf.tell()

            def read(self, count):
                return self.buf.read(count)

            def write(self, data):
                if data in (b"Y", b"Z"):
                    self.ready_calls += 1
                    if self.ready_calls == 1:
                        self.buf = BytesIO(b"MYLO/2 READY\n")
                    return 1
                self.binary_writes += 1
                self.sequence += 1
                self.buf = BytesIO(pack(self.sequence, json.dumps({"version": 1, "photos": [],
                    "settings": DEFAULTS, "recipes": [None] * 4, "revision": 0,
                    "next": None}).encode()))
                return len(data)

        peer = ReadyDropPeer()
        session = Session(peer)
        link = UsbLink(session)
        session.deadline = time.monotonic() + 1
        session.idle = 1
        link.state()
        with self.assertRaises((CameraError, ConnectionError, TimeoutError)):
            link.state()
        self.assertEqual(peer.ready_calls, 2)
        self.assertEqual(peer.binary_writes, 1)

    def test_windows_995_read_error_closes_transport_before_read_retry(self):
        class WindowsAbortPeer(SerialPeer):
            def __init__(self, abort_read=False):
                super().__init__()
                self.abort_read = abort_read
                self.abort_next_read = False

            def read(self, count):
                if self.abort_next_read:
                    self.abort_next_read = False
                    error = OSError(995, "The I/O operation has been aborted")
                    error.winerror = 995
                    raise error
                return super().read(count)

            def write(self, data):
                if data in (b"Y", b"Z"):
                    return super().write(data)
                request_seq = HEADER.unpack_from(data)[1]
                request = json.loads(read_frame(BytesIO(data), request_seq, 1024))
                self.sequence = request_seq
                state = dict(version=1, photos=[], settings=DEFAULTS,
                             recipes=[None] * 4, revision=0, next=None)
                self.buf = BytesIO(pack(self.sequence, json.dumps(state).encode()))
                self.abort_next_read = self.abort_read
                return len(data)

        aborted = WindowsAbortPeer(True)
        recovered = WindowsAbortPeer()
        peers = iter((aborted, recovered))
        camera = SerialCamera(lambda: next(peers))
        try:
            state = camera.state()
            self.assertIn("photos", state)
            self.assertTrue(aborted.closed)
            self.assertFalse(recovered.closed)
        finally:
            camera.close()
        self.assertTrue(recovered.closed)

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.gallery = Gallery(Path(self.temp.name))
        self.name = self.gallery.state()["photos"][0]["name"]

    def tearDown(self):
        self.temp.cleanup()

    def test_partial_delivery_and_duplicate_response_are_handled_by_frame_sequence(self):
        expected = self.gallery.photo(self.name)
        self.assertEqual(UsbLink(FaultTransport(self.gallery, "partial")).photo(self.name), expected)
        peer = FaultTransport(self.gallery, "repeat")
        link = UsbLink(peer)
        self.assertEqual(link.photo(self.name), expected)
        with self.assertRaises((ConnectionError, ValueError)):
            link.state()

    def test_disconnect_loss_and_corrupt_block_fail_closed(self):
        for fault, cut in (("disconnect", 50), ("lost", 0), ("corrupt", 80)):
            with self.subTest(fault=fault), self.assertRaises((ConnectionError, ValueError)):
                UsbLink(FaultTransport(self.gallery, fault, cut)).photo(self.name)

    def test_disconnect_at_metadata_and_each_jpeg_transfer_stage(self):
        data = self.gallery.photo(self.name)
        metadata = json.dumps(dict(version=1, name=self.name, size=len(data),
            sha256=hashlib.sha256(data).hexdigest())).encode()
        metadata_frame_bytes = 16 + len(metadata)
        total = metadata_frame_bytes + sum(16 + len(data[i:i+CHUNK]) for i in range(0, len(data), CHUNK))
        cut_points = (1, 16, metadata_frame_bytes + 1,
                      metadata_frame_bytes + 16 + min(CHUNK, len(data)//2), total - 1)
        for cut in cut_points:
            with self.subTest(cut=cut), self.assertRaises((ConnectionError, ValueError)):
                UsbLink(FaultTransport(self.gallery, "disconnect", cut)).photo(self.name)

    def test_streaming_sink_is_not_reported_complete_on_integrity_failure(self):
        peer = FaultTransport(self.gallery, "corrupt", 64)
        sink = BytesIO()
        with self.assertRaises((ConnectionError, ValueError)):
            UsbLink(peer).photo(self.name, sink=sink)
        self.assertNotEqual(hashlib.sha256(sink.getvalue()).hexdigest(),
                            hashlib.sha256(self.gallery.photo(self.name)).hexdigest())

    def test_cancelled_transfer_does_not_return_a_photo(self):
        from threading import Event
        cancel = Event()
        cancel.set()
        with self.assertRaises(CameraError):
            UsbLink(FaultTransport(self.gallery)).photo(self.name, sink=BytesIO(), cancel=cancel)

    def test_delayed_transport_obeys_a_finite_read_deadline(self):
        class Stalling(FaultTransport):
            def read(self, count):
                time.sleep(.01)
                return b""
        class DeadlineStream(Stalling):
            def read(self, count):
                if time.monotonic() >= self.deadline:
                    raise TimeoutError("virtual deadline")
                return super().read(count)
        peer = DeadlineStream(self.gallery)
        peer.deadline = time.monotonic() + .03
        started = time.monotonic()
        with self.assertRaises((ConnectionError, TimeoutError)):
            UsbLink(peer).photo(self.name)
        self.assertLess(time.monotonic() - started, .5)

    def test_100_repeated_connect_disconnect_cycles_close_virtual_transport(self):
        for _ in range(100):
            peer = FaultTransport(self.gallery, "lost")
            with self.assertRaises(ConnectionError):
                UsbLink(peer).photo(self.name)
            peer.current.close()

    def test_catalog_load_at_100_1000_and_5000_records(self):
        from .gallery import DEFAULTS
        class CatalogPeer:
            def __init__(self, count):
                self.count = count
                self.sequence = 0
            def write(self, packet):
                self.sequence += 1
                request = json.loads(read_frame(BytesIO(packet), self.sequence, 1024))
                start = request.get("offset", 0)
                end = min(self.count, start + 10)
                entries = [dict(name=f"MYLO_{i+1:06d}.JPG", size=256*1024,
                                sha256="a"*64) for i in range(start, end)]
                state = dict(settings=DEFAULTS, revision=1, recipes=[None]*4,
                             photos=entries, next=end if end < self.count else None)
                self.response = BytesIO(pack(self.sequence,
                    json.dumps(dict(state, version=1)).encode()))
                return len(packet)
            def read(self, count):
                return self.response.read(min(count, 97))
        results = []
        for count in (100, 1000, 5000):
            peer = CatalogPeer(count)
            started = time.perf_counter()
            state = UsbLink(peer).state()
            results.append((count, len(state["photos"]), time.perf_counter()-started))
            self.assertEqual(len(state["photos"]), count)
        self.assertEqual([row[:2] for row in results], [(100,100),(1000,1000),(5000,5000)])

    def test_exact_size_synthetic_jpegs_decode_at_all_requested_sizes(self):
        for size in (256*1024, 1024*1024, 4*1024*1024, 16*1024*1024):
            with self.subTest(size=size):
                raw = synthetic_jpeg(size)
                self.assertEqual(len(raw), size)
                with Image.open(BytesIO(raw)) as image:
                    image.verify()

    def test_library_stream_import_keeps_previous_data_and_removes_partial(self):
        expected = self.gallery.photo(self.name)
        digest = hashlib.sha256(expected).hexdigest()
        class Source:
            def __init__(self, broken=False):
                self.broken = broken
            def state(self):
                return dict(source_id="synthetic-card", photos=[dict(name="MYLO_000001.JPG",
                    size=len(expected), sha256=digest)])
            def photo_to(self, name, sink, cancel=None, progress=None):
                sink.write(expected[:len(expected)//2])
                if self.broken:
                    raise ConnectionError("virtual link lost")
                sink.write(expected[len(expected)//2:])
                return len(expected)
        with tempfile.TemporaryDirectory() as directory:
            library = LibraryImport(Path(directory))
            library.sync(Source(broken=True))
            self.assertFalse(library.state()["photos"])
            self.assertFalse(list(Path(directory).rglob("*.partial")))
            library = LibraryImport(Path(directory))  # Studio restart
            library.sync(Source())
            self.assertEqual(library.photo("MYLO_000001.JPG"), expected)
            self.assertEqual(hashlib.sha256(library.photo("MYLO_000001.JPG")).hexdigest(), digest)

    def test_photo_read_disconnect_does_not_retry_against_reconnected_card(self):
        from .serial_camera import SerialCamera
        first = SerialPeer("lost")
        first.file = synthetic_jpeg(4096)
        second = SerialPeer()
        second.file = synthetic_jpeg(4096)
        constructed = []
        def factory():
            constructed.append(True)
            return first if len(constructed) == 1 else second
        camera = SerialCamera(factory)
        # The listing contains no SHA, as on current MYL1.
        with self.assertRaises(CameraError):
            camera.photo_to("MYLO_000001.JPG", BytesIO())
        self.assertEqual(len(constructed), 1)
        self.assertTrue(first.closed)
        self.assertFalse(second.closed)

    def test_library_import_rejects_source_switch_and_bad_jpeg_before_publication(self):
        valid_a = synthetic_jpeg(4096)
        valid_b = bytearray(valid_a)
        marker = valid_a.index(b"\xff\xfe")
        valid_b[marker + 6] ^= 1
        valid_b = bytes(valid_b)
        invalid = b"not-a-jpeg" * 400

        class Source:
            def __init__(self, mode, data):
                self.mode, self.data, self.card = mode, data, "card-A"
            def state(self):
                entry = dict(name="MYLO_000001.JPG", size=len(self.data))
                # Explicitly cover both missing SHA and SHA-described invalid JPEG.
                if self.mode == "invalid-sha":
                    entry["sha256"] = hashlib.sha256(self.data).hexdigest()
                return dict(source_id=self.card, photos=[entry])
            def photo_to(self, name, sink, **kwargs):
                if self.mode == "switch":
                    self.card = "card-B"
                sink.write(self.data)
                return len(self.data)

        for mode, payload in (("switch", valid_b), ("no-sha", invalid), ("invalid-sha", invalid)):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as directory:
                library = LibraryImport(Path(directory))
                files_before = set(Path(directory).rglob("*.JPG"))
                source = Source(mode, payload)
                library.sync(source)
                self.assertEqual(library.state()["photos"], [])
                self.assertFalse(list(Path(directory).rglob("*.partial")))
                self.assertEqual(set(Path(directory).rglob("*.JPG")), files_before)
                source.mode = "valid"
                source.data = valid_a
                source.card = "card-A"
                library.sync(source)
                self.assertEqual(len(library.state()["photos"]), 1)
                self.assertEqual(library.photo("MYLO_000001.JPG"), valid_a)

    def test_duplicate_size_and_identical_contents_remain_card_scoped(self):
        contents = synthetic_jpeg(4096)
        class Source:
            def __init__(self, card, data):
                self.card, self.data = card, data
            def state(self):
                return dict(source_id=self.card, photos=[dict(name="MYLO_000001.JPG",
                    size=len(self.data), sha256=hashlib.sha256(self.data).hexdigest())])
            def photo_to(self, name, sink, **kwargs):
                sink.write(self.data)
                return len(self.data)
        with tempfile.TemporaryDirectory() as directory:
            library = LibraryImport(Path(directory))
            library.sync(Source("card-A", contents))
            library.sync(Source("card-B", contents))
            indexed = library.state()["photos"]
            self.assertEqual({photo["source_id"] for photo in indexed}, {"card-A", "card-B"})
            self.assertEqual(len(indexed), 2)
            self.assertEqual([library.photo("MYLO_000001.JPG") for _ in range(2)], [contents, contents])

    def test_corrupt_edit_is_not_published_and_existing_original_and_edit_survive_restart(self):
        original = synthetic_jpeg(4096)
        edit = synthetic_jpeg(8192)
        invalid_edit = b"bad-edit" * 500
        class Source:
            def __init__(self, edit_bytes): self.edit_bytes = edit_bytes
            def state(self):
                return dict(source_id="edit-card", photos=[
                    dict(name="MYLO_000001.JPG", size=len(original), sha256=hashlib.sha256(original).hexdigest()),
                    dict(name="MYLO_000001_EDIT_0001.JPG", size=len(self.edit_bytes), sha256=hashlib.sha256(self.edit_bytes).hexdigest())])
            def photo_to(self, name, sink, **kwargs):
                raw = original if "_EDIT_" not in name else self.edit_bytes
                sink.write(raw)
                return len(raw)
        with tempfile.TemporaryDirectory() as directory:
            library = LibraryImport(Path(directory))
            library.sync(Source(edit))
            saved_ids = library.state()["photos"]
            self.assertTrue(saved_ids)
            before = {p["name"]: library.photo(p["name"]) for p in saved_ids}
            library.sync(Source(invalid_edit))
            self.assertTrue(list(Path(directory).rglob("*.JPG")))
            restarted = LibraryImport(Path(directory))
            self.assertEqual({p["name"]: restarted.photo(p["name"])
                              for p in restarted.state()["photos"]}, before)
            disk_blobs = {path.resolve() for path in (Path(directory) / "photos").rglob("*.JPG")}
            indexed_blobs = {restarted._safe_path(record["path"]).resolve()
                             for item in restarted._read()["photos"]
                             for record in restarted._all_version_records(item)}
            self.assertEqual(disk_blobs, indexed_blobs | {
                restarted._safe_path(record["thumbnail"]).resolve()
                for item in restarted._read()["photos"]
                for record in restarted._all_version_records(item) if record.get("thumbnail")})

    def test_same_size_different_cards_same_names_do_not_cross_after_reconnect_and_repeat(self):
        card_a = synthetic_jpeg(4096)
        changed = bytearray(card_a)
        # Alter valid COM payload so size and dimensions remain identical.
        marker = card_a.index(b"\xff\xfe")
        changed[marker + 6] ^= 0x41
        card_b = bytes(changed)

        class CardSource:
            def __init__(self, card, payload):
                self.card, self.payload = card, payload
                self.session_generation = 1
            def state(self):
                return dict(source_id=self.card, photos=[dict(name="MYLO_000001.JPG",
                    size=len(self.payload), sha256=hashlib.sha256(self.payload).hexdigest())])
            def photo_to(self, name, sink, **kwargs):
                sink.write(self.payload)
                return len(self.payload)

        with tempfile.TemporaryDirectory() as directory:
            library = LibraryImport(Path(directory))
            source_a = CardSource("card-A", card_a)
            library.sync(source_a)
            self.assertIsNone(library.status_value["error"])
            original_index = library.state()["photos"]
            original_a_id = original_index[0]["id"]
            self.assertEqual(library.photo(original_a_id), card_a)
            # Idempotent retry of the exact same card/listing retains one frame.
            library.sync(source_a)
            self.assertEqual(len(library.state()["photos"]), 1)
            # Same filename/size, distinct card and bytes must be isolated.
            source_b = CardSource("card-B", card_b)
            library.sync(source_b)
            photos = library.state()["photos"]
            self.assertEqual({photo["source_id"] for photo in photos}, {"card-A", "card-B"})
            self.assertEqual(len(photos), 2)
            self.assertEqual(library.photo(original_a_id), card_a)
            # Previously imported originals remain available after process restart.
            restarted = LibraryImport(Path(directory))
            self.assertEqual(len(restarted.state()["photos"]), 2)
            self.assertEqual(restarted.photo(original_a_id), card_a)
            self.assertEqual({photo["id"] for photo in restarted.state()["photos"]},
                             {photo["id"] for photo in photos})

    def test_source_identity_transitions_are_compared_to_original_snapshot(self):
        raw = synthetic_jpeg(4096)
        class TransitionSource:
            def __init__(self, identities):
                self.identities = iter(identities)
                self.identity = next(self.identities)
            def state(self):
                try: self.identity = next(self.identities)
                except StopIteration: pass
                listing = dict(photos=[dict(name="MYLO_000001.JPG", size=len(raw))])
                if self.identity is not None:
                    listing["source_id"] = self.identity
                return listing
            def photo_to(self, name, sink, **kwargs):
                sink.write(raw)
                return len(raw)
        for identities in (("A", None, None), ("A", "B", "B")):
            with self.subTest(identities=identities), tempfile.TemporaryDirectory() as directory:
                source = TransitionSource(identities)
                library = LibraryImport(Path(directory))
                # snapshot is the first A listing; the next state() values are
                # checked symmetrically against that original, not each other.
                initial = dict(source_id="A", photos=[dict(name="MYLO_000001.JPG", size=len(raw))])
                library._run_locked(source, initial)
                self.assertEqual(library.state()["photos"], [])
                self.assertFalse(list(Path(directory).rglob("*.partial")))
                self.assertFalse(list((Path(directory) / "photos").rglob("*.JPG")))

    def test_source_identity_same_card_and_reverse_transition(self):
        raw = synthetic_jpeg(4096)
        class Source:
            session_generation = 1
            def __init__(self, ids): self.ids = iter(ids)
            def state(self):
                current = next(self.ids, None)
                listing = dict(photos=[dict(name="MYLO_000001.JPG", size=len(raw))])
                if current is not None: listing["source_id"] = current
                return listing
            def photo_to(self, name, sink, **kwargs):
                sink.write(raw)
                return len(raw)
        cases = (("A", "A", "A", True), (None, "A", "A", False),
                 ("A", "A", None, False), ("A", "A", "B", False))
        for first, before, after, succeeds in cases:
            with self.subTest(first=first, before=before, after=after), tempfile.TemporaryDirectory() as directory:
                source = Source((before, after))
                library = LibraryImport(Path(directory))
                initial = dict(photos=[dict(name="MYLO_000001.JPG", size=len(raw))])
                if first is not None: initial["source_id"] = first
                library._run_locked(source, initial)
                self.assertEqual(bool(library.state()["photos"]), succeeds)
                self.assertEqual(bool(list((Path(directory) / "photos").rglob("*.JPG"))), succeeds)
                self.assertFalse(list(Path(directory).rglob("*.partial")))

    def test_generation_change_inside_final_catalog_state_aborts_id_and_unknown_source(self):
        raw = synthetic_jpeg(4096)
        class TransitionSource:
            session_generation = 1
            def __init__(self, identity): self.identity=identity; self.calls=0
            def state(self):
                self.calls += 1
                # Initial snapshot is supplied by the caller; two importer
                # state calls follow, so reconnect on the final one.
                if self.calls == 2: self.session_generation += 1
                result=dict(photos=[dict(name="MYLO_000001.JPG",size=len(raw))])
                if self.identity is not None: result["source_id"]=self.identity
                return result
            def photo_to(self,name,sink,**kwargs): sink.write(raw); return len(raw)
        for identity in ("A", None):
            with self.subTest(identity=identity), tempfile.TemporaryDirectory() as directory:
                source=TransitionSource(identity); library=LibraryImport(Path(directory))
                initial=dict(photos=[dict(name="MYLO_000001.JPG",size=len(raw))])
                if identity is not None: initial["source_id"]=identity
                library._run_locked(source, initial)
                self.assertIsNotNone(library.status_value["error"])
                self.assertFalse(library.state()["photos"])
                self.assertFalse(list(Path(directory).rglob("*.partial")))
                self.assertFalse(list((Path(directory)/"photos").rglob("*.JPG")))

    def test_generation_change_preserves_previously_imported_photos(self):
        raw=synthetic_jpeg(4096)
        class Source:
            session_generation=1
            def __init__(self): self.calls=0
            def state(self):
                self.calls+=1
                photos=[dict(name="MYLO_000001.JPG",size=len(raw)),
                        dict(name="MYLO_000002.JPG",size=len(raw))]
                if self.calls==4: self.session_generation+=1
                return dict(source_id="A",photos=photos)
            def photo_to(self,name,sink,**kwargs): sink.write(raw); return len(raw)
        with tempfile.TemporaryDirectory() as directory:
            source=Source(); library=LibraryImport(Path(directory))
            library._run_locked(source)
            self.assertEqual([p["name"] for p in library.state()["photos"]], ["MYLO_000001.JPG"])
            self.assertFalse(list(Path(directory).rglob("*.partial")))

    def test_serial_camera_virtual_peer_reconnect_in_final_catalog_state_aborts(self):
        from .serial_camera import SerialCamera
        raw=synthetic_jpeg(4096)
        class Peer:
            def __init__(self, camera, files, reconnect_on_state=0):
                self.camera=camera; self.files=files; self.reconnect_on_state=reconnect_on_state
                self.state_calls=0; self.closed=False; self.sequence=0
            def write(self, packet):
                self.sequence+=1
                if packet in (b"Y",b"Z"):
                    self.buf=BytesIO(b"MYLO/2 READY\n"); return 1
                request=json.loads(read_frame(BytesIO(packet),self.sequence,1024))
                if request["op"]=="state":
                    self.state_calls+=1
                    if self.state_calls==self.reconnect_on_state:
                        self.camera.link = None
                        raise OSError("virtual reconnect during final state")
                    result=dict(version=1,source_id="A",photos=[dict(name=n,size=len(v)) for n,v in self.files.items()])
                elif request["op"]=="photo":
                    payload=self.files[request["name"]]
                    result=dict(version=1,name=request["name"],size=len(payload),sha256=hashlib.sha256(payload).hexdigest())
                else: raise AssertionError(request)
                frames=[pack(self.sequence,json.dumps(result).encode())]
                if request["op"]=="photo": frames.extend(pack(self.sequence,payload[i:i+CHUNK]) for i in range(0,len(payload),CHUNK))
                self.buf=BytesIO(b"".join(frames)); return len(packet)
            def read(self,count): return self.buf.read(min(count,4096))
            def close(self): self.closed=True
            def reset_input_buffer(self): self.buf=BytesIO()
            @property
            def in_waiting(self): return len(self.buf.getvalue())-self.buf.tell()
            @property
            def port(self): return self
        camera=SerialCamera(lambda: None)
        first=Peer(camera,{"MYLO_000001.JPG":raw},reconnect_on_state=3)
        second=Peer(camera,{"MYLO_000001.JPG":raw})
        peers=iter((first,second)); camera.factory=lambda: next(peers,second)
        with tempfile.TemporaryDirectory() as directory:
            library=LibraryImport(Path(directory)); library._run_locked(camera)
            self.assertEqual(camera.session_generation,2)
            self.assertFalse(library.state()["photos"])
            self.assertFalse(list(Path(directory).rglob("*.partial")))
            self.assertFalse(list((Path(directory)/"photos").rglob("*.JPG")))
        camera.close()

    def test_fresh_catalog_cost_scales_linearly_and_records_state_call_count(self):
        raw = synthetic_jpeg(2048)
        rows = []
        class Source:
            session_generation = 1
            def __init__(self, count): self.count=count; self.calls=0
            def state(self):
                self.calls += 1
                return dict(source_id="perf-card",photos=[dict(name=f"MYLO_{n+1:06d}.JPG",size=len(raw))
                                                            for n in range(self.count)])
            def photo_to(self,name,sink,**kwargs): sink.write(raw); return len(raw)
        for count in (100, 1000):
            with tempfile.TemporaryDirectory() as directory:
                source=Source(count); library=LibraryImport(Path(directory))
                started=time.perf_counter(); library._run_locked(source); elapsed=time.perf_counter()-started
                rows.append(dict(files=count,state_calls=source.calls,catalog_entries_returned=count*source.calls,
                                 seconds=round(elapsed,4),seconds_per_file=round(elapsed/count,6)))
        self.assertEqual([row["state_calls"] for row in rows], [2*100+1, 2*1000+1])

    def test_snapshot_fingerprint_is_order_independent_and_preserves_duplicates(self):
        a=dict(name="MYLO_000001.JPG",size=5)
        b=dict(name="MYLO_000002.JPG",size=6,sha256="a"*64)
        self.assertEqual(LibraryImport._snapshot_hash(dict(photos=[a,b])),
                         LibraryImport._snapshot_hash(dict(photos=[b,a])))
        self.assertNotEqual(LibraryImport._snapshot_hash(dict(photos=[a,b])),
                            LibraryImport._snapshot_hash(dict(photos=[a,a])))
        self.assertNotEqual(LibraryImport._snapshot_hash(dict(photos=[a])),
                            LibraryImport._snapshot_hash(dict(photos=[dict(a,size=7)])))
        self.assertNotEqual(LibraryImport._snapshot_hash(dict(photos=[a])),
                            LibraryImport._snapshot_hash(dict(photos=[dict(a,sha256="b"*64)])))

    def test_group_catalog_drift_variants_preserve_prior_pair_and_remove_new_blobs(self):
        original=synthetic_jpeg(4096)
        changed=synthetic_jpeg(4100)
        edit=synthetic_jpeg(4608)
        changed_edit=bytearray(edit); changed_edit[20] ^= 0x11; changed_edit=bytes(changed_edit)
        edit2=synthetic_jpeg(4700)
        def entries(base, edits):
            return [dict(name="MYLO_000001.JPG",size=len(base),sha256=hashlib.sha256(base).hexdigest()),
                    *[dict(name=f"MYLO_000001_EDIT_{i+1:04d}.JPG",size=len(data),
                           **({"sha256":hashlib.sha256(data).hexdigest()} if data is edit else {}))
                      for i,data in enumerate(edits)]]
        class Source:
            session_generation=1
            def __init__(self, mode):
                self.mode=mode; self.calls=0
                self.base=changed if mode=="stable" else original
                self.edits=[changed_edit] if mode=="stable" else [edit]
            def state(self):
                self.calls+=1
                # Initial snapshot is supplied; drift appears on the first
                # repeated catalog and must be compared with the initial one.
                if self.mode!="stable" and self.calls==2:
                    if self.mode=="original-change": self.base=changed
                    elif self.mode=="edit-change": self.edits=[changed_edit]
                    elif self.mode=="edit-appears": self.edits=[edit,edit2]
                    elif self.mode=="edit-disappears": self.edits=[]
                return dict(source_id="stable-card",photos=entries(self.base,self.edits))
            def photo_to(self,name,sink,**kwargs):
                payload=self.base if "_EDIT_" not in name else self.edits[int(name[-8:-4])-1]
                sink.write(payload); return len(payload)
        for mode in ("original-change","edit-change","edit-appears","edit-disappears"):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as directory:
                library=LibraryImport(Path(directory))
                # Seed a correct prior pair; the drifted attempt must preserve it.
                seed=Source("stable"); library.sync(seed)
                prior={p["id"]:library.photo(p["id"]) for p in library.state()["photos"]}
                before_paths={p.resolve() for p in (Path(directory)/"photos").rglob("*.JPG")}
                source=Source(mode)
                initial=dict(source_id="stable-card",photos=entries(original,[edit]))
                library._run_locked(source,initial)
                self.assertIsNotNone(library.status_value["error"])
                current={p["id"]:library.photo(p["id"]) for p in library.state()["photos"]}
                self.assertEqual(current,prior)
                after_paths={p.resolve() for p in (Path(directory)/"photos").rglob("*.JPG")}
                self.assertEqual(after_paths,before_paths)
                self.assertFalse(list(Path(directory).rglob("*.partial")))

    def test_group_catalog_drift_after_completed_groups_preserves_them(self):
        raw=synthetic_jpeg(4096)
        edit=synthetic_jpeg(4608)
        class Source:
            session_generation=1
            def __init__(self): self.calls=0
            def state(self):
                self.calls+=1
                photos=[dict(name=f"MYLO_{n:06d}.JPG",size=len(raw)) for n in (1,2)]
                if self.calls>=5: photos.append(dict(name="MYLO_000002_EDIT_0001.JPG",size=len(edit)))
                return dict(source_id="A",photos=photos)
            def photo_to(self,name,sink,**kwargs):
                payload=edit if "_EDIT_" in name else raw
                sink.write(payload); return len(payload)
        with tempfile.TemporaryDirectory() as directory:
            library=LibraryImport(Path(directory)); library._run_locked(Source())
            self.assertEqual({p["name"] for p in library.state()["photos"]},{"MYLO_000001.JPG"})
            self.assertEqual({p.name for p in (Path(directory)/"photos").rglob("*.JPG")},
                             {next((Path(directory)/"photos").rglob("000001_*.JPG")).name,
                              next((Path(directory)/"photos").rglob("000001_*_THUMB.JPG")).name})
            self.assertFalse(list(Path(directory).rglob("*.partial")))

    def test_pair_group_unchanged_snapshot_imports_original_and_edit(self):
        raw=synthetic_jpeg(4096); edit=synthetic_jpeg(4608)
        class Source:
            session_generation=1
            def state(self):
                return dict(source_id="A",photos=[dict(name="MYLO_000001.JPG",size=len(raw),
                    sha256=hashlib.sha256(raw).hexdigest()),dict(name="MYLO_000001_EDIT_0001.JPG",size=len(edit))])
            def photo_to(self,name,sink,**kwargs):
                payload=edit if "_EDIT_" in name else raw; sink.write(payload); return len(payload)
        with tempfile.TemporaryDirectory() as directory:
            library=LibraryImport(Path(directory)); result=library.sync(Source())
            self.assertNotIn("error",result, library.status_value)
            self.assertEqual({p["kind"] for p in library.state()["photos"]},{"original","edit"})
            self.assertEqual(library.photo("MYLO_000001.JPG"),raw)
            self.assertEqual(library.photo("MYLO_000001_EDIT_0001.JPG"),edit)

    def test_catalog_capability_is_disabled_for_ordinary_transport(self):
        link=UsbLink(object())
        self.assertFalse(getattr(link,"catalog_enabled",False))

    def test_untrusted_peer_attribute_cannot_enable_catalog_commands(self):
        class Spoof:
            catalog_capability=object()
        self.assertFalse(UsbLink(Spoof()).catalog_enabled)

    def test_virtual_catalog_roundtrips_over_serial_camera_and_library(self):
        from .virtual_catalog import VirtualCatalogTransport
        raw=synthetic_jpeg(4096)
        edit=synthetic_jpeg(4608)
        files={"MYLO_000001.JPG":raw,"MYLO_000001_EDIT_0001.JPG":edit}
        transport=VirtualCatalogTransport(files, page_size=1)
        camera=SerialCamera(lambda:transport)
        with tempfile.TemporaryDirectory() as directory:
            library=LibraryImport(Path(directory))
            result=library.sync(camera)
            self.assertNotIn("error",result, library.status_value)
            self.assertEqual(transport.counts["pages"],2)
            self.assertEqual(transport.counts["photos"],2)
            self.assertEqual(transport.counts["checks"],2)
            self.assertEqual(library.photo("MYLO_000001.JPG"),raw)
            self.assertEqual(library.photo("MYLO_000001_EDIT_0001.JPG"),edit)

    def test_fast_catalog_final_check_failure_keeps_import_uncommitted(self):
        from .virtual_catalog import VirtualCatalogTransport
        raw=synthetic_jpeg(4096)
        transport=VirtualCatalogTransport({"MYLO_000001.JPG":raw}, fail_check_at=2)
        camera=SerialCamera(lambda:transport)
        with tempfile.TemporaryDirectory() as directory:
            library=LibraryImport(Path(directory))
            result=library.sync(camera)
            self.assertIn("error",result)
            self.assertIsNone(library._read().get("sync",{}).get(transport.card_id))
            self.assertFalse(list(Path(directory).rglob("*.partial")))

    def test_catalog_capability_loss_after_group_fails_without_cursor(self):
        from .virtual_catalog import VirtualCatalogTransport
        class CloseAfterPhoto(VirtualCatalogTransport):
            def __init__(self, files, close_after=None):
                super().__init__(files)
                self.close_after = close_after
            def write(self, data):
                if self.closed:
                    raise ConnectionError("virtual transport closed")
                size = super().write(data)
                try:
                    request = json.loads(read_frame(BytesIO(data), HEADER.unpack_from(data)[1], 1024))
                except Exception:
                    return size
                if request.get("op") == "catalog_check" and self.counts["checks"] == self.close_after:
                    self.close()
                return size
        raw = synthetic_jpeg(4096)
        peer = CloseAfterPhoto({"MYLO_000001.JPG": raw}, close_after=1)
        camera = SerialCamera(lambda: peer)
        with tempfile.TemporaryDirectory() as directory:
            library = LibraryImport(Path(directory))
            result = library.sync(camera)
            self.assertIn("error", result)
            self.assertEqual(peer.counts["checks"], 1)
            data = library._read()
            self.assertEqual(len(data["photos"]), 1)  # completed group retained
            self.assertNotIn(peer.card_id, data.get("sync", {}))

    def test_update_worker_requires_v1_final_check_after_group(self):
        from .virtual_catalog import VirtualCatalogTransport
        for lose in (False, True):
            with self.subTest(lose=lose), tempfile.TemporaryDirectory() as directory:
                peer = VirtualCatalogTransport({"MYLO_000001.JPG": synthetic_jpeg(4096)})
                class Camera(SerialCamera):
                    def catalog_validate_snapshot(self, snapshot):
                        result = super().catalog_validate_snapshot(snapshot)
                        if lose and peer.counts["checks"] == 1:
                            self.close()
                        return result
                camera = Camera(lambda: peer)
                library = LibraryImport(Path(directory))
                library.update(camera)
                worker = library.worker
                worker.join(10)
                self.assertFalse(worker.is_alive(), "update worker did not finish")
                data = library._read()
                self.assertEqual(len(data["photos"]), 1)
                self.assertFalse(bool(data.get("sync")))
                self.assertFalse(list(Path(directory).rglob("*.partial")))
                if lose:
                    self.assertTrue(library.status_value.get("error"))
                    self.assertEqual(peer.counts["checks"], 1)
                else:
                    self.assertFalse(library.status_value.get("error"))
                    self.assertEqual(peer.counts["checks"], 2)
                camera.close()

    def test_catalog_unchanged_detects_replaced_token_and_lost_link(self):
        from .virtual_catalog import VirtualCatalogTransport
        raw = synthetic_jpeg(4096)
        peer = VirtualCatalogTransport({"MYLO_000001.JPG": raw})
        camera = SerialCamera(lambda: peer)
        with tempfile.TemporaryDirectory() as directory:
            library = LibraryImport(Path(directory))
            first = camera.state()
            imported = library.sync(camera, first)
            self.assertNotIn("error", imported)
            self.assertEqual(peer.counts["checks"], 2)

            # A new token for the same card and identical files cannot validate A.
            fresh = camera.state()
            self.assertEqual(first["_catalog"]["card_id"], fresh["_catalog"]["card_id"])
            self.assertNotEqual(first["_catalog"]["token"], fresh["_catalog"]["token"])
            before = peer.counts["checks"]
            # Inject the second catalog between the unchanged preflight and
            # validation. The operation may not silently accept it.
            camera.link.catalog_snapshot = first["_catalog"]
            def replace_then_validate(snapshot):
                camera.link.catalog_snapshot = fresh["_catalog"]
                return SerialCamera.catalog_validate_snapshot(camera, snapshot)
            camera.catalog_validate_snapshot = replace_then_validate
            result = library.sync(camera, first)
            self.assertIn("error", result)
            self.assertEqual(peer.counts["checks"], before + 1)

            result = library.sync(camera, fresh)
            self.assertIn("error", result)
            self.assertEqual(peer.counts["checks"], before + 1)

            camera.catalog_validate_snapshot = SerialCamera.catalog_validate_snapshot.__get__(camera, SerialCamera)
            camera._drop()
            result = library.sync(camera, fresh)
            self.assertIn("error", result)

    def test_catalog_check_counters_are_groups_plus_one(self):
        from .virtual_catalog import VirtualCatalogTransport
        for count, expected in ((1, 2), (2, 3)):
            with self.subTest(groups=count), tempfile.TemporaryDirectory() as directory:
                files = {"MYLO_000001.JPG": synthetic_jpeg(4097)}
                if count == 2:
                    files.update({"MYLO_000001_EDIT_0001.JPG": synthetic_jpeg(5001),
                                  "MYLO_000002.JPG": synthetic_jpeg(4098)})
                peer = VirtualCatalogTransport(files)
                camera = SerialCamera(lambda: peer)
                result = LibraryImport(Path(directory)).sync(camera)
                self.assertNotIn("error", result)
                self.assertEqual(peer.counts["checks"], expected)

    def test_remote_group_members_are_json_stable_on_conflict_replay(self):
        from .virtual_catalog import VirtualCatalogTransport
        original = synthetic_jpeg(4096)
        remote_edit = synthetic_jpeg(4608)
        peer = VirtualCatalogTransport({"MYLO_000001.JPG": original,
                                        "MYLO_000001_EDIT_0001.JPG": remote_edit})
        camera = SerialCamera(lambda: peer)
        with tempfile.TemporaryDirectory() as directory:
            library = LibraryImport(Path(directory))
            first = camera.state()
            self.assertNotIn("error", library.sync(camera, first))
            state = library._read()
            item = state["photos"][0]
            item["last_observed"]["edits"] = [hashlib.sha256(synthetic_jpeg(4800)).hexdigest()]
            library._save(state)
            second = camera.state()
            replay = library.sync(camera, second)
            self.assertNotIn("error", replay)
            self.assertFalse(replay.get("conflicts", False))
            self.assertEqual(item["date"], "2026-12-20")
            self.assertIsInstance(item["last_observed"]["members"][0], list)

    def test_capability_gating_unknown_version_and_corrupt_announcement(self):
        from .virtual_catalog import VirtualCatalogTransport
        raw=synthetic_jpeg(4096)
        for options in ({"unknown_version":2},{"corrupt_catalog":True}):
            transport=VirtualCatalogTransport({"MYLO_000001.JPG":raw}, **options)
            camera=SerialCamera(lambda:transport)
            if options.get("corrupt_catalog"):
                with self.assertRaises(CameraError): camera.state()
            else:
                # Unknown positive versions never unlock experimental requests.
                state=camera.state()
                self.assertFalse(camera.link.catalog_snapshot is not None)
                self.assertFalse(camera.link.catalog_enabled is False)
                self.assertNotIn("_catalog_v1",state)

    def test_fast_catalog_rejects_mutation_at_final_check(self):
        from .virtual_catalog import VirtualCatalogTransport
        raw=synthetic_jpeg(4096)
        transport=VirtualCatalogTransport({"MYLO_000001.JPG":raw}, mutate_at=2)
        camera=SerialCamera(lambda:transport)
        with tempfile.TemporaryDirectory() as directory:
            library=LibraryImport(Path(directory)); result=library.sync(camera)
            self.assertIn("error",result)
            self.assertIsNone(library._read().get("sync",{}).get(transport.card_id))
            self.assertFalse(list(Path(directory).rglob("*.partial")))

    def test_old_client_new_server_and_new_client_old_server(self):
        from .virtual_catalog import VirtualCatalogTransport
        raw=synthetic_jpeg(4096)
        # Old client ignores the catalog object and keeps ordinary state/photo.
        peer=VirtualCatalogTransport({"MYLO_000001.JPG":raw})
        legacy=UsbLink(peer)
        self.assertEqual(len(legacy.state()["photos"]),1)
        self.assertTrue(legacy.catalog_enabled)
        self.assertIsNotNone(legacy.catalog_snapshot)
        # The explicit peer's Y path suppresses extensions for the old server.
        peer=VirtualCatalogTransport({"MYLO_000001.JPG":raw}); peer.legacy=True
        camera=SerialCamera(lambda:peer)
        self.assertEqual(len(camera.state()["photos"]),1)
        self.assertFalse(camera.catalog_v1())

    def test_catalog_recheck_rejects_wrong_token_and_revokes_old_snapshot(self):
        from .virtual_catalog import VirtualCatalogTransport
        peer = VirtualCatalogTransport({"MYLO_000001.JPG": synthetic_jpeg(4096)})
        link = UsbLink(peer)
        old = link.state()
        with self.assertRaises(CameraError):
            link._catalog_request("catalog_check", token="e" * 32)
        # A new initial state invalidates the previously issued token.
        link.state()
        with self.assertRaises(CameraError):
            link._catalog_request("catalog_check", token=old["_catalog"]["token"])

    def test_catalog_group_check_count_and_failure_before_publication(self):
        from .virtual_catalog import VirtualCatalogTransport
        original, edit = synthetic_jpeg(4096), synthetic_jpeg(4608)
        peer = VirtualCatalogTransport({"MYLO_000001.JPG": original,
                                        "MYLO_000001_EDIT_0001.JPG": edit}, fail_check_at=1)
        camera = SerialCamera(lambda: peer)
        with tempfile.TemporaryDirectory() as directory:
            library = LibraryImport(Path(directory))
            result = library.sync(camera)
            self.assertIn("error", result)
            self.assertEqual(peer.counts["checks"], 1)
            self.assertEqual(library._read()["photos"], [])
            self.assertFalse(list(Path(directory).rglob("*.JPG")))
            self.assertFalse(list(Path(directory).rglob("*.partial")))

    def test_catalog_legacy_photo_works_without_catalog_capability(self):
        from .virtual_catalog import VirtualCatalogTransport
        raw = synthetic_jpeg(4096)
        for client_enabled in (False, True):
            for legacy_server in (False, True):
                peer = VirtualCatalogTransport({"MYLO_000001.JPG": raw})
                peer.legacy = legacy_server
                link = UsbLink(peer)
                link.catalog_enabled = client_enabled
                state = link.state()
                if not link.catalog_snapshot:
                    self.assertEqual(link.photo("MYLO_000001.JPG"), raw)
                else:
                    sink = BytesIO()
                    link.catalog_photo("MYLO_000001.JPG", state["photos"][0]["sha256"], sink)
                    self.assertEqual(sink.getvalue(), raw)

    def test_response_strict_version_duplicate_keys_and_sequence_exhaustion(self):
        from .virtual_catalog import VirtualCatalogTransport
        peer = VirtualCatalogTransport({"MYLO_000001.JPG": synthetic_jpeg(4096)})
        link = UsbLink(peer)
        link.state()
        original = peer.write
        def duplicate(request):
            size = original(request)
            seq = HEADER.unpack_from(request)[1]
            response = read_frame(peer.input, seq, 32768).replace(b'"ok":true', b'"ok":false,"ok":true')
            peer.input = BytesIO(pack(seq, response))
            return size
        peer.write = duplicate
        with self.assertRaises(ValueError):
            link.catalog_check()
        peer.write = original
        link.sequence = 0xffffffff
        with self.assertRaises(CameraError):
            link.catalog_check()

    def test_fast_catalog_scale_counters_and_repeat_import(self):
        from .virtual_catalog import VirtualCatalogTransport
        for count in (100,1000,5000):
            with self.subTest(count=count), tempfile.TemporaryDirectory() as directory:
                files={f"MYLO_{i:06d}.JPG":synthetic_jpeg(1024) for i in range(1,count+1)}
                transport=VirtualCatalogTransport(files,page_size=48)
                camera=SerialCamera(lambda:transport)
                library=LibraryImport(Path(directory))
                started=time.perf_counter(); first=library.sync(camera); first_wall=time.perf_counter()-started
                first_counts=dict(transport.counts)
                camera.close()
                transport2=VirtualCatalogTransport(files,page_size=48)
                camera2=SerialCamera(lambda:transport2)
                started=time.perf_counter(); second=library.sync(camera2); repeat_wall=time.perf_counter()-started
                self.assertNotIn("error",first)
                self.assertNotIn("error",second)
                self.assertEqual(first_counts["elements"],count)
                self.assertEqual(first_counts["walks"],1)
                self.assertEqual(transport2.counts["photos"],0)
                self.assertEqual(transport2.counts["checks"],1)
                self.assertEqual(transport2.counts["elements"],count)
                self.assertGreater(first_wall,0); self.assertGreater(repeat_wall,0)

    def test_catalog_page_boundary_keeps_original_and_all_edits_together(self):
        from .virtual_catalog import VirtualCatalogTransport
        files={f"MYLO_{i:06d}.JPG":synthetic_jpeg(4096+i) for i in range(1,48)}
        files["MYLO_000048.JPG"]=synthetic_jpeg(5000)
        files["MYLO_000048_EDIT_0001.JPG"]=synthetic_jpeg(5100)
        files["MYLO_000048_EDIT_0002.JPG"]=synthetic_jpeg(5200)
        transport=VirtualCatalogTransport(files,page_size=48)
        camera=SerialCamera(lambda:transport)
        snapshot=camera.state()
        self.assertEqual(len(snapshot["photos"]),50)
        self.assertEqual({p["name"] for p in snapshot["photos"][-3:]},
                         {"MYLO_000048.JPG","MYLO_000048_EDIT_0001.JPG","MYLO_000048_EDIT_0002.JPG"})
        self.assertEqual(transport.counts["walks"],1)

    def test_fresh_listing_allows_successful_retry_of_same_card_after_disconnect(self):
        content = synthetic_jpeg(4096)
        class Source:
            def __init__(self): self.fail_once = True
            def state(self):
                return dict(source_id="stable-card", photos=[dict(name="MYLO_000001.JPG",
                    size=len(content))])  # current MYL1 may omit SHA
            def photo_to(self, name, sink, **kwargs):
                if self.fail_once:
                    self.fail_once = False
                    sink.write(content[:100])
                    raise ConnectionError("virtual cable removed")
                sink.write(content)
                return len(content)
        with tempfile.TemporaryDirectory() as directory:
            source = Source()
            library = LibraryImport(Path(directory))
            library.sync(source)
            self.assertEqual(library.state()["photos"], [])
            self.assertFalse(list(Path(directory).rglob("*.partial")))
            # sync() obtains a fresh state snapshot before starting this attempt.
            library.sync(source)
            self.assertEqual(library.photo("MYLO_000001.JPG"), content)
            self.assertEqual(len(library.state()["photos"]), 1)

    def test_unknown_myl1_listing_after_error_never_reuses_pending_source_id(self):
        content = synthetic_jpeg(4096)
        class Unidentified:
            def __init__(self): self.fail = True
            def state(self): return dict(photos=[dict(name="MYLO_000001.JPG", size=len(content))])
            def photo_to(self, name, sink, **kwargs):
                if self.fail:
                    sink.write(content[:64])
                    raise ConnectionError("drop")
                sink.write(content)
                return len(content)
        with tempfile.TemporaryDirectory() as directory:
            source = Unidentified()
            library = LibraryImport(Path(directory))
            library.update(source)
            library.worker.join(5)
            self.assertFalse(library.worker.is_alive())
            self.assertIsNotNone(library.status_value["error"])
            self.assertEqual(library.state()["photos"], [])
            self.assertIsNone(library.pending_source_id)
            self.assertFalse(list(Path(directory).rglob("*.partial")))

    def test_unknown_myl1_source_cannot_be_merged_after_previous_import(self):
        content = synthetic_jpeg(4096)
        class Source:
            def state(self): return dict(photos=[dict(name="MYLO_000001.JPG", size=len(content))])
            def photo_to(self, name, sink, **kwargs):
                sink.write(content)
                return len(content)
        with tempfile.TemporaryDirectory() as directory:
            first = LibraryImport(Path(directory))
            first._run_locked(Source())
            self.assertEqual(len(first.state()["photos"]), 1)
            restarted = LibraryImport(Path(directory))
            restarted._run_locked(Source())
            self.assertTrue(restarted.status_value["error"])
            self.assertEqual(len(restarted.state()["photos"]), 1)

    def test_camera_appearing_after_launch_is_found_on_explicit_retry(self):
        from .serial_camera import connect_matching, SERIAL
        seen = []
        descriptor = SimpleNamespace(vid=0x303a, pid=0x1001, serial_number=SERIAL, device="VIRTUAL-CAMERA")
        def factory(**kwargs):
            port = SimpleNamespace(**kwargs, dtr=False, rts=False)
            port.open = lambda: seen.append(port.port)
            return port
        with self.assertRaises(CameraError):
            connect_matching([], factory)
        port = connect_matching([descriptor], factory)
        self.assertEqual(seen, ["VIRTUAL-CAMERA"])
        self.assertTrue(port.dtr)

    def test_different_virtual_device_identity_is_rejected(self):
        from .serial_camera import connect_matching, SERIAL
        other = SimpleNamespace(vid=0x303a, pid=0x1001, serial_number="OTHER-VIRTUAL", device="VIRTUAL-OTHER")
        opened = []
        with self.assertRaises(CameraError):
            connect_matching([other], lambda **kwargs: opened.append(kwargs))
        self.assertFalse(opened)

    def test_serial_camera_streaming_api_verifies_and_retries_one_exact_photo(self):
        from .serial_camera import SerialCamera
        peer = SerialPeer()
        camera = SerialCamera(lambda: peer)
        sink = BytesIO()
        self.assertEqual(camera.photo_to("MYLO_000001.JPG", sink), len(peer.file))
        self.assertEqual(sink.getvalue(), peer.file)
        camera.close()
        bad = SerialPeer("sha")
        camera = SerialCamera(lambda: bad)
        sink = BytesIO()
        with self.assertRaises(CameraError):
            camera.photo_to("MYLO_000001.JPG", sink)
        self.assertTrue(bad.closed)


if __name__ == "__main__":
    unittest.main()
