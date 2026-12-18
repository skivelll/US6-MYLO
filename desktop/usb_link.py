"""MYL1 binary requests over an injected real or simulated byte stream."""
import hashlib
import json
import struct
import threading
import zlib
from io import BytesIO

from .gallery import MAX_BYTES, NAME, SLOTS, Conflict, check_update, validate_bank, with_bank

HEADER = struct.Struct("<4sIII")
MAGIC = b"MYL1"
CHUNK = 8192


class CameraError(Exception):
    """A user-facing USB error. Does not contain raw device input."""


def pack(sequence, data):
    return HEADER.pack(MAGIC, sequence, len(data), zlib.crc32(data)) + data


def read_frame(stream, sequence, maximum):
    def take(size):
        data = bytearray()
        while len(data) < size:
            part = stream.read(size-len(data))
            if not part:
                raise ConnectionError("Камера отключена или истекло время ожидания")
            data.extend(part)
        return bytes(data)

    magic, seq, size, checksum = HEADER.unpack(take(HEADER.size))
    if magic != MAGIC or sequence != seq or not 0 < size <= maximum:
        raise ValueError("Неожиданный ответ камеры")
    data = take(size)
    if zlib.crc32(data) != checksum:
        raise ValueError("Ошибка контрольной суммы")
    return data


class UsbLink:
    """Use a dedicated session with finite I/O timeouts, never the diagnostic console."""
    def __init__(self, stream):
        self.stream = stream
        self.sequence = 0
        self.slots = [None] * SLOTS
        self.lock = threading.Lock()
        self.legacy_sounds = False

    def _request(self, op, **params):
        payload = json.dumps(dict(op=op, **params), ensure_ascii=False, separators=(",", ":")).encode()
        if len(payload)>1024:
            raise ValueError("Слишком длинный запрос")
        if hasattr(self.stream, "ready"):
            self.stream.ready(op)
        self.sequence = self.sequence % 0xffffffff + 1
        request = pack(self.sequence, payload)
        if self.stream.write(request) != len(request):
            raise ConnectionError("Запрос передан не полностью")
        response = json.loads(read_frame(self.stream, self.sequence, 32768))
        if not isinstance(response, dict) or response.get("version") != 1:
            raise ValueError("Неизвестный протокол")
        if "error" in response:
            error = response["error"]
            if error == "conflict":
                raise Conflict("Настройки изменились. Обновите страницу.")
            if error == "missing":
                raise FileNotFoundError
            raise CameraError({"clock_required":"Сначала установите время на камере",
                               "io":"Ошибка чтения или записи на камере",
                               "invalid":"Камера отклонила параметры"}.get(error, "Камера отклонила запрос"))
        return response

    def state(self):
        with self.lock:
            photos, seen = [], set()
            offset = 0
            for _ in range(512):
                page = self._request("state", offset=offset)
                legacy_keys = {"filter", "brightness", "volume", "muted", "date_stamp", "shakal"}
                legacy_sounds = isinstance(page.get("settings"), dict) and page["settings"].keys() == legacy_keys
                if legacy_sounds:
                    page["settings"] = dict(page["settings"], shutter_sound=0, charge_sound=2)
                slots = validate_bank(page.get("recipes", [None] * SLOTS))
                with_bank(page["settings"], slots)
                if type(page["revision"]) is not int or not 0 <= page["revision"] <= 0xffffffff:
                    raise ValueError("Неверная ревизия")
                if offset == 0:
                    result = page
                    self.legacy_sounds = legacy_sounds
                    result["legacy_sounds"] = legacy_sounds
                elif page["revision"] != result["revision"] or page.get("recipes") != result.get("recipes"):
                    raise Conflict("Камера изменила настройки. Обновите список.")
                for file in page["photos"]:
                    name, size = file["name"], file["size"]
                    if (not NAME.fullmatch(name) or type(size) is not int
                            or not 0 < size <= MAX_BYTES or name in seen):
                        raise ValueError("Неизвестный файл")
                    seen.add(name)
                    photos.append(file)
                nxt = page.get("next")
                if nxt is None:
                    self.slots = slots
                    return dict(result, photos=photos, mode="usb", next=None)
                if type(nxt) is not int or not offset < nxt <= 0xffffffff:
                    raise ValueError("Ошибка курсора")
                offset = nxt
            raise CameraError("Слишком много страниц в галерее")

    def clock(self, unix):
        with self.lock:
            if self._request("clock", unix=unix).get("clock_valid") is not True:
                raise CameraError("Камера не подтвердила установку времени")
            return {"ok":True, "clock_valid":True}

    def settings(self, values, revision=None):
        with self.lock:
            clean = with_bank(values, self.slots)
            if self.legacy_sounds:
                if clean["shutter_sound"] != 0 or clean["charge_sound"] != 2:
                    raise CameraError("Обновите прошивку камеры для выбора звуков")
                clean = {key: value for key, value in clean.items() if key not in ("shutter_sound", "charge_sound")}
            saved = self._request("settings", settings=clean, revision=revision)["settings"]
            if self.legacy_sounds:
                saved = dict(saved, shutter_sound=0, charge_sound=2)
            return with_bank(saved, self.slots)

    def recipe(self, slot, recipe, revision):
        clean = check_update(slot, recipe, revision)
        with self.lock:
            result = self._request("recipe", slot=slot, recipe=clean, revision=revision)
            slots = validate_bank(result["recipes"])
            if (slots[slot] != clean or type(result["revision"]) is not int
                    or not 0 <= result["revision"] <= 0xffffffff):
                raise ValueError("Камера не подтвердила фильтр")
            self.slots = slots
            return result

    def photo(self, name):
        if not NAME.fullmatch(name):
            raise ValueError("Некорректное имя")
        with self.lock:
            meta = self._request("photo", name=name)
            size = meta["size"]
            if meta["name"] != name or type(size) is not int or not 0 < size <= MAX_BYTES:
                raise ValueError("Ошибка описания файла")
            data = bytearray()
            while len(data) < size:
                data.extend(read_frame(self.stream, self.sequence, min(CHUNK, size-len(data))))
            if hashlib.sha256(data).hexdigest() != meta["sha256"]:
                raise ValueError("Получена повреждённая фотография")
            return bytes(data)


