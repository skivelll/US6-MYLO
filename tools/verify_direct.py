"""Offline cross-check of the actual C++ framer and Python CDC client on Windows.
No serial discovery. The injected peer emulates the commands, not the ESP32.
Run with python tools/verify_direct.py [folder]. No input files are modified.
"""
import hashlib
import io
import json
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

import run
sys.path.insert(0, str(run.ROOT))
from desktop.gallery import Gallery, thumbnail
from desktop.usb_link import CHUNK, HEADER, read_frame
from desktop.serial_camera import SerialCamera, READY
from PIL import Image


class Pipe:
    port = "virtual"
    def __init__(self, exe, gallery):
        self.exe, self.gallery = exe, gallery
        self.reset_input_buffer()

    def reset_input_buffer(self):
        self.reply = io.BytesIO()

    close = reset_input_buffer

    @property
    def in_waiting(self):
        return len(self.reply.getvalue()) - self.reply.tell()

    def read(self, n):
        return self.reply.read(min(113, n))

    def write(self, packet):
        if packet == b"Y":
            self.reply = io.BytesIO(b"old log\n" + READY)
            return 1
        seq = HEADER.unpack_from(packet)[1]
        request = json.loads(read_frame(io.BytesIO(packet), seq, 1024))
        data = b""
        if request["op"] == "state":
            result = self.gallery.state()
            offset = request["offset"]
            rows = result["photos"]
            result["photos"] = rows[offset:offset+5]
            result["next"] = offset+5 if len(rows)>offset+5 else None
        else:
            assert request["op"] == "photo"
            name = request["name"]
            data = self.gallery.photo(name)
            result = dict(version=1, name=name, size=len(data),
                          sha256=hashlib.sha256(data).hexdigest())
        # Side channel to the test executable supplies data for Wire::send.
        frames = [json.dumps(result).encode()]
        frames.extend(data[i:i+CHUNK] for i in range(0, len(data), CHUNK))
        replies = b"".join(struct.pack("<I",len(f))+f for f in frames)
        self.reply = io.BytesIO(subprocess.check_output(
            [self.exe], input=packet+replies+bytes(4), timeout=15))
        return len(packet)


def main():
    path = Path(sys.argv[1]) if len(sys.argv)>1 else None
    exe = run.build("wire_probe", ["tools/wire_probe.cpp"])
    with TemporaryDirectory() as tmp:
        gallery = Gallery(Path(tmp), path)
        camera = SerialCamera(lambda: Pipe(exe, gallery))
        expected = {p["name"]: hashlib.sha256(gallery.photo(p["name"])).digest()
                    for p in gallery.state()["photos"]}
        assert expected
        files = camera.state()["photos"]
        assert set(expected) == {p["name"] for p in files}
        total = 0
        for photo in files:
            name = photo["name"]
            data = camera.photo(name)
            assert hashlib.sha256(data).digest() == expected[name]
            assert camera.photo(name) == data
            with Image.open(io.BytesIO(data)) as original, Image.open(io.BytesIO(thumbnail(data))) as thumb:
                original.load()
                thumb.load()
                assert original.getexif().get(274)==thumb.getexif().get(274)
            assert hashlib.sha256(gallery.photo(name)).digest() == expected[name]
            total += len(data)
        camera.close()
        print("PASS MYL1 virtual CDC", len(files), "files", total, "bytes, thumbnails, SHA256, cache")


if __name__ == "__main__":
    main()
