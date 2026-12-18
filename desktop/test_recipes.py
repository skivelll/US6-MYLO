"""Offline recipe bank, virtual USB and local file invariants."""
import json
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest
import zlib

from .gallery import Conflict, DEFAULTS, Gallery, check_update, sample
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
