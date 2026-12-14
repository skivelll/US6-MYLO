"""USB v1 candidate. Operates on injected byte streams only. Never opens a port."""
import hashlib
import json
import struct
import threading
import zlib
from io import BytesIO

from .gallery import MAX_BYTES, NAME, validate

HEADER = struct.Struct("<4sIII")
MAGIC = b"MYL1"
CHUNK = 32768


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
        self.lock = threading.Lock()

    def _request(self, op, **params):
        self.sequence += 1
        request = pack(self.sequence, json.dumps(dict(op=op, **params)).encode())
        if self.stream.write(request) != len(request):
            raise ConnectionError("Запрос передан не полностью")
        response = json.loads(read_frame(self.stream, self.sequence, 1024*1024))
        if not isinstance(response, dict) or response.get("version") != 1 or "error" in response:
            raise ValueError("Камера отклонила запрос")
        return response

    def state(self):
        with self.lock:
            result = self._request("state")
            validate(result["settings"])
            for file in result["photos"]:
                if not NAME.fullmatch(file["name"]) or not 0 < file["size"] <= MAX_BYTES:
                    raise ValueError("Неизвестный файл")
            return dict(result, mode="usb")

    def settings(self, values, revision=None):
        with self.lock:
            return validate(self._request("settings", settings=validate(values), revision=revision)["settings"])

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
            result = self.gallery.state()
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
