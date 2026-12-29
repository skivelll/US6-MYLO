"""MYL1 binary requests over an injected real or simulated byte stream."""
import hashlib
import json
import struct
import threading
import tempfile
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
    def take(size, phase):
        data = bytearray()
        while len(data) < size:
            try:
                part = stream.read(size-len(data))
            except TimeoutError as exc:
                raise TimeoutError(f'USB seq={sequence} {phase} {len(data)}/{size}') from exc
            if not part:
                raise ConnectionError("Камера отключена или истекло время ожидания")
            data.extend(part)
        return bytes(data)

    magic, seq, size, checksum = HEADER.unpack(take(HEADER.size, 'header'))
    if magic != MAGIC or sequence != seq or not 0 < size <= maximum:
        raise ValueError("Неожиданный ответ камеры")
    data = take(size, 'payload')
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
        # Experimental commands are granted only by the explicitly constructed
        # in-memory catalog peer, never by response fields or a URL.
        from .virtual_catalog import VIRTUAL_CATALOG_GRANT
        self.catalog_enabled = getattr(stream, "catalog_capability", None) is VIRTUAL_CATALOG_GRANT
        self.catalog_snapshot = None

    def _catalog_request(self, op, **params):
        if not self.catalog_enabled:
            raise CameraError("Быстрый каталог недоступен")
        return self._request(op, **params)

    def _catalog_object(self, value, expected=None):
        if not isinstance(value, dict) or set(value) != {"v", "card_id", "mount_id", "generation", "token", "count"}:
            raise ValueError("Повреждено объявление каталога")
        if type(value["v"]) is not int or value["v"] < 1:
            raise ValueError("Неверсия каталога")
        for key, length in (("card_id", 32), ("mount_id", 32), ("token", 32)):
            item = value[key]
            if not isinstance(item, str) or len(item) != length or any(c not in "0123456789abcdef" for c in item) or not any(c != "0" for c in item):
                raise ValueError("Неверная идентичность каталога")
        generation = value["generation"]
        if not isinstance(generation, str) or len(generation) != 16 or any(c not in "0123456789abcdef" for c in generation) or int(generation, 16) == 0:
            raise ValueError("Неверное поколение каталога")
        if type(value["count"]) is not int or not 0 <= value["count"] <= 24576:
            raise ValueError("Неверный размер каталога")
        if expected is not None and value != expected:
            raise CameraError("Снимок каталога изменился")
        return value

    def catalog_photo(self, name, digest, sink, cancel=None, progress=None):
        catalog = self.catalog_snapshot
        if catalog is None:
            raise CameraError("Нет согласованного снимка каталога")
        with self.lock:
            result = self._catalog_request("catalog_photo", token=catalog["token"], name=name, sha256=digest)
            self._catalog_object(result.get("catalog"), catalog)
            if result.get("name") != name or result.get("sha256") != digest:
                raise ValueError("Каталог вернул другую фотографию")
            size = result.get("size")
            if type(size) is not int or not 0 < size <= 16 * 1024 * 1024:
                raise ValueError("Неверный размер фотографии")
            hasher, received = hashlib.sha256(), 0
            sink.seek(0); sink.truncate(0)
            while received < size:
                if cancel is not None and cancel.is_set():
                    raise CameraError("Передача отменена")
                block = read_frame(self.stream, self.sequence, min(CHUNK, size - received))
                if not block or received + len(block) > size:
                    raise ValueError("Неверный размер блока фотографии")
                if sink.write(block) != len(block):
                    raise OSError("Не удалось записать фотографию")
                received += len(block); hasher.update(block)
                if progress is not None: progress(received, size)
            if received != size or hasher.hexdigest() != digest:
                raise ValueError("Повреждена фотография каталога")
            sink.seek(0)
            return size

    def catalog_check(self):
        catalog = self.catalog_snapshot
        if catalog is None: raise CameraError("Нет согласованного снимка каталога")
        with self.lock:
            response = self._catalog_request("catalog_check", token=catalog["token"])
            self._catalog_object(response.get("catalog"), catalog)
            if response.get("ok") is not True: raise CameraError("Каталог изменился")
            return True

    def _request(self, op, **params):
        payload = json.dumps(dict(op=op, **params), ensure_ascii=False, separators=(",", ":")).encode()
        if len(payload)>1024:
            raise ValueError("Слишком длинный запрос")
        if hasattr(self.stream, "ready"):
            self.stream.ready(op)
        if self.sequence >= 0xffffffff:
            # Sequence numbers are never reused on an open MYL1 session.
            try:
                self.stream.port.close()
            except (AttributeError, OSError):
                pass
            self.sequence = 0
            raise CameraError("Сеанс USB завершён перед повтором номера запроса")
        self.sequence += 1
        request = pack(self.sequence, payload)
        if self.stream.write(request) != len(request):
            raise ConnectionError("Запрос передан не полностью")
        response = json.loads(read_frame(self.stream, self.sequence, 32768),
                              object_pairs_hook=self._unique_object)
        if not isinstance(response, dict) or type(response.get("version")) is not int or response.get("version") != 1:
            raise ValueError("Неизвестный протокол")
        if "error" in response:
            error = response["error"]
            if op == "photo" and error == "missing":
                raise FileNotFoundError
            if op.startswith("catalog_") and error in ("catalog_stale", "catalog_expired", "card_changed", "busy"):
                raise CameraError("Снимок каталога больше не действует")
            if op.startswith("catalog_") and error == "invalid":
                raise CameraError("Снимок каталога отозван")
            if error == "conflict":
                raise Conflict("Настройки изменились. Обновите страницу.")
            if error == "missing":
                raise FileNotFoundError
            raise CameraError({"clock_required":"Сначала установите время на камере",
                               "io":"Ошибка чтения или записи на камере",
                               "invalid":"Камера отклонила параметры"}.get(error, "Камера отклонила запрос"))
        return response

    @staticmethod
    def _unique_object(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError("Повторное поле ответа камеры")
            result[key] = value
        return result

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
                    announcement = page.get("catalog")
                    initial_catalog = self._catalog_object(announcement) if (
                        self.catalog_enabled and announcement is not None) else None
                    self.legacy_sounds = legacy_sounds
                    result["legacy_sounds"] = legacy_sounds
                    if self.catalog_enabled and announcement is not None:
                        catalog = initial_catalog
                        if catalog["v"] == 1:
                            self.catalog_snapshot = catalog
                            page["photos"] = self._validate_catalog_rows(page["photos"], catalog)
                            photos.clear()
                            photos.extend(page["photos"])
                            expected = catalog
                            offset = page.get("next")
                            while offset is not None:
                                part = self._catalog_request("catalog_page", token=catalog["token"], offset=offset)
                                self._catalog_object(part.get("catalog"), expected)
                                if part.get("offset") != offset or not isinstance(part.get("photos"), list):
                                    raise ValueError("Нарушена последовательность страниц")
                                rows = self._validate_catalog_rows(part["photos"], catalog)
                                if len(rows) > 48 or not rows:
                                    raise ValueError("Неверный размер страницы")
                                photos.extend(rows)
                                nxt = part.get("next")
                                if nxt is not None and (type(nxt) is not int or nxt != offset + len(rows) or nxt >= catalog["count"]):
                                    raise ValueError("Неверный курсор каталога")
                                offset = nxt
                            if len(photos) != catalog["count"]:
                                raise ValueError("Каталог неполон")
                            self._validate_catalog_groups(photos)
                            result["source_id"] = catalog["card_id"]
                            self.catalog_snapshot = catalog
                            return dict(result, photos=photos, mode="usb", next=None,
                                        _catalog_v1=True, _catalog=catalog)
                        self.catalog_snapshot = None
                        # Unknown catalog versions are not negotiated; discard
                        # the extension and perform a strict independent legacy
                        # listing from offset zero.
                        self.sequence = self.sequence
                        return self._legacy_state()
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

    def _legacy_state(self):
        # Called only after a syntactically valid, unsupported positive catalog
        # version; ordinary servers still receive one initial state request.
        photos, seen = [], set()
        offset = 0
        result = None
        for _ in range(512):
            page = self._request("state", offset=offset)
            if offset == 0: result = page
            for file in page.get("photos", []):
                name, size = file["name"], file["size"]
                if not NAME.fullmatch(name) or type(size) is not int or not 0 < size <= MAX_BYTES or name.casefold() in seen:
                    raise ValueError("Неизвестный файл")
                seen.add(name.casefold()); photos.append(file)
            nxt = page.get("next")
            if nxt is None: return dict(result, photos=photos, mode="usb", next=None)
            if type(nxt) is not int or nxt <= offset: raise ValueError("Ошибка курсора")
            offset = nxt
        raise CameraError("Слишком много страниц в галерее")

    @staticmethod
    def _validate_catalog_rows(rows, catalog):
        import datetime, re
        if not isinstance(rows, list) or len(rows) > 48: raise ValueError("Неверная страница каталога")
        seen = set()
        for row in rows:
            if not isinstance(row, dict) or not isinstance(row.get("name"), str): raise ValueError("Неверная запись каталога")
            name, size, digest, date = row.get("name"), row.get("size"), row.get("sha256"), row.get("date")
            if not NAME.fullmatch(name) or name.casefold() in seen: raise ValueError("Дубликат имени каталога")
            seen.add(name.casefold())
            if type(size) is not int or not 0 < size <= 16 * 1024 * 1024: raise ValueError("Неверный размер каталога")
            if not isinstance(digest, str) or not re.fullmatch("[0-9a-f]{64}", digest): raise ValueError("Неверный SHA каталога")
            if date is not None:
                if not isinstance(date, str): raise ValueError("Неверная дата")
                try: datetime.date.fromisoformat(date)
                except ValueError as exc: raise ValueError("Неверная дата") from exc
        return rows

    @staticmethod
    def _validate_catalog_groups(rows):
        import re
        names = {row["name"].casefold() for row in rows}
        for row in rows:
            match = re.fullmatch(r"MYLO_(\d{6})_EDIT_\d{4}\.JPG", row["name"], re.I)
            if match and f"mylo_{match.group(1)}.jpg" not in names:
                raise ValueError("EDIT без оригинала")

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

    def photo(self, name, sink=None, cancel=None, progress=None):
        if not NAME.fullmatch(name):
            raise ValueError("Некорректное имя")
        with self.lock:
            meta = self._request("photo", name=name)
            size = meta["size"]
            digest = meta.get("sha256")
            if (meta["name"] != name or type(size) is not int or not 0 < size <= MAX_BYTES
                    or not isinstance(digest, str) or len(digest) != 64
                    or any(c not in "0123456789abcdef" for c in digest)):
                raise ValueError("Ошибка описания файла")
            owned = sink is None
            output = tempfile.SpooledTemporaryFile(max_size=256 * 1024, mode="w+b") if owned else sink
            hasher = hashlib.sha256()
            received = 0
            try:
                while received < size:
                    if cancel is not None and cancel.is_set():
                        raise CameraError("Передача отменена")
                    block = read_frame(self.stream, self.sequence, min(CHUNK, size-received))
                    if not block or received + len(block) > size:
                        raise ValueError("Неверный размер блока фотографии")
                    if output.write(block) != len(block):
                        raise OSError("Не удалось записать блок во временный файл")
                    hasher.update(block)
                    received += len(block)
                    if progress is not None:
                        progress(received, size)
                if hasher.hexdigest() != digest:
                    raise ValueError("Получена повреждённая фотография")
                output.seek(0)
                if owned:
                    data = output.read()
                    return data
                return size
            finally:
                if owned:
                    output.close()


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
