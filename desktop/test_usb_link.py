import hashlib
from io import BytesIO
import json
from pathlib import Path
import tempfile
import unittest

from .gallery import Gallery
from .usb_link import CHUNK, UsbLink, pack, read_frame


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
