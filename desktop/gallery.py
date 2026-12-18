"""Local demo transport. Camera folders are indexed read-only; no disk probing."""
from datetime import datetime
import hashlib
from io import BytesIO
import json
import os
import re
import shutil
import struct
import zlib
from threading import Lock

from PIL import Image, ImageDraw

DEFAULTS = dict(filter=0, brightness=80, volume=50, muted=False, date_stamp=False, shakal=0,
                shutter_sound=0, charge_sound=2)
NAME = re.compile(r"MYLO_\d{6}(?:_EDIT_\d{4})?\.JPG", re.ASCII | re.I)
MAX_BYTES = 16 * 1024 * 1024
SLOTS = 4
RECIPE_NAME = re.compile(r"[a-zA-Z0-9а-яА-ЯёЁ _.\-]{1,16}")


class Conflict(ValueError):
    pass


def validate_recipe(recipe):
    if recipe is None:
        return None
    if (not isinstance(recipe, dict) or recipe.keys() != {"version", "name", "base", "p"}
            or type(recipe["version"]) is not int or recipe["version"] != 1
            or type(recipe["base"]) is not int or not 0 <= recipe["base"] <= 5
            or not isinstance(recipe["name"], str)
            or not RECIPE_NAME.fullmatch(recipe["name"]) or recipe["name"].strip() != recipe["name"]
            or not isinstance(recipe["p"], list) or len(recipe["p"]) != 4
            or any(type(x) is not int or not -100 <= x <= 100 for x in recipe["p"])):
        raise ValueError("Неверный формат фильтра камеры")
    return dict(recipe, p=recipe["p"].copy())


def validate_bank(slots):
    if not isinstance(slots, list) or len(slots) != SLOTS:
        raise ValueError("Неверное число слотов фильтров")
    return [validate_recipe(recipe) for recipe in slots]


def check_update(slot, recipe, revision):
    if type(slot) is not int or not 0 <= slot < SLOTS:
        raise ValueError("Нет такого слота")
    if type(revision) is not int or not 0 <= revision <= 0xffffffff:
        raise Conflict("Обновите страницу перед записью фильтра.")
    return validate_recipe(recipe)


def validate(settings, *, custom=False):
    if not isinstance(settings, dict) or settings.keys() != DEFAULTS.keys():
        raise ValueError("Неполные или неизвестные настройки")
    for key, default in DEFAULTS.items():
        if type(settings[key]) is not type(default):
            raise ValueError("Неверный тип настройки")
    for key, low, high in (("filter", 0, 5 + (SLOTS if custom else 0)), ("brightness", 10, 100),
                           ("volume", 0, 100), ("shakal", 0, 3),
                           ("shutter_sound", 0, 7), ("charge_sound", 0, 7)):
        if not low <= settings[key] <= high:
            raise ValueError("Значение вне диапазона")
    return settings.copy()


def with_bank(settings, recipes):
    clean = validate(settings, custom=True)
    index = clean["filter"] - 6
    if index >= 0 and recipes[index] is None:
        raise ValueError("Фильтр ещё не установлен")
    return clean


def _checksum(config):
    body = json.dumps(config, sort_keys=True, separators=(",", ":")).encode("ascii")
    return hashlib.sha256(body).hexdigest()


def _atomic(path, data):
    tmp = path.with_suffix(path.suffix + ".tmp")
    with tmp.open("wb") as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    tmp.replace(path)


def pack_bank(slots, revision):
    raw = bytearray(struct.pack("<4sI", b"MYR1", revision))
    for recipe in validate_bank(slots):
        if recipe is None:
            raw.extend(bytes(38))
        else:
            raw.extend(struct.pack("<33sB4b", recipe["name"].encode("utf8"),
                                   recipe["base"], *recipe["p"]))
    return bytes(raw) + struct.pack("<I", zlib.crc32(raw))


