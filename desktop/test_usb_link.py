import hashlib
from io import BytesIO
import json
from pathlib import Path
import tempfile
import unittest

from .gallery import Gallery
from .usb_link import CHUNK, CameraError, UsbLink, pack, read_frame


class Loopback:
    def __init__(self, camera):
        self.camera, self.sequence, self.failure = camera, 0, None

    def read(self, size):
        return self.reply.read(min(size, 113))

    def write(self, data):
        self.sequence += 1
        request = json.loads(read_frame(BytesIO(data), self.sequence, 8192))
        op = request["op"]
        extra = b""
        if op == "state":
            result = self.camera.state()
        elif op == "settings":
            result = dict(settings=self.camera.settings(request["settings"]))
        else:
            name = request["name"]
            body = self.camera.photo(name)
            result = dict(name=name, size=len(body), sha256=hashlib.sha256(body).hexdigest())
            for offset in range(0, len(body), CHUNK):
                extra += pack(self.sequence, body[offset:offset+CHUNK])
        packet = pack(self.sequence, json.dumps(dict(result, version=1)).encode()) + extra
        if self.failure == "disconnect":
            packet = packet[:-10]
        elif self.failure == "crc":
            packet = packet[:-1] + bytes([packet[-1] ^ 1])
        elif self.failure == "serial":
            packet = b"LOG\n" + packet
        self.reply = BytesIO(packet)
        return len(data)


class TestAdapter(unittest.TestCase):
    def test_old_firmware_state_and_settings_remain_usable(self):
        class OldFirmware(Gallery):
            def state(self):
                state = super().state()
                state["settings"] = {key: value for key, value in state["settings"].items()
                                     if key not in ("shutter_sound", "charge_sound")}
                return state

            def settings(self, values, revision=None):
                self.old_settings = values.copy()
                return super().settings(dict(values, shutter_sound=0, charge_sound=2), revision)

        with tempfile.TemporaryDirectory() as directory:
            camera = OldFirmware(Path(directory))
            peer = Loopback(camera)
            link = UsbLink(peer)
            state = link.state()
            self.assertEqual((state["settings"]["shutter_sound"], state["settings"]["charge_sound"]), (0, 2))
            self.assertTrue(state["legacy_sounds"])
            link.settings(dict(state["settings"], volume=33))
            self.assertNotIn("shutter_sound", camera.old_settings)
            with self.assertRaises(CameraError):
                link.settings(dict(state["settings"], charge_sound=5))

    def test_transport(self):
        with tempfile.TemporaryDirectory() as directory:
            cam = Gallery(Path(directory))
            peer = Loopback(cam)
            link = UsbLink(peer)
            state = link.state()
            self.assertEqual(state["mode"], "usb")
            link.settings(dict(state["settings"], filter=5))
            self.assertEqual(link.state()["settings"]["filter"], 5)
            with self.assertRaises(ValueError):
                link.settings(dict(state["settings"], filter=6))
            with self.assertRaises(ValueError):
                link.photo("../sample.jpg")
            name = state["photos"][0]["name"]
            self.assertEqual(link.photo(name), cam.photo(name))
            for fault in ["crc", "serial", "disconnect"]:
                peer.failure = fault
                with self.assertRaises((ValueError, ConnectionError)):
                    link.photo(name)
