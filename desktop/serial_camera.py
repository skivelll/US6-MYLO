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
        self.cancel_event = None
        self.closed = False

    def close(self):
        if self.closed:
            return
        self.closed = True
        self.challenge = None
        # A Windows handle close alone is not an explicit line-state change.
        # RTS stays low, as configured by connect_matching.
        try:
            if getattr(self.port, 'dtr', False) and not getattr(self.port, 'rts', False):
                self.port.dtr = False
        except OSError:
            pass
        finally:
            with suppress(OSError, AttributeError):
                self.port.close()

    def ready(self, op):
        if self.closed:
            raise CameraError('USB-сеанс завершён. Заново получите каталог.')
        try:
            self._challenge(op)
        except (CameraError, OSError):
            self.close()
            raise

    def _challenge(self, op):
        # The old firmware accepts single-letter diagnostics. Only send a
        # binary request immediately after a successful PC-mode challenge.
        self.port.reset_input_buffer()
        # HW01 disarms after every request. Cache the dialect, not permission
        # to transmit. Never fall back to another dialect on an open session.
        attempts = (self.challenge,) if self.challenge else ((b"Z", READY), (b"Y", LEGACY_READY))
        for challenge, greeting in attempts:
            if self.port.write(challenge) != 1:
                raise ConnectionError("USB")
            timeout = .3 if not self.challenge and challenge == b"Z" else 2.5
            until = min(self.deadline, time.monotonic()+timeout)
            buf = bytearray()
            while time.monotonic()<until and len(buf)<8192:
                if self.cancel_event is not None and self.cancel_event.is_set():
                    raise CameraError("Передача отменена")
                buf.extend(self.port.read(min(512, max(1, self.port.in_waiting))))
                if buf.endswith(greeting) and time.monotonic() < until:
                    self.challenge = (challenge, greeting)
                    self.idle = 35 if op == "photo" else 10
                    return
        raise CameraError("На камере выберите «Передать → ПК по USB», затем нажмите «Обновить».")

    def write(self, packet):
        if self.closed:
            raise ConnectionError('USB')
        try:
            sent = self.port.write(packet)
            if sent != len(packet):
                raise ConnectionError('USB: неполный запрос')
            return sent
        except OSError:
            self.close()
            raise

    def read(self, count):
        if self.closed:
            raise ConnectionError('USB')
        try:
            return self._read(count)
        except (CameraError, OSError):
            self.close()
            raise

    def _read(self, count):
        until = min(self.deadline, time.monotonic()+self.idle)
        while time.monotonic()<until:
            if self.cancel_event is not None and self.cancel_event.is_set():
                raise CameraError("Передача отменена")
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
        self.session_generation = 0
        self.require_listing = False
        self.cache = OrderedDict()
        self.cache_size = 0
        self.cancelled = threading.Event()
        self.closed = False

    def _clear(self):
        self.cache.clear()
        self.cache_size = 0

    def _drop(self):
        self._clear()
        self.require_listing = True
        if self.link:
            self.link.stream.close()
            self.link = None

    def close(self):
        self.cancelled.set()
        with self.lock:
            self.closed = True
            self._drop()

    def _call(self, method, *args):
        with self.lock:
            if self.closed:
                raise CameraError("USB-сеанс закрыт")
            if method == "photo":
                if self.require_listing:
                    raise CameraError('После разрыва USB заново получите каталог.')
                self.cancelled.clear()
            readonly = method in ("state", "photo")
            deadline = time.monotonic() + (600 if method == "photo" else 90)
            if method == "state":
                self._clear()
            if method == "photo" and args[0] in self.cache:
                self.cache.move_to_end(args[0])
                return self.cache[args[0]]
            # A reconnect has no card identity in the current MYL1 listing.
            # Never transparently retry a file: the same name/size on another
            # card could otherwise be committed under the old listing.
            for attempt in range(2):
                try:
                    if self.link is None:
                        session = Session(self.factory())
                        session.cancel_event = self.cancelled if method == "photo" else None
                        self.link = UsbLink(session)
                        if getattr(session.port, "catalog_capability", None) is not None:
                            self.link.catalog_enabled = self.link.catalog_enabled or self._explicit_virtual_catalog(session.port)
                        self.session_generation += 1
                    self.link.stream.deadline = deadline
                    self.link.stream.cancel_event = self.cancelled if method == "photo" else None
                    if method == "photo":
                        result = self.link.photo(*args, cancel=self.cancelled)
                    else:
                        result = getattr(self.link, method)(*args)
                    if method == "state":
                        port = getattr(self.link.stream, "port", None)
                        result.update(port=getattr(port, "port", "virtual"), can_set_clock=True)
                        if result.get("_catalog_v1"):
                            result["source_id"] = result["_catalog"]["card_id"]
                            result.pop("catalog", None)
                            result["_catalog_session_generation"] = self.session_generation
                        elif self.link.catalog_snapshot is not None:
                            result["source_id"] = self.link.catalog_snapshot["card_id"]
                            result["_catalog_v1"] = True
                            result["_catalog"] = self.link.catalog_snapshot
                            result.pop("catalog", None)
                            result["_catalog_session_generation"] = self.session_generation
                    if method == 'state':
                        self.require_listing = False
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
                    if method == "photo" or attempt or time.monotonic() >= deadline:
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

    def photo_to(self, name, sink, cancel=None, progress=None):
        """Read and verify one photo into a caller-owned seekable staging file."""
        if not NAME.fullmatch(name):
            raise FileNotFoundError
        with self.lock:
            if self.closed:
                raise CameraError("USB-сеанс закрыт")
            if self.require_listing:
                raise CameraError('После разрыва USB заново получите каталог.')
            self.cancelled.clear()
            deadline = time.monotonic() + 600
            # MYL1 has no stable card ID. A file read must not transparently
            # reconnect and continue against a possibly different medium.
            for attempt in range(1):
                try:
                    if self.link is None:
                        session = Session(self.factory())
                        session.cancel_event = self.cancelled
                        self.link = UsbLink(session)
                        self.session_generation += 1
                    self.link.stream.deadline = deadline
                    sink.seek(0)
                    sink.truncate(0)
                    def is_cancelled():
                        return self.cancelled.is_set() or (cancel is not None and cancel.is_set())
                    if self.link is None:
                        raise CameraError("Нет соединения с камерой")
                    class Cancellation:
                        def is_set(self):
                            return is_cancelled()
                    self.link.stream.cancel_event = Cancellation()
                    if self.link.catalog_enabled and self.link.catalog_snapshot is not None:
                        raise CameraError("Нельзя читать файл вне согласованного быстрого каталога")
                    size = self.link.photo(name, sink=sink, cancel=Cancellation(), progress=progress)
                    return size
                except (Conflict, FileNotFoundError, CameraError):
                    self._drop()
                    raise
                except (ValueError, KeyError, TypeError, RecursionError, OSError, TimeoutError, ConnectionError) as exc:
                    self._drop()
                    if self.cancelled.is_set() or (cancel is not None and cancel.is_set()):
                        raise CameraError("Передача отменена") from exc
                    raise CameraError("Связь с камерой потеряна. Обновите список и начните импорт заново.") from exc
                finally:
                    if self.link is not None:
                        self.link.stream.cancel_event = None

    def catalog_photo_to(self, name, digest, sink, cancel=None, progress=None):
        with self.lock:
            if self.closed or self.link is None or not self.link.catalog_enabled or not isinstance(self.link.catalog_snapshot, dict):
                raise CameraError("Быстрый каталог недоступен в этом USB-сеансе")
            if getattr(self.link.stream, "closed", False) or getattr(getattr(self.link.stream, "port", None), "closed", False):
                raise CameraError("USB-сеанс каталога завершился")
            if self.session_generation < 1: raise CameraError("USB-сеанс изменился")
            try:
                expected = getattr(self, "_catalog_operation_snapshot", None)
                if expected is not None and expected.get("_catalog_session_generation") != self.session_generation:
                    raise CameraError("Снимок каталога или поколение сеанса изменилось")
                catalog = expected.get("_catalog") if expected else self.link.catalog_snapshot
                if self.link.catalog_snapshot is not None and self.link.catalog_snapshot != catalog:
                    # A newer snapshot may be used only when the old token is
                    # still explicitly active for the same card/mount. The
                    # read itself is then bound to the old token, never by
                    # replacing the current declaration.
                    if not self._catalog_snapshot_matches_token_locked(expected):
                        raise CameraError("Снимок каталога был отозван новым обходом")
                return self.link.catalog_photo(name, digest, sink, cancel or self.cancelled, progress)
            except Exception:
                self._drop()
                raise

    @staticmethod
    def _explicit_virtual_catalog(port):
        from .virtual_catalog import VIRTUAL_CATALOG_GRANT
        return getattr(port, "catalog_capability", None) is VIRTUAL_CATALOG_GRANT

    def catalog_snapshot_matches(self, snapshot):
        with self.lock:
            return self._catalog_snapshot_matches_token_locked(snapshot, require_current=True)

    def catalog_fast_enabled(self):
        return bool(self.link is not None and self.link.catalog_enabled and self.link.catalog_snapshot is not None)

    def catalog_v1(self):
        return bool(self.link is not None and self.link.catalog_enabled and self.link.catalog_snapshot is not None)

    def catalog_check(self):
        with self.lock:
            if self.closed or self.link is None or not self.link.catalog_enabled or self.link.catalog_snapshot is None:
                raise CameraError("Быстрый каталог недоступен в этом USB-сеансе")
            expected = getattr(self, "_catalog_operation_snapshot", None)
            try:
                if expected is not None:
                    if not self._catalog_snapshot_matches_token_locked(expected, require_current=True):
                        raise CameraError("Каталог или USB-сеанс изменился")
                    response = self.link._catalog_request("catalog_check", token=expected["_catalog"]["token"])
                    self.link._catalog_object(response.get("catalog"), expected["_catalog"])
                    if response.get("ok") is not True:
                        raise CameraError("Каталог изменился")
                    return True
                return self.link.catalog_check()
            except Exception:
                self._drop()
                raise

    def catalog_validate_snapshot(self, snapshot):
        with self.lock:
            if not self._catalog_snapshot_matches_token_locked(snapshot, require_current=True):
                raise CameraError("Каталог или USB-сеанс изменился")
            try:
                if self.closed or getattr(self.link.stream, "closed", False) or getattr(getattr(self.link.stream, "port", None), "closed", False):
                    raise CameraError("USB-сеанс каталога завершился")
                self._catalog_operation_snapshot = snapshot
                self.link._catalog_object(snapshot["_catalog"])
                if snapshot["_catalog"]["card_id"] != self.link.catalog_snapshot["card_id"]:
                    raise CameraError("Подключена другая карта")
                response = self.link._catalog_request("catalog_check", token=snapshot["_catalog"]["token"])
                self.link._catalog_object(response.get("catalog"), snapshot["_catalog"])
                if response.get("ok") is not True:
                    raise CameraError("Каталог изменился")
                return True
            except Exception:
                self._drop()
                raise

    def catalog_snapshot_current(self, snapshot):
        with self.lock:
            result = self._catalog_snapshot_matches_token_locked(snapshot, require_current=True)
            self._catalog_operation_snapshot = snapshot if result else None
            return result

    def catalog_snapshot_is_current(self, snapshot):
        """Non-I/O check that the operation still owns this exact listing."""
        with self.lock:
            return self._catalog_snapshot_matches_token_locked(snapshot, require_current=True)

    def catalog_check_snapshot(self, snapshot):
        """Validate this exact snapshot and token, never the latest listing."""
        with self.lock:
            if not self._catalog_snapshot_matches_token_locked(snapshot, require_current=True):
                raise CameraError("Каталог или USB-сеанс изменился")
            if self.closed or getattr(self.link.stream, "closed", False) or getattr(
                    getattr(self.link.stream, "port", None), "closed", False):
                raise CameraError("USB-сеанс каталога завершился")
            try:
                self._catalog_operation_snapshot = snapshot
                response = self.link._catalog_request("catalog_check", token=snapshot["_catalog"]["token"])
                self.link._catalog_object(response.get("catalog"), snapshot["_catalog"])
                if response.get("ok") is not True:
                    raise CameraError("Каталог изменился")
                return True
            except Exception:
                self._drop()
                raise

    def catalog_snapshot_matches_token(self, snapshot):
        with self.lock:
            return self._catalog_snapshot_matches_token_locked(snapshot, require_current=True)

    def _catalog_snapshot_matches_token_locked(self, snapshot, require_current=False):
        """Check snapshot ownership while ``self.lock`` is already held."""
        if not (self.link is not None and self.link.catalog_enabled and
                isinstance(self.link.catalog_snapshot, dict) and
                isinstance(snapshot, dict) and snapshot.get("_catalog_v1") is True and
                snapshot.get("_catalog_session_generation") == self.session_generation):
            return False
        candidate = snapshot.get("_catalog")
        current = self.link.catalog_snapshot
        if not isinstance(candidate, dict):
            return False
        same_identity = (candidate.get("card_id") == current.get("card_id") and
                         candidate.get("mount_id") == current.get("mount_id") and
                         candidate.get("generation") == current.get("generation") and
                         candidate.get("count") == current.get("count"))
        if require_current and (candidate != current or not same_identity):
            return False
        # Do not replace the active declaration with an older snapshot. The
        # server must independently validate token/card/mount/generation.
        peer_card = getattr(getattr(self.link.stream, "port", None), "card_id", candidate.get("card_id"))
        return (candidate.get("card_id") == peer_card and
                type(candidate.get("v")) is int and candidate.get("v") == 1 and
                isinstance(candidate.get("mount_id"), str) and len(candidate["mount_id"]) == 32 and
                isinstance(candidate.get("generation"), str) and len(candidate["generation"]) == 16 and
                isinstance(candidate.get("token"), str) and len(candidate["token"]) == 32 and
                type(candidate.get("count")) is int and 0 <= candidate["count"] <= 24576)