class SimulatedCamera:
    """One request in flight. No system devices, plug-in drivers or port scans."""
    def __init__(self, gallery):
        self.gallery = gallery
        self.sequence = 0

    def read(self, count):
        return self.response.read(min(count, 512))

    def write(self, packet):
        self.sequence += 1
        command = json.loads(read_frame(BytesIO(packet), self.sequence, 8192))
        photo = b""
        if command["op"] == "state":
            start = command.get("offset", 0)
            if not start:
                self.snapshot = self.gallery.state()
            end = start + 128
            photos = self.snapshot["photos"]
            result = dict(self.snapshot, photos=photos[start:end], next=end if end < len(photos) else None)
        elif command["op"] == "recipe":
            result = self.gallery.recipe(command["slot"], command["recipe"], command["revision"])
        elif command["op"] == "settings":
            values = self.gallery.settings(command["settings"], command["revision"])
            result = dict(settings=values)
        elif command["op"] == "photo":
            name = command["name"]
            photo = self.gallery.photo(name)
            result = dict(name=name, size=len(photo), sha256=hashlib.sha256(photo).hexdigest())
        else:
            result = dict(error="unknown command")
        self.response = BytesIO()
        self.response.write(pack(self.sequence, json.dumps(dict(result, version=1)).encode()))
        for offset in range(0, len(photo), CHUNK):
            self.response.write(pack(self.sequence, photo[offset:offset+CHUNK]))
        self.response.seek(0)
        return len(packet)


class SimulatedUsb(UsbLink):
    def __init__(self, gallery):
        super().__init__(SimulatedCamera(gallery))

    def state(self):
        return dict(super().state(), mode="demo", simulated_usb=True)
