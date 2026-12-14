"""Local demo transport. Camera folders are indexed read-only; no disk probing."""
from datetime import datetime
from io import BytesIO
import json
import re
import shutil
from threading import Lock

from PIL import Image, ImageDraw

DEFAULTS = dict(filter=0, brightness=80, volume=50, muted=False, date_stamp=False, shakal=0)
NAME = re.compile(r"MYLO_\d{6}(?:_EDIT_\d{4})?\.JPG", re.ASCII | re.I)
MAX_BYTES = 16 * 1024 * 1024


class Conflict(ValueError):
    pass


def validate(settings):
    if not isinstance(settings, dict) or settings.keys() != DEFAULTS.keys():
        raise ValueError("Неполные или неизвестные настройки")
    for key, default in DEFAULTS.items():
        if type(settings[key]) is not type(default):
            raise ValueError("Неверный тип настройки")
    for key, low, high in (("filter", 0, 5), ("brightness", 10, 100),
                           ("volume", 0, 100), ("shakal", 0, 3)):
        if not low <= settings[key] <= high:
            raise ValueError("Значение вне диапазона")
    return settings.copy()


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
    image.transpose(Image.Transpose.ROTATE_270).save(out, "JPEG", quality=94)
    return out.getvalue()


def thumbnail(data):
    if not data.endswith(b"\xff\xd9"):
        raise ValueError("Файл не дочитан")
    with Image.open(BytesIO(data), formats=["JPEG"]) as image:
        if image.width * image.height > 16_000_000:
            raise ValueError("Снимок слишком большой")
        image.thumbnail((480, 480))
        out = BytesIO()
        image.save(out, "JPEG", quality=88)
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


class Gallery:
    def __init__(self, data_dir, folder=None):
        self.lock = Lock()
        self.file = data_dir / "demo.json"
        self.folder = folder.resolve() if folder is not None else None
        self.version = 1
        self.current = DEFAULTS.copy()
        if self.file.exists():
            saved = json.loads(self.file.read_text(encoding="utf-8"))
            self.current = validate(saved["settings"])
            self.version = int(saved["revision"])
        self.samples = {} if folder else {
            f"MYLO_{i+1:06}.JPG": sample(i) for i in range(4)
        }

    def state(self):
        if self.folder:
            photos = [dict(name=p.name, size=p.stat().st_size, date=capture_date(p))
                      for p in sorted(self.folder.iterdir())
                      if NAME.fullmatch(p.name) and not p.is_symlink() and p.is_file()]
            free = shutil.disk_usage(self.folder).free
        else:
            photos = [dict(name=name, size=len(data), date=None if i == 0 else f"2026-12-0{i}")
                      for i, (name, data) in enumerate(self.samples.items())]
            free = None
        with self.lock:
            return dict(version=1, mode="demo", revision=self.version, settings=self.current,
                        photos=photos, free=free, folder=bool(self.folder), clock_valid=True)

    def settings(self, values, revision=None):
        clean = validate(values)
        with self.lock:
            if revision is not None and revision != self.version:
                raise Conflict("Настройки изменены в другой вкладке. Обновите страницу.")
            tmp = self.file.with_suffix(".tmp")
            tmp.write_text(json.dumps(dict(revision=self.version+1, settings=clean)), encoding="utf-8")
            tmp.replace(self.file)
            self.current = clean
            self.version += 1
            return clean

    def photo(self, name):
        if not NAME.fullmatch(name):
            raise FileNotFoundError
        if not self.folder:
            if name not in self.samples:
                raise FileNotFoundError
            return self.samples[name]
        path = self.folder / name
        if path.is_symlink() or path.resolve().parent != self.folder or not path.is_file():
            raise FileNotFoundError
        size = path.stat().st_size
        if not 0 < size <= MAX_BYTES:
            raise ValueError("Размер файла вне допустимого диапазона")
        with path.open("rb") as source:
            data = source.read(size + 1)
        if len(data) != size:
            raise OSError("Файл изменился во время чтения")
        return data
