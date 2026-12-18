"""End-to-end MYL1 simulation with fragmented CDC, no hardware discovery."""
import hashlib
from io import BytesIO
import json
from types import SimpleNamespace as NS
import unittest
from unittest.mock import patch

from .gallery import DEFAULTS, Conflict, sample
from .serial_camera import SerialCamera, connect_matching, SERIAL, READY
from .usb_link import CHUNK, HEADER, CameraError, pack, read_frame


class Peer:
    def __init__(self, fault=None, legacy=False):
        self.port, self.fault, self.closed = "COM50", fault, False
        self.legacy = legacy
        self.calls = []
        self.file = sample(2)
        self.reset_input_buffer()

    def reset_input_buffer(self):
        self.buf = BytesIO()

    @property
    def in_waiting(self):
        return len(self.buf.getvalue())-self.buf.tell()

    def read(self, count):
        return self.buf.read(min(count, 97))

    def close(self):
        self.closed = True

    def write(self, data):
        if data in (b"Y",b"Z"):
            hello = (b"" if self.legacy and data == b"Z" else
                     b"MYLO/1 READY\n" if data == b"Y" else READY)
            self.buf = BytesIO(b"stale log\n"+(b"" if self.fault=="legacy" else hello))
            return 1
        seq = HEADER.unpack_from(data)[1]
        req = json.loads(read_frame(BytesIO(data), seq, 1024))
        self.calls.append(req)
        extra = b""
        if self.fault == "lost":
            raise TimeoutError
        if self.fault == "conflict":
            result = dict(error="conflict")
        elif req["op"]=="state":
            i = req["offset"]
            settings = {key:value for key,value in DEFAULTS.items()
                        if not self.legacy or key not in ("shutter_sound", "charge_sound")}
            result = dict(settings=settings, revision=7, clock_valid=False,
                          photos=[dict(name=f"MYLO_{i+1:06}.JPG", size=len(self.file))],
                          next=0 if self.fault=="cursor" else 1 if i==0 else None)
        elif req["op"]=="photo":
            sha = hashlib.sha256(self.file).hexdigest()
            result = dict(name=req["name"],size=len(self.file),sha256="0"*64 if self.fault=="sha" else sha)
            extra = b"".join(pack(seq,self.file[i:i+CHUNK]) for i in range(0,len(self.file),CHUNK))
        elif req["op"]=="clock":
            result = dict(clock_valid=True)
        elif req["op"]=="recipe":
            self.packet = data[HEADER.size:]
            bank = [None]*4
            if self.fault != "wrong":
                bank[req["slot"]] = req["recipe"]
            result = dict(revision=8, recipes=bank)
        else:
            result = dict(settings=req["settings"])
            if self.legacy:
                result["settings"].pop("shutter_sound", None)
                result["settings"].pop("charge_sound", None)
        self.buf=BytesIO(pack(seq,json.dumps(dict(result,version=1)).encode())+extra)
        return len(data)


class CameraTests(unittest.TestCase):
    def test_new_desktop_accepts_legacy_handshake(self):
        peer=Peer(legacy=True)
        cam=SerialCamera(lambda:peer)
        state=cam.state()
        self.assertTrue(state["legacy_sounds"])
        changed = dict(DEFAULTS, volume=35)
        self.assertEqual(cam.settings(changed,7), changed)
        self.assertNotIn("charge_sound", peer.calls[-1]["settings"])
        with self.assertRaises(CameraError):
            cam.settings(dict(DEFAULTS, charge_sound=4),7)

    def test_no_port_without_exact_id(self):
        opened = []
        wanted = NS(vid=0x303a,pid=0x1001,serial_number=SERIAL,device="COM50")
        other = NS(vid=0x303a,pid=0x1001,serial_number="OTHER",device="COM5")
        def ctor(**params):
            obj = NS(**params)
            obj.open = lambda: opened.append((obj.port, obj.dtr, obj.rts))
            return obj
        for devices in [[],[other],[wanted,wanted]]:
            with self.assertRaises(CameraError):
                connect_matching(devices,ctor)
        port = connect_matching([other,wanted],ctor)
        self.assertEqual(opened,[("COM50",False,False)])
        self.assertTrue(port.dtr)
        self.assertFalse(port.rts)

    def test_pages_and_clock(self):
        peer=Peer()
        cam=SerialCamera(lambda:peer)
        self.assertEqual(len(cam.state()["photos"]),2)
        self.assertEqual(cam.settings(DEFAULTS,7),DEFAULTS)
        self.assertTrue(cam.clock(1780000000)["clock_valid"])
        self.assertEqual(cam.photo("MYLO_000001.JPG"),peer.file)
        self.assertEqual(peer.calls[1]["offset"],1)
        self.assertEqual(peer.calls[2]["revision"],7)
        with self.assertRaises(ValueError):cam.clock(42)
        with self.assertRaises(Conflict):cam.settings(DEFAULTS)
        cam.close()
        self.assertTrue(peer.closed)

    def test_fail_closed_and_never_replay_writes(self):
        peer=Peer("legacy")
        with patch("desktop.serial_camera.time.monotonic", side_effect=[0,0,3,4,4,7]):
            with self.assertRaises(CameraError):
                SerialCamera(lambda:peer).state()
        self.assertEqual(peer.calls,[])
        for failure,error in [("lost",CameraError),("conflict",Conflict)]:
            peer=Peer(failure)
            with self.assertRaises(error):
                SerialCamera(lambda:peer).settings(DEFAULTS,7)
            self.assertEqual(len(peer.calls),1)

    @patch("desktop.serial_camera.time.sleep")
    def test_reconnect_reads_and_validate_sha(self,_):
        first,second=Peer("lost"),Peer()
        cam=SerialCamera(iter([first,second]).__next__)
        self.assertEqual(cam.state()["port"],"COM50")
        self.assertTrue(first.closed)
        with self.assertRaises(CameraError):
            SerialCamera(lambda:Peer("sha")).photo("MYLO_000001.JPG")
        with self.assertRaises(CameraError):
            SerialCamera(lambda:Peer("cursor")).state()

    def test_recipes_cdc(self):
        recipe = dict(version=1, name="Клён", base=2, p=[-100,25,57,100])
        peer = Peer()
        camera = SerialCamera(lambda:peer)
        self.assertNotIn("recipes", camera.state())  # Legacy firmware response.
        self.assertEqual(camera.recipe(3, recipe, 7)["recipes"][3], recipe)
        self.assertIn("Клён".encode(), peer.packet)
        self.assertEqual(camera.settings(dict(DEFAULTS, filter=9), 8)["filter"], 9)
        for failure, error in [("lost", CameraError), ("conflict", Conflict), ("wrong", CameraError)]:
            peer = Peer(failure)
            with self.assertRaises(error):
                SerialCamera(lambda:peer).recipe(3, recipe, 7)
            self.assertEqual(len(peer.calls),1)

    def test_verified_cache(self):
        peer = Peer()
        cam = SerialCamera(lambda:peer)
        a, b = "MYLO_000001.JPG", "MYLO_000002.JPG"
        with patch("desktop.serial_camera.CACHE_BYTES", len(peer.file)):
            self.assertEqual(cam.photo(a), cam.photo(a))
            self.assertEqual(len(peer.calls), 1)
            cam.photo(b)
            self.assertEqual(list(cam.cache), [b])
            cam.state()
            self.assertFalse(cam.cache)
            cam.photo(a)
            cam.close()
            self.assertFalse(cam.cache)
