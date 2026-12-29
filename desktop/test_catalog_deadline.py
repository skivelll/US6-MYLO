"""Deadline regression tests: fake clock, in-memory protocol, no device I/O."""
from io import BytesIO
import json
import threading
import unittest
from unittest.mock import patch

from . import serial_camera
from .serial_camera import SerialCamera
from .test_usb_faults import synthetic_jpeg
from .usb_link import CameraError, CHUNK, HEADER, read_frame
from .virtual_catalog import VirtualCatalogTransport


class Clock:
    def __init__(self):
        self.now = 100.0

    def monotonic(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds

    advance = sleep


class Peer(VirtualCatalogTransport):
    def __init__(self, files):
        super().__init__(files)
        self.ops = []
        self.last_op = None
        self.on_challenge = None
        self.on_photo_end = None

    def write(self, data):
        if data in (b"Y", b"Z"):
            self.last_op = None
            n = super().write(data)
            if self.on_challenge:
                self.on_challenge()
            return n
        seq = HEADER.unpack_from(data)[1]
        self.last_op = json.loads(read_frame(BytesIO(data), seq, 1024))["op"]
        self.ops.append(self.last_op)
        return super().write(data)

    def read(self, count):
        block = super().read(count)
        if self.last_op == "catalog_photo" and block and not self.in_waiting and self.on_photo_end:
            callback, self.on_photo_end = self.on_photo_end, None
            callback()
        return block


class CatalogDeadlineTests(unittest.TestCase):
    def setUp(self):
        self.clock = Clock()
        guard = patch.object(serial_camera, "time", self.clock)
        guard.start()
        self.addCleanup(guard.stop)
        self.raw = synthetic_jpeg(1024)
        self.name = "MYLO_000001.JPG"

    def open_camera(self, files=None):
        peer = Peer(files or {self.name: self.raw})
        calls = []

        def factory():
            calls.append(1)
            return peer

        camera = SerialCamera(factory)
        self.addCleanup(camera.close)
        snapshot = camera.state()
        self.assertEqual(len(calls), 1)
        self.assertTrue(snapshot["_catalog_v1"])
        return camera, peer, snapshot, calls

    def take(self, camera, row, **kwargs):
        sink = BytesIO()
        received = camera.catalog_photo_to(row["name"], row["sha256"], sink, **kwargs)
        data = sink.getvalue()
        self.assertEqual(received, len(data))
        return data

    def assert_dropped(self, camera, peer, calls):
        self.assertIsNone(camera.link)
        self.assertTrue(camera.require_listing)
        self.assertTrue(peer.closed)
        self.assertEqual(len(calls), 1)

    def test_each_image_has_its_own_budget_without_rewalking_catalog(self):
        second = "MYLO_000002.JPG"
        camera, peer, snapshot, calls = self.open_camera({self.name: self.raw, second: self.raw})
        self.assertTrue(camera.catalog_snapshot_current(snapshot))
        token = snapshot["_catalog"]["token"]
        for row in snapshot["photos"]:
            self.clock.advance(601)
            self.assertEqual(self.take(camera, row), self.raw)
        self.assertEqual(peer.counts["photos"], 2)
        self.assertEqual(peer.counts["walks"], 1)
        self.assertEqual(camera.link.catalog_snapshot["token"], token)
        self.assertEqual(len(calls), 1)

    def test_photo_budget_is_bounded_per_image_not_old_state_or_per_chunk(self):
        raw = synthetic_jpeg(CHUNK + 97)
        camera, peer, snapshot, calls = self.open_camera({self.name: raw})
        self.clock.advance(91)
        def after_chunk(received, size):
            if received < size:
                self.clock.advance(100)
        self.assertEqual(self.take(camera, snapshot["photos"][0], progress=after_chunk), raw)
        self.assertEqual(len(calls), 1)

    def test_each_group_validation_refreshes_budget_but_keeps_token(self):
        camera, peer, snapshot, calls = self.open_camera()
        self.clock.advance(91)
        self.assertTrue(camera.catalog_validate_snapshot(snapshot))
        self.clock.advance(91)
        self.assertTrue(camera.catalog_validate_snapshot(snapshot))
        self.assertEqual(peer.counts["checks"], 2)
        self.assertEqual(peer.counts["walks"], 1)
        self.assertEqual(len(calls), 1)

    def test_exact_final_check_has_fresh_budget(self):
        camera, peer, snapshot, calls = self.open_camera()
        self.clock.advance(91)
        self.assertTrue(camera.catalog_check_snapshot(snapshot))
        self.assertEqual(peer.counts["checks"], 1)
        self.assertEqual(len(calls), 1)

    def test_general_check_refreshes_budget_with_or_without_bound_snapshot(self):
        camera, peer, snapshot, calls = self.open_camera()
        self.clock.advance(91)
        self.assertTrue(camera.catalog_check())
        self.assertTrue(camera.catalog_snapshot_current(snapshot))
        self.clock.advance(91)
        self.assertTrue(camera.catalog_check())
        self.assertEqual(peer.counts["checks"], 2)
        self.assertEqual(len(calls), 1)

    def test_renewed_deadline_cannot_resurrect_rejected_token(self):
        camera, peer, snapshot, calls = self.open_camera()
        peer.fail_check_at = 1
        self.clock.advance(91)
        with self.assertRaises(CameraError):
            camera.catalog_check_snapshot(snapshot)
        # An old deadline must not hide whether the server rejected this token.
        self.assertEqual(peer.counts["checks"], 1)
        self.assert_dropped(camera, peer, calls)

    def test_old_operation_never_uses_newer_catalog_token(self):
        camera, peer, first, calls = self.open_camera()
        self.assertTrue(camera.catalog_snapshot_current(first))
        fresh = camera.state()  # same card and generation, new token
        self.assertNotEqual(first["_catalog"]["token"], fresh["_catalog"]["token"])
        with self.assertRaises(CameraError):
            self.take(camera, first["photos"][0])
        self.assertEqual(peer.counts["photos"], 0)
        self.assert_dropped(camera, peer, calls)

    def test_already_cancelled_photo_never_sends_binary_request(self):
        camera, peer, snapshot, calls = self.open_camera()
        cancel = threading.Event()
        cancel.set()
        with self.assertRaises(CameraError):
            self.take(camera, snapshot["photos"][0], cancel=cancel)
        self.assertNotIn("catalog_photo", peer.ops)
        self.assert_dropped(camera, peer, calls)

    def test_cancel_during_ready_never_sends_binary_request(self):
        camera, peer, snapshot, calls = self.open_camera()
        cancel = threading.Event()
        peer.on_challenge = cancel.set
        with self.assertRaises(CameraError):
            self.take(camera, snapshot["photos"][0], cancel=cancel)
        self.assertNotIn("catalog_photo", peer.ops)
        self.assert_dropped(camera, peer, calls)

    def test_cancel_on_last_read_is_not_success(self):
        camera, peer, snapshot, calls = self.open_camera()
        cancel = threading.Event()
        peer.on_photo_end = cancel.set
        with self.assertRaises(CameraError):
            self.take(camera, snapshot["photos"][0], cancel=cancel)
        self.assert_dropped(camera, peer, calls)

    def test_late_last_read_is_not_success(self):
        camera, peer, snapshot, calls = self.open_camera()
        peer.on_photo_end = lambda: self.clock.advance(601)
        with self.assertRaises((CameraError, TimeoutError)):
            self.take(camera, snapshot["photos"][0])
        self.assert_dropped(camera, peer, calls)

    def test_no_extension_after_partial_image_and_no_transparent_reconnect(self):
        raw = synthetic_jpeg(CHUNK + 97)
        camera, peer, snapshot, calls = self.open_camera({self.name: raw})
        def after_chunk(received, size):
            if received < size:
                self.clock.advance(601)
        with self.assertRaises((CameraError, TimeoutError)):
            self.take(camera, snapshot["photos"][0], progress=after_chunk)
        self.assert_dropped(camera, peer, calls)
        with self.assertRaises(CameraError):
            self.take(camera, snapshot["photos"][0])
        self.assertEqual(len(calls), 1)


if __name__ == "__main__":
    unittest.main()