def sample(i):
    # Synthetic color charts in sensor orientation. No personal data in a build.
    palettes = [
        ("#fe987d", "#fff1a2", "#882752", "#351c56", "#202548"),
        ("#7ec9eb", "#fff7c5", "#296b86", "#004e50", "#243747"),
        ("#c4bdf1", "#fff3fd", "#8672c4", "#46327d", "#152156"),
        ("#fff0cc", "#f6ad51", "#aa5d54", "#6d3849", "#311730"),
    ]
    sky, sun, far, near, edge = palettes[i]
    image = Image.new("RGB", (900, 1200), sky)
    pen = ImageDraw.Draw(image)
    x, y = (250, 620, 480, 320)[i], 330 + i * 60
    pen.ellipse((x-178, y-178, x+178, y+178), fill=sun)
    for j, color in enumerate((far, near, edge)):
        top = 410 + j * 189
        ridge = [(k*180, top + ((k*53 + j*27 + i*59) % 7) * 33) for k in range(6)]
        pen.polygon(ridge + [(900,1200),(0,1200)], fill=color)
    for j, color in enumerate((edge, near, far, sky, sun)):
        pen.rectangle((55 + j*45, 1110, 98 + j*45, 1152), fill=color)
    out = BytesIO()
    exif = Image.Exif()
    if i == 2:
        exif[34665] = {36867: "2026:12:14 10:11:12"}
    image.transpose(Image.Transpose.ROTATE_270).save(out, "JPEG", quality=94, exif=exif)
    return out.getvalue()


def thumbnail(data):
    if not data.endswith(b"\xff\xd9"):
        raise ValueError("Файл не дочитан")
    with Image.open(BytesIO(data), formats=["JPEG"]) as image:
        if image.width * image.height > 16_000_000:
            raise ValueError("Снимок слишком большой")
        orientation = image.getexif().get(274)
        image.thumbnail((480, 480))
        out = BytesIO()
        # Retain orientation without leaking unrelated EXIF into previews.
        tags = Image.Exif()
        if orientation in range(1, 9):
            tags[274] = orientation
        image.save(out, "JPEG", quality=88, exif=tags.tobytes() if tags else b"")
        return out.getvalue()


def capture_date(path):
    # A camera edit inherits the capture time, never the edit timestamp.
    original = re.sub(r"_EDIT_\d{4}(?=\.JPG$)", "", path.name, flags=re.I)
    note = path.with_name(original + ".date")
    try:
        if not note.is_symlink() and note.is_file() and note.stat().st_size == 10:
            with note.open("rb") as record:
                raw = record.read(11)
            if re.fullmatch(rb"\d{4}-\d\d-\d\d", raw):
                return datetime.strptime(raw.decode("ascii"), "%Y-%m-%d").date().isoformat()
    except (ValueError, OSError):
        pass
    try:
        with Image.open(path, formats=["JPEG"]) as image:
            tags = image.getexif()
            value = tags.get(36867) or tags.get_ifd(34665).get(36867)
            if value:
                return datetime.strptime(value, "%Y:%m:%d %H:%M:%S").date().isoformat()
    except (ValueError, TypeError, OSError, SyntaxError, Image.DecompressionBombError):
        pass
    return None


def capture_date_bytes(data):
    """Read a capture date from a JPEG fixture without inventing dates."""
    try:
        with Image.open(BytesIO(data), formats=["JPEG"]) as image:
            tags = image.getexif()
            value = tags.get(36867) or tags.get_ifd(34665).get(36867)
            if value:
                return datetime.strptime(value, "%Y:%m:%d %H:%M:%S").date().isoformat()
    except (ValueError, TypeError, OSError, SyntaxError, Image.DecompressionBombError):
        pass
    return None


def oriented(path):
    try:
        with Image.open(path, formats=["JPEG"]) as im:
            return im.getexif().get(274) in range(1, 9)
    except (OSError, ValueError, TypeError, Image.DecompressionBombError):
        return False


