"""Single-owner, demand-driven MYLO CDC transport. No worker or idle port scanning."""
from collections import OrderedDict
from contextlib import suppress
import threading
import time

from .gallery import Conflict, NAME, check_update, validate
from .usb_link import CameraError, UsbLink


SERIAL = "1051DB40509C"
READY = b"MYLO/2 READY\n"
LEGACY_READY = b"MYLO/1 READY\n"
CACHE_BYTES = 16 * 1024 * 1024


def discover():
    import serial
    from serial.tools.list_ports import comports
    return connect_matching(comports(), serial.Serial)


def connect_matching(ports, constructor):
    matches = [p.device for p in ports if (p.vid, p.pid) == (0x303a, 0x1001)
               and (p.serial_number or "").replace(":", "").upper() == SERIAL]
    if len(matches) != 1:
        raise CameraError("Камера не найдена. Подключите MYLO, откройте «Передать → ПК по USB» и нажмите «Обновить».")
    port = constructor(port=None, baudrate=115200, timeout=.2, write_timeout=2)
    port.dtr = port.rts = False
    port.port = matches[0]
    try:
        port.open()
        port.dtr = True
        return port
    except OSError as exc:
        with suppress(OSError):
            port.close()
        raise CameraError("Порт камеры занят или недоступен. Закройте Serial и обновите страницу.") from exc


class Session:
    def __init__(self, port):
        self.port = port
        self.challenge = None

    def ready(self, op):
        # The old firmware accepts single-letter diagnostics. Only send a
        # binary request immediately after a successful PC-mode challenge.
        self.port.reset_input_buffer()
        attempts = (self.challenge,) if self.challenge else ((b"Z", READY), (b"Y", LEGACY_READY))
        for challenge, greeting in attempts:
            if self.port.write(challenge) != 1:
                raise ConnectionError("USB")
            timeout = .3 if not self.challenge and challenge == b"Z" else 2.5
            until = time.monotonic()+timeout
            buf = bytearray()
            while time.monotonic()<until and len(buf)<8192:
                buf.extend(self.port.read(min(512, max(1, self.port.in_waiting))))
                if buf.endswith(greeting):
                    self.challenge = (challenge, greeting)
                    self.idle = 35 if op == "photo" else 10
                    return
        raise CameraError("На камере выберите «Передать → ПК по USB», затем нажмите «Обновить».")

    def write(self, packet):
        return self.port.write(packet)

    def read(self, count):
        until = min(self.deadline, time.monotonic()+self.idle)
        while time.monotonic()<until:
            block = self.port.read(count)
            if block:
                self.idle = 10
                return block
        raise TimeoutError("USB")


class SerialCamera:
    """Only retry reads. A failed acknowledgement can still mean a successful write."""
    def __init__(self, factory=discover):
        self.factory = factory
        self.lock = threading.Lock()
        self.link = None
        self.cache = OrderedDict()
        self.cache_size = 0

    def _clear(self):
        self.cache.clear()
        self.cache_size = 0

    def _drop(self):
        self._clear()
        if self.link:
            with suppress(OSError):
                self.link.stream.port.close()
            self.link = None

    def close(self):
        with self.lock:
            self._drop()

    def _call(self, method, *args):
        with self.lock:
            readonly = method in ("state", "photo")
            deadline = time.monotonic() + (600 if method == "photo" else 90)
            if method == "state":
                self._clear()
            if method == "photo" and args[0] in self.cache:
                self.cache.move_to_end(args[0])
                return self.cache[args[0]]
            for attempt in range(2):
                try:
                    if self.link is None:
                        self.link = UsbLink(Session(self.factory()))
                    self.link.stream.deadline = deadline
                    result = getattr(self.link, method)(*args)
                    if method == "state":
                        result.update(port=self.link.stream.port.port, can_set_clock=True)
                    if method == "photo" and len(result) <= CACHE_BYTES:
                        # Thumbnails, editor and downloads share verified bytes
                        # from this one listing. Never persist them to disk.
                        while self.cache_size+len(result)>CACHE_BYTES or len(self.cache)>=128:
                            self.cache_size -= len(self.cache.popitem(last=False)[1])
                        self.cache[args[0]] = result
                        self.cache_size += len(result)
                    return result
                except (Conflict, FileNotFoundError):
                    raise
                except CameraError:
                    self._drop()
                    raise
                except (ValueError, KeyError, TypeError, RecursionError, OSError) as exc:
                    self._drop()
                    if not readonly:
                        raise CameraError("Нет подтверждения записи. Обновите страницу и проверьте настройки.") from exc
                    if attempt or time.monotonic() >= deadline:
                        raise CameraError("Ошибка передачи USB. Снова откройте «Передать → ПК по USB» и обновите страницу.") from exc
                    time.sleep(.3)

    def state(self):
        return self._call("state")

    def settings(self, values, revision=None):
        if type(revision) is not int or not 0 <= revision <= 0xffffffff:
            raise Conflict("Обновите страницу перед записью настроек.")
        return self._call("settings", validate(values, custom=True), revision)

    def recipe(self, slot, recipe, revision):
        return self._call("recipe", slot, check_update(slot, recipe, revision), revision)

    def clock(self, unix):
        # Local wall-clock fields encoded as UTC, same as the Wi-Fi client.
        if type(unix) is not int or not 1577836800 <= unix < 2145916800:
            raise ValueError("Дата за пределами 2020–2037")
        return self._call("clock", unix)

    def photo(self, name):
        if not NAME.fullmatch(name):
            raise FileNotFoundError
        return self._call("photo", name)
