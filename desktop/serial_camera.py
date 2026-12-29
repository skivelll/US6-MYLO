"""Single-owner, demand-driven MYLO CDC transport. No worker or idle port scanning."""
from collections import OrderedDict
from contextlib import contextmanager, suppress
import json
import logging
import threading
import time

from .gallery import Conflict, NAME, check_update, validate
from .usb_link import CameraError, ImportTicketStale, UsbLink


SERIAL = "1051DB40509C"
READY = b"MYLO/2 READY\n"
LEGACY_READY = b"MYLO/1 READY\n"
CACHE_BYTES = 16 * 1024 * 1024
_USB_LOG = logging.getLogger("mylo.usb.error")
# Never include exception message/args, wire bytes, checksums, paths or tokens.
_ERROR_TYPES = frozenset({"CameraError", "CameraPeerReadError", "Conflict", "FileNotFoundError", "PermissionError",
                          "OSError", "TimeoutError", "ConnectionError", "SerialException",
                          "SerialTimeoutException", "ValueError", "JSONDecodeError",
                          "UnicodeDecodeError", "KeyError", "TypeError", "RecursionError"})


def _usb_failure(trace, exc, started, cancelled, cancel):
    if trace is None:
        return
    try:
        kind = type(exc).__name__
        trace.update(event="usb_state_failure" if trace["operation"]=="state" else "usb_photo_failure",
                     exception=kind if kind in _ERROR_TYPES else "other",
                     elapsed_ms=max(0, int((time.monotonic()-started)*1000)),
                     unix_ms=int(time.time()*1000), cancelled=bool(cancelled.is_set() or
                                                                    (cancel is not None and cancel.is_set())))
        for field in ("errno", "winerror"):
            code = getattr(exc, field, None)
            if type(code) is int and 0 <= code <= 0x7fffffff:
                trace[field] = code
        _USB_LOG.info(json.dumps(trace, separators=(",", ":"), ensure_ascii=True))
    except Exception:
        # A diagnostic destination may itself be unavailable. Do not interfere
        # with closing the failed session or the existing user-facing error.
        pass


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
        self.error_trace = None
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
            if op.startswith("photo_") and self.challenge != (b"Z", READY):
                raise CameraError("Операции с SD доступны только в USB-протоколе MYLO/2.")
        except (CameraError, OSError):
            self.close()
            raise

    def _check_cancel(self):
        if self.cancel_event is not None and self.cancel_event.is_set():
            raise CameraError("Передача отменена")

    def _challenge(self, op):
        self._check_cancel()
        # Record only a bounded last-handshake summary. Raw bytes are never
        # copied to diagnostics; the greeting check below is unchanged.
        trace = self.error_trace
        if trace is not None:
            trace.update(stage="challenge_reset_input", challenges=[])
        # The old firmware accepts single-letter diagnostics. Only send a
        # binary request immediately after a successful PC-mode challenge.
        self.port.reset_input_buffer()
        # HW01 disarms after every request. Cache the dialect, not permission
        # to transmit. Never fall back to another dialect on an open session.
        attempts = (self.challenge,) if self.challenge else ((b"Z", READY), (b"Y", LEGACY_READY))
        for challenge, greeting in attempts:
            self._check_cancel()
            timeout = .3 if not self.challenge and challenge == b"Z" else 2.5
            detail = None
            if trace is not None:
                trace["stage"] = "challenge_write"
                detail = dict(dialect="MYLO/2" if challenge == b"Z" else "MYLO/1",
                              cached=self.challenge is not None, timeout_ms=round(timeout*1000),
                              bytes_read=0, matched=False, result="pending")
                trace["challenges"].append(detail)
            if self.port.write(challenge) != 1:
                raise ConnectionError("USB")
            now = time.monotonic()
            until = min(self.deadline, now+timeout)
            if detail is not None:
                detail["effective_timeout_ms"] = max(0, round((until-now)*1000))
                trace["stage"] = "challenge_read"
            buf = bytearray()
            while time.monotonic()<until and len(buf)<8192:
                self._check_cancel()
                buf.extend(self.port.read(min(512, max(1, self.port.in_waiting))))
                if detail is not None:
                    detail["bytes_read"] = len(buf)
                self._check_cancel()
                if buf.endswith(greeting) and time.monotonic() < until:
                    if detail is not None:
                        detail.update(matched=True, result="ready")
                    self.challenge = (challenge, greeting)
                    self.idle = 35 if op == "photo" else 10
                    return
            if detail is not None:
                detail["result"] = "byte_limit" if len(buf)>=8192 else "deadline"
        if trace is not None:
            trace["stage"] = "challenge_no_ready"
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
            self._check_cancel()
            block = self.port.read(count)
            self._check_cancel()
            if block and time.monotonic() < until:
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
        self._import_ticket = None
        self.cache = OrderedDict()
        self.cache_size = 0
        self.cancelled = threading.Event()
        self.closed = False

    def _clear(self):
        self.cache.clear()
        self.cache_size = 0

    def _drop(self):
        self._import_ticket = None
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

    def _call(self, method, *args, bind_identity=False):
        with self.lock:
            self._import_ticket = None
            if self.closed:
                raise CameraError("USB-сеанс закрыт")
            if method == "photo":
                if self.require_listing:
                    raise CameraError('После разрыва USB заново получите каталог.')
                self.cancelled.clear()
            readonly = method in ("state", "photo")
            started = time.monotonic()
            deadline = started + (600 if method == "photo" else 90)
            if method == "state":
                self._clear()
            if method == "photo" and args[0] in self.cache:
                self.cache.move_to_end(args[0])
                return self.cache[args[0]]
            # A reconnect has no card identity in the current MYL1 listing.
            # Never transparently retry a file: the same name/size on another
            # card could otherwise be committed under the old listing.
            for attempt in range(2):
                trace = (dict(operation="state", stage="connect", attempt=attempt+1, seq=None,
                              received_bytes=0, staged_bytes=0, expected_bytes=None,
                              frame_received_bytes=None, frame_expected_bytes=None)
                         if method=="state" and _USB_LOG.handlers and
                         _USB_LOG.isEnabledFor(logging.INFO) else None)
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
                    if trace is not None:
                        trace["generation"] = self.session_generation
                    self.link.stream.error_trace = trace
                    if method == "photo":
                        result = self.link.photo(*args, cancel=self.cancelled)
                    elif method == "state" and bind_identity:
                        result = self._bound_import_state()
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
                except (Conflict, FileNotFoundError) as exc:
                    _usb_failure(trace, exc, started, self.cancelled, None)
                    raise
                except CameraError as exc:
                    _usb_failure(trace, exc, started, self.cancelled, None)
                    self._drop()
                    raise
                except (ValueError, KeyError, TypeError, RecursionError, OSError) as exc:
                    _usb_failure(trace, exc, started, self.cancelled, None)
                    self._drop()
                    if not readonly:
                        raise CameraError("Нет подтверждения записи. Обновите страницу и проверьте настройки.") from exc
                    if bind_identity or method == "photo" or attempt or time.monotonic() >= deadline:
                        raise CameraError("Ошибка передачи USB. Снова откройте «Передать → ПК по USB» и обновите страницу.") from exc
                    time.sleep(.3)
                finally:
                    if self.link is not None:
                        self.link.stream.error_trace = None

    @staticmethod
    def _import_source_probe(link):
        # This is the existing peer identity observation. It is not a local
        # SdDelete selection or ticket, and never sends prepare/commit.
        caps = link._request("photo_caps")
        if caps.get("state") == "UNAVAILABLE":
            legacy = caps == dict(version=1, ok=False, state="UNAVAILABLE", code="UPGRADE_REQUIRED")
            unavailable = (caps.get("ok") is True and type(caps.get("photo_mutations")) is int
                           and caps["photo_mutations"] == 0 and caps.get("actions") == []
                           and isinstance(caps.get("code"), str) and "source_id" not in caps)
            if legacy or unavailable:
                return None
        value = caps.get("source_id")
        actions = caps.get("actions")
        if (caps.get("ok") is not True or caps.get("state") != "READY" or
                type(caps.get("photo_mutations")) is not int or caps["photo_mutations"] != 1 or
                not isinstance(value, str) or len(value) != 32 or
                any(c not in "0123456789abcdef" for c in value) or not any(c != "0" for c in value) or
                not isinstance(actions, list) or not 1 <= len(actions) <= 2 or
                any(not isinstance(a, str) or a not in ("delete_photo", "delete_edit") for a in actions) or
                len(set(actions)) != len(actions)):
            raise CameraError("Камера не подтвердила идентификатор карты SD.")
        # photo_caps has no mount_id or epoch. Never infer one or grant a write.
        return value

    def _bound_import_state(self):
        link, generation = self.link, self.session_generation
        if link.catalog_enabled:
            # Keep the existing explicitly granted virtual catalogue untouched.
            return link.state()
        first = link.state() if link.stream.challenge is None else None
        if link.stream.challenge == (b"Z", READY):
            before = self._import_source_probe(link)
            result = link.state()
            after = self._import_source_probe(link)
            if (self.link is not link or self.session_generation != generation or link.stream.closed or
                    link.stream.challenge != (b"Z", READY) or before != after):
                raise CameraError("Карта SD или USB-сеанс изменились при проверке идентификатора.")
        else:
            # Legacy MYLO/1 cannot negotiate photo_caps. It remains unknown.
            before = None
            result = first if first is not None else link.state()
        # No legacy response may masquerade as an explicit catalogue or identity.
        if before is not None and "source_id" in result and result["source_id"] != before:
            raise CameraError("Каталог и подтверждённый идентификатор карты SD не совпадают.")
        for field in ("source_id", "source_key", "mount_id", "media_identity", "_import_ticket",
                      "_catalog_v1", "_catalog", "_catalog_session_generation"):
            result.pop(field, None)
        if before is not None:
            token = object()
            self._import_ticket = (token, link, generation, link.sequence)
            result["source_id"] = before
            result["_import_ticket"] = token
        return result

    def import_state(self):
        """Explicit import only; bind each full legacy listing to a same-session registered source."""
        return self._call("state", bind_identity=True)

    @contextmanager
    def sd_session(self, generation=None):
        """Serialize SD control on a v2 link; a pinned mutation may not reopen it."""
        with self.lock:
            self._import_ticket = None
            if self.closed or generation is not None and (
                    generation != self.session_generation or self.link is None or self.link.stream.closed):
                raise CameraError("USB-сеанс изменился. Обновите список SD.")
            try:
                if self.link is None:
                    self.link = UsbLink(Session(self.factory()))
                    self.session_generation += 1
                stream = self.link.stream
                stream.deadline = time.monotonic() + 120
                stream.cancel_event = None
                stream.error_trace = None
                yield self.link, self.session_generation
            except (CameraError, OSError, ValueError, KeyError, TypeError, RecursionError):
                self._drop()
                raise
            finally:
                # Do not retain photo bytes across media mutation/inspection.
                self._clear()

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

    def photo_to(self, name, sink, cancel=None, progress=None, *, import_ticket=None):
        """Read and verify one photo into a caller-owned seekable staging file."""
        if not NAME.fullmatch(name):
            raise FileNotFoundError
        with self.lock:
            if import_ticket is not None:
                proof = self._import_ticket
                if (proof is None or proof[0] is not import_ticket or proof[1] is not self.link or
                        proof[2] != self.session_generation or self.link is None or
                        proof[3] != self.link.sequence or self.link.stream.closed or self.require_listing):
                    self._import_ticket = None
                    raise ImportTicketStale("Предварительный каталог устарел; требуется новое чтение.")
            # Consume before any byte; an error or another operation can never reuse it.
            self._import_ticket = None
            if self.closed:
                raise CameraError("USB-сеанс закрыт")
            if self.require_listing:
                raise CameraError('После разрыва USB заново получите каталог.')
            self.cancelled.clear()
            started = time.monotonic()
            deadline = started + 600
            trace = (dict(operation="photo_to", stage="connect", file=name.upper(), seq=None,
                          received_bytes=0, staged_bytes=0, expected_bytes=None,
                          frame_received_bytes=None, frame_expected_bytes=None)
                     if _USB_LOG.handlers and _USB_LOG.isEnabledFor(logging.INFO) else None)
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
                    if trace is not None:
                        trace.update(stage="staging_prepare", generation=self.session_generation)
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
                    self.link.stream.error_trace = trace
                    if self.link.catalog_enabled and self.link.catalog_snapshot is not None:
                        raise CameraError("Нельзя читать файл вне согласованного быстрого каталога")
                    size = self.link.photo(name, sink=sink, cancel=Cancellation(), progress=progress,
                                           _trace=trace)
                    return size
                except (Conflict, FileNotFoundError, CameraError) as exc:
                    _usb_failure(trace, exc, started, self.cancelled, cancel)
                    self._drop()
                    raise
                except (ValueError, KeyError, TypeError, RecursionError, OSError, TimeoutError, ConnectionError) as exc:
                    _usb_failure(trace, exc, started, self.cancelled, cancel)
                    self._drop()
                    if self.cancelled.is_set() or (cancel is not None and cancel.is_set()):
                        raise CameraError("Передача отменена") from exc
                    raise CameraError("Связь с камерой потеряна. Обновите список и начните импорт заново.") from exc
                finally:
                    if self.link is not None:
                        self.link.stream.cancel_event = None
                        self.link.stream.error_trace = None

    def catalog_photo_to(self, name, digest, sink, cancel=None, progress=None):
        with self.lock:
            self._import_ticket = None
            if self.closed or self.link is None or not self.link.catalog_enabled or not isinstance(self.link.catalog_snapshot, dict):
                raise CameraError("Быстрый каталог недоступен в этом USB-сеансе")
            if getattr(self.link.stream, "closed", False) or getattr(getattr(self.link.stream, "port", None), "closed", False):
                raise CameraError("USB-сеанс каталога завершился")
            if self.session_generation < 1: raise CameraError("USB-сеанс изменился")
            stream = self.link.stream
            try:
                expected = getattr(self, "_catalog_operation_snapshot", None)
                if expected is not None and not self._catalog_snapshot_matches_token_locked(expected, require_current=True):
                    raise CameraError("Снимок каталога был отозван новым обходом")
                # One fresh bounded budget per image, not the prior catalog walk.
                stream.deadline = time.monotonic() + 600
                def is_cancelled():
                    return self.cancelled.is_set() or (cancel is not None and cancel.is_set())
                class Cancellation:
                    def is_set(self):
                        return is_cancelled()
                cancellation = Cancellation()
                stream.cancel_event = cancellation
                return self.link.catalog_photo(name, digest, sink, cancellation, progress)
            except Exception:
                self._drop()
                raise
            finally:
                stream.cancel_event = None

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
            self._import_ticket = None
            if self.closed or self.link is None or not self.link.catalog_enabled or self.link.catalog_snapshot is None:
                raise CameraError("Быстрый каталог недоступен в этом USB-сеансе")
            expected = getattr(self, "_catalog_operation_snapshot", None)
            try:
                if expected is not None:
                    if not self._catalog_snapshot_matches_token_locked(expected, require_current=True):
                        raise CameraError("Каталог или USB-сеанс изменился")
                    return self._catalog_check_request(expected)
                return self._catalog_check_request(None)
            except Exception:
                self._drop()
                raise

    def _catalog_check_request(self, snapshot):
        # Each separate token check owns a fresh metadata budget; no re-list or retry.
        stream = self.link.stream
        stream.deadline = time.monotonic() + 90
        stream.cancel_event = self.cancelled
        try:
            if snapshot is None:
                return self.link.catalog_check()
            response = self.link._catalog_request("catalog_check", token=snapshot["_catalog"]["token"])
            self.link._catalog_object(response.get("catalog"), snapshot["_catalog"])
            if response.get("ok") is not True:
                raise CameraError("Каталог изменился")
            return True
        finally:
            stream.cancel_event = None

    def catalog_validate_snapshot(self, snapshot):
        with self.lock:
            self._import_ticket = None
            if not self._catalog_snapshot_matches_token_locked(snapshot, require_current=True):
                raise CameraError("Каталог или USB-сеанс изменился")
            try:
                if self.closed or getattr(self.link.stream, "closed", False) or getattr(getattr(self.link.stream, "port", None), "closed", False):
                    raise CameraError("USB-сеанс каталога завершился")
                self._catalog_operation_snapshot = snapshot
                self.link._catalog_object(snapshot["_catalog"])
                if snapshot["_catalog"]["card_id"] != self.link.catalog_snapshot["card_id"]:
                    raise CameraError("Подключена другая карта")
                return self._catalog_check_request(snapshot)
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
            self._import_ticket = None
            if not self._catalog_snapshot_matches_token_locked(snapshot, require_current=True):
                raise CameraError("Каталог или USB-сеанс изменился")
            if self.closed or getattr(self.link.stream, "closed", False) or getattr(
                    getattr(self.link.stream, "port", None), "closed", False):
                raise CameraError("USB-сеанс каталога завершился")
            try:
                self._catalog_operation_snapshot = snapshot
                return self._catalog_check_request(snapshot)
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