class Gallery:
    def __init__(self, data_dir, folder=None, *, local=False):
        self.lock = Lock()
        self.file = data_dir / "demo.json"
        self.folder = folder.resolve() if folder is not None else None
        self.single = bool(self.folder and self.folder.is_file())
        self.version = 1
        self.current = DEFAULTS.copy()
        self.slots = [None] * SLOTS
        self.backup = self.file.with_suffix(".bak")
        self.previous = None
        self.local = local
        for path in (self.file, self.backup):
            try:
                raw = path.read_bytes()
                if len(raw) > 8192:
                    continue
                saved = json.loads(raw)
                if not isinstance(saved, dict):
                    continue
                # Legacy settings had two keys and no recipe data.
                if saved.keys() != {"settings", "revision"}:
                    digest = saved.pop("checksum")
                    if digest != _checksum(saved):
                        continue
                slots = validate_bank(saved.get("recipes", self.slots))
                settings = saved["settings"]
                if isinstance(settings, dict) and settings.keys() == DEFAULTS.keys() - {"shutter_sound", "charge_sound"}:
                    settings = dict(settings, shutter_sound=0, charge_sound=2)
                active = with_bank(settings, slots)
                revision = saved["revision"]
                if type(revision) is not int or not 0 <= revision <= 0xffffffff:
                    continue
            except (OSError, KeyError, ValueError, RecursionError):
                continue
            self.current, self.version, self.slots = active, revision, slots
            self.previous = raw
            break
        self.samples = {} if folder or local else {
            f"MYLO_{i+1:06}.JPG": sample(i) for i in range(4)
        }

    def state(self):
        if self.single:
            p = self.folder
            photos = [dict(name="MYLO_000001.JPG", size=p.stat().st_size, date=capture_date(p),
                           oriented=not NAME.fullmatch(p.name) or oriented(p))]
            free = None
        elif self.folder:
            photos = [dict(name=p.name, size=p.stat().st_size, date=capture_date(p), oriented=oriented(p))
                      for p in sorted(self.folder.iterdir())
                      if NAME.fullmatch(p.name) and not p.is_symlink() and p.is_file()]
            free = shutil.disk_usage(self.folder).free
        else:
            photos = [dict(name=name, size=len(data), date=capture_date_bytes(data))
                      for name, data in self.samples.items()]
            free = None
        with self.lock:
            return dict(version=1, mode="demo", revision=self.version, settings=self.current.copy(),
                        recipes=validate_bank(self.slots), photos=photos, free=free,
                        folder=bool(self.folder), local=self.local, clock_valid=True)

    def _commit(self, settings, slots):
        revision = (self.version+1) & 0xffffffff
        config = dict(revision=revision, settings=settings, recipes=slots)
        raw = json.dumps(dict(config, checksum=_checksum(config)), ensure_ascii=False).encode("utf8")
        if self.previous is not None:
            _atomic(self.backup, self.previous)
        _atomic(self.file, raw)
        self.previous, self.current, self.version, self.slots = raw, settings, revision, slots
        # Derived artifact for the simulator. A failed export must not replay a committed change.
        try:
            _atomic(self.file.with_name("demo-recipes.bin"), pack_bank(slots, revision))
        except OSError:
            pass

    def settings(self, values, revision=None):
        with self.lock:
            clean = with_bank(values, self.slots)
            if revision is not None and revision != self.version:
                raise Conflict("Настройки изменены в другой вкладке. Обновите страницу.")
            self._commit(clean, self.slots)
            return clean.copy()

    def recipe(self, slot, recipe, revision):
        clean = check_update(slot, recipe, revision)
        with self.lock:
            if revision != self.version:
                raise Conflict("Фильтры изменились. Обновите страницу.")
            slots = self.slots.copy()
            slots[slot] = clean
            active = self.current.copy()
            if clean is None and active["filter"] == 6 + slot:
                active["filter"] = 0
            self._commit(active, slots)
            return dict(version=1, recipes=validate_bank(slots), revision=self.version)

    def photo(self, name):
        if not NAME.fullmatch(name):
            raise FileNotFoundError
        if not self.folder:
            if name not in self.samples:
                raise FileNotFoundError
            return self.samples[name]
        if self.single and name != "MYLO_000001.JPG":
            raise FileNotFoundError
        path = self.folder if self.single else self.folder / name
        if path.is_symlink() or not path.is_file() or (not self.single and path.resolve().parent != self.folder):
            raise FileNotFoundError
        size = path.stat().st_size
        if not 0 < size <= MAX_BYTES:
            raise ValueError("Размер файла вне допустимого диапазона")
        with path.open("rb") as source:
            data = source.read(size + 1)
        if len(data) != size:
            raise OSError("Файл изменился во время чтения")
        return data
