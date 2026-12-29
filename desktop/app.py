"""Loopback-only MYLO gallery. USB discovery starts on demand in camera mode."""
import argparse
from http.cookies import SimpleCookie
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import logging
import os
from pathlib import Path
import secrets
import socket
import sys
import threading
import time
from urllib.parse import unquote, urlsplit
import webbrowser

if not __package__ and not getattr(sys, "frozen", False):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from desktop.gallery import Gallery, Conflict, LocalLibrary, VirtualSource, MAX_BYTES, thumbnail
from desktop.usb_link import CameraError, SimulatedUsb
from desktop.m08_service import M08Service, MAX_PACKAGE
from desktop.sd_delete import SdDelete, SdError, exact_hex, GalleryBatchDelete
from desktop.photo_put import PhotoWriteback

DIAGNOSTIC_PACKAGE = Path(__file__).resolve().parents[1] / "diagnostics"
if str(DIAGNOSTIC_PACKAGE) not in sys.path:
    sys.path.insert(0, str(DIAGNOSTIC_PACKAGE))
from pc_adapter import controller_for, enabled as diagnostic_enabled, package_path

WEB = (Path(sys._MEIPASS) if getattr(sys, "frozen", False)
       else Path(__file__).resolve().parents[1]) / "web"
STATIC = {"/sounds.js": ("sounds.js", "text/javascript"), "/splash.js": ("splash.js", "text/javascript"),
          "/": ("index.html", "text/html"), "/app.js": ("app.js", "text/javascript"),
          "/style.css": ("style.css", "text/css")}
MOBILE = {"/mobile-next": ("mobile-next.html", "text/html"),
          "/mobile-next.css": ("mobile-next.css", "text/css"),
          "/mobile-next.js": ("mobile-next.js", "text/javascript"),
          "/mobile-next-adapter.js": ("mobile-next-adapter.js", "text/javascript")}


def unique_object(pairs):
    obj = dict(pairs)
    if len(obj) != len(pairs):
        raise ValueError("Повтор поля JSON")
    return obj


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass  # The invitation URL contains a session secret.

    def setup(self):
        super().setup()
        self.connection.settimeout(60)

    def reply(self, data, status=200, mime="application/json", **headers):
        if not isinstance(data, bytes):
            data = json.dumps(data, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", mime)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Content-Security-Policy",
                         "default-src 'self'; img-src 'self' blob: data:; style-src 'self' 'unsafe-inline'; "
                         "frame-ancestors 'none'; object-src 'none'; base-uri 'none'")
        for key, value in headers.items():
            self.send_header(key, value)
        self.end_headers()
        self.wfile.write(data)

    def request_action(self):
        srv = self.server
        path = urlsplit(self.path).path
        if self.headers.get("Host") != srv.host:
            return self.reply({"error": "Недоступный адрес"}, 403)
        if self.command in ("POST", "PUT") and self.headers.get("Origin") != srv.origin:
            return self.reply({"error": "Недоступный адрес"}, 403)
        if self.command in ("GET", "HEAD") and self.headers.get("Origin", srv.origin) != srv.origin:
            return self.reply({"error": "Недоступный адрес"}, 403)
        if self.command == "GET" and path == "/open/" + srv.secret:
            srv.last = time.monotonic()
            return self.reply(b"", 303, Location="/", **{
                "Set-Cookie": f"{srv.key}={srv.secret}; Path=/; HttpOnly; SameSite=Strict"})
        cookies = SimpleCookie(self.headers.get("Cookie", ""))
        if (self.headers.get("Sec-Fetch-Site", "none") not in ("none", "same-origin")
                or srv.key not in cookies or cookies[srv.key].value != srv.secret):
            return self.reply({"error": "Откройте MYLO через ярлык"}, 403)
        with srv.guard:
            srv.active += 1
        try:
            self.route(path, srv.gallery)
        finally:
            with srv.guard:
                srv.active -= 1
                srv.last = time.monotonic()

    def route(self,path,gallery):
        if self.command in ('POST','PUT') and not path.startswith('/api/library/put/') and (
                path.startswith(('/api/library/','/api/edit/')) or path in ('/api/settings','/api/recipe','/api/close')):
            with self.server.photo_put.lock:return self._route(path,gallery)
        return self._route(path,gallery)

    def _route(self, path, gallery):
        if path.startswith('/api/library/put/') and self.command in ('POST','PUT'):
            return self.put_action(path,gallery)
        put=self.server.photo_put
        if self.command in ('POST','PUT') and (path.startswith(('/api/library/','/api/edit/')) or path in ('/api/settings','/api/recipe')) and (put.blocked() or put.queue_pending()):
            # Waiting drafts remain pinned to their original library. A paused
            # queue may be revalidated by an explicit Update, never by replay.
            selecting_folder=path in ('/api/library/folder','/api/library/browse') and not put.queue_running
            revalidating=path in ('/api/library/update','/api/library/cancel') and not put.blocked() and not put.queue_error
            if not selecting_folder and not revalidating:raise SdError('Очередь записи EDIT: завершите или проверьте её перед другими изменениями.')
        if self.command == 'PUT' and path == '/api/clock':
            return self.reply({'error': 'Операция недоступна'}, 410)
        if (getattr(gallery, "camera_on_update", False) and gallery.source is None
                and self.command == "PUT" and path in ("/api/settings", "/api/recipe")):
            return self.reply({"error": "Камера не подключена. Локальная библиотека доступна."}, 503)
        if path.startswith("/debugging-pc"):
            return self.debugging_pc(path)
        if self.command == "GET":
            if path in MOBILE and self.server.session_data.get("source") == "demo":
                filename, mime = MOBILE[path]
                return self.reply((WEB / "mobile-next" / filename).read_bytes(), mime=mime + "; charset=utf-8")
            if path in STATIC:
                filename, mime = STATIC[path]
                return self.reply((WEB / filename).read_bytes(), mime=mime + "; charset=utf-8")
            if path == "/api/state":
                local=isinstance(gallery,LocalLibrary)
                with put.lock:
                    state=self.server.batch_delete.decorate_state(gallery,gallery.state(cached_only=True) if local and put.queue_running else gallery.state())
                    if local:
                        state['writeback_queue']=put.queue_status(gallery)
                        if put.blocked() or put.queue_pending():
                            state['writeback_source']=state['delete_source']=None
                            state['library']['writeback_source']=state['library']['delete_source']=None
                # SimulatedUsb is a different facade; real local files are never demo.
                if type(gallery) is Gallery and (gallery.local or gallery.folder):
                    state["mode"] = "local" if gallery.local else "folder"
                return self.reply(state)
            if path == "/api/m08/status":
                return self.reply(self.server.m08.status())
            if path == "/api/library/status" and hasattr(gallery, "library"):
                library_state = gallery.library.state()
                status = dict(library_state["library"])
                status["sources"] = library_state.get("sources", [])
                status["batch_delete"] = self.server.batch_delete.status(gallery)
                status["writeback"] = put.status(gallery)
                status["writeback_queue"]=put.queue_status(gallery)
                if self.server.batch_delete.blocked() or put.blocked() or put.queue_pending():
                    status["delete_source"]=status["writeback_source"]=None
                return self.reply(status)
            if path == "/api/library/conflicts" and hasattr(gallery, "library"):
                return self.reply(gallery.library.conflicts())
            if path == "/api/library/config":
                return self.reply({"library_root": self.server.library_config.get("library_root")})
            if path.startswith(("/api/photo/", "/api/thumb/")):
                name = path.split("/", 3)[3]
                if hasattr(gallery, "library"):
                    name = unquote(name)
                if path.startswith("/api/thumb/"):
                    data = gallery.thumbnail(name) if hasattr(gallery, "thumbnail") else thumbnail(gallery.photo(name))
                else:
                    data = gallery.photo(name)
                return self.reply(data, mime="image/jpeg")
            if path == "/api/library/download":
                if not hasattr(gallery, "export_bundle"):
                    return self.reply({"error": "Локальная библиотека недоступна"}, 400)
                return self.reply(gallery.export_bundle(), mime="application/zip")
        elif self.command == "PUT" and path.startswith("/api/edit/"):
            if not hasattr(gallery, "edit"):
                return self.reply({"error": "Нет локального редактора"}, 404)
            name = path.rsplit("/", 1)[-1]
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= MAX_BYTES:
                return self.reply({"error": "Размер JPEG вне диапазона"}, 400)
            import base64
            return self.reply(gallery.edit(name, base64.b64decode(self.rfile.read(size), validate=True)))
        elif self.command == "PUT" and path in ("/api/settings", "/api/recipe"):
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= 4096 or self.headers.get_content_type() != "application/json":
                return self.reply({"error": "Требуется JSON до 4096 байт"}, 400)
            body = json.loads(self.rfile.read(size), object_pairs_hook=unique_object)
            revision = self.headers.get("If-Match")
            revision = int(revision.strip('"')) if revision else None
            if path == "/api/recipe":
                if not isinstance(body, dict) or set(body) != {"slot", "recipe"}:
                    raise ValueError("Неверный запрос фильтра")
                return self.reply(gallery.recipe(body["slot"], body["recipe"], revision))
            if isinstance(body, dict) and body.get("date_stamp") is True:
                return self.reply({"error": "Операция недоступна"}, 400)
            return self.reply(gallery.settings(body, revision))
        elif self.command == "POST" and path.startswith("/api/library/sd/"):
            return self.sd_action(path, gallery)
        elif self.command == "POST" and path == "/api/library/update":
            if self.server.batch_delete.blocked():
                raise SdError("Сначала завершите квитанцию удаления галереи.")
            if not hasattr(gallery, "update"):
                return self.reply({"error": "Локальная библиотека недоступна"}, 400)
            if getattr(gallery, "camera_on_update", False) and gallery.source is None:
                from desktop.serial_camera import SerialCamera
                with self.server.guard:
                    if gallery.source is None:
                        gallery.library.source = gallery.source = SerialCamera()
            return self.reply(gallery.update(), 202)
        elif self.command == "POST" and path == "/api/library/cancel":
            if not hasattr(gallery, "cancel_update"):
                return self.reply({"error": "Локальная библиотека недоступна"}, 400)
            return self.reply(gallery.cancel_update())
        elif self.command == "POST" and path == "/api/library/sync":
            if not isinstance(gallery, LocalLibrary):
                return self.reply({"error": "Виртуальная синхронизация недоступна"}, 400)
            if gallery.source.__class__.__name__ not in ("VirtualSource", "SimulatedSource"):
                return self.reply({"error": "Обратная синхронизация доступна только виртуальному источнику"}, 403)
            return self.reply(gallery.library.sync(gallery.source))
        elif self.command == "POST" and path == "/api/library/resume":
            if not isinstance(gallery, LocalLibrary) or gallery.source.__class__.__name__ not in ("VirtualSource", "SimulatedSource"):
                return self.reply({"error": "Возобновление доступно только виртуальному источнику"}, 403)
            return self.reply(gallery.library.resume_sync())
        elif self.command == "POST" and path == "/api/library/resolve":
            size = int(self.headers.get("Content-Length", "0"))
            body = json.loads(self.rfile.read(size), object_pairs_hook=unique_object)
            required = {"source_id", "number", "revision", "original_sha256", "edit_sha256"}
            if not isinstance(body, dict) or set(body) != required:
                raise ValueError("Неверный выбор конфликта")
            if isinstance(gallery, LocalLibrary):
                result = gallery.library.resolve_and_continue(**body)
                return self.reply(result)
            return self.reply(gallery.library.resolve(**body))
        elif self.command == "POST" and path == "/api/library/source":
            size = int(self.headers.get("Content-Length", "0"))
            body = json.loads(self.rfile.read(size), object_pairs_hook=unique_object)
            if not isinstance(body, dict) or set(body) != {"source_id"}:
                raise ValueError("Неверный источник")
            return self.reply(gallery.select_source(body["source_id"]))
        elif self.command == "POST" and path == "/api/library/folder":
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= 4096:
                return self.reply({"error": "Требуется путь к папке"}, 400)
            body = json.loads(self.rfile.read(size), object_pairs_hook=unique_object)
            if not isinstance(body, dict) or set(body) != {"path"} or not isinstance(body["path"], str):
                raise ValueError("Неверная папка библиотеки")
            path = Path(body["path"]).expanduser()
            if path.is_symlink() or not path.exists():
                raise FileNotFoundError
            path = path.resolve()
            path.mkdir(parents=True, exist_ok=True)
            if not hasattr(gallery, "choose_folder"):
                return self.reply({"error": "Локальная библиотека недоступна"}, 400)
            result = gallery.choose_folder(path)
            self.server.library_root = str(path)
            self.server.library_config["library_root"] = str(path)
            self.server.library_config_path.write_text(json.dumps(self.server.library_config), encoding="utf-8")
            return self.reply(result)
        elif self.command == "POST" and path == "/api/library/browse":
            import tkinter as tk
            from tkinter import filedialog
            root = tk.Tk(); root.withdraw()
            try:
                selected = filedialog.askdirectory(title="Папка локальной библиотеки", mustexist=False)
            finally:
                root.destroy()
            if selected:
                selected_path = Path(selected).expanduser()
                if selected_path.is_symlink():
                    raise ValueError("Символическая ссылка не может быть папкой библиотеки")
                selected_path.mkdir(parents=True, exist_ok=True)
                gallery.choose_folder(selected_path)
                self.server.library_root = str(selected_path.resolve())
                self.server.library_config["library_root"] = self.server.library_root
                self.server.library_config_path.write_text(json.dumps(self.server.library_config), encoding="utf-8")
            return self.reply({"path": selected})
        elif self.command == "POST" and path == "/api/m08/virtual/enable":
            if self.headers.get("X-Mylo-Mode") != "user-action":
                return self.reply({"error": "Требуется отдельное действие пользователя"}, 403)
            size = int(self.headers.get("Content-Length", "0"))
            if size > 1024:
                return self.reply({"error": "Слишком большой запрос"}, 400)
            body = json.loads(self.rfile.read(size) or b"{}", object_pairs_hook=unique_object)
            if not isinstance(body, dict) or body != {"mode": "virtual-test"}:
                raise ValueError("Virtual test mode включается только явным локальным действием")
            return self.reply(self.server.m08.enable_virtual_from_request(body))
        elif self.command == "POST" and path == "/api/m08/virtual/disable":
            if self.headers.get("X-Mylo-Mode") != "user-action":
                return self.reply({"error": "Требуется действие пользователя"}, 403)
            return self.reply(self.server.m08.disable_virtual())
        elif self.command == "POST" and path == "/api/m08/virtual/reconcile":
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= 2048 or self.headers.get_content_type() != "application/json":
                return self.reply({"error": "Параметры сверки вне диапазона"}, 400)
            body = json.loads(self.rfile.read(size), object_pairs_hook=unique_object)
            if not isinstance(body, dict) or set(body) != {"op_id", "device_id"}:
                return self.reply({"error": "Неверный запрос сверки"}, 400)
            try:
                return self.reply(self.server.m08.reconcile_virtual(body["op_id"], body["device_id"]))
            except (ValueError, RuntimeError) as exc:
                return self.reply({"error": str(exc)}, 409)
        elif self.command == "POST" and path == "/api/m08/virtual/inspect":
            if self.server.m08.mode != "virtual-test":
                return self.reply({"error": "Production: installAllowed=false"}, 403)
            lengths = self.headers.get_all("Content-Length", [])
            if (len(lengths) != 1 or not lengths[0].isascii() or not lengths[0].isdigit()
                    or len(lengths[0]) > 7 or not 12 <= int(lengths[0]) <= MAX_PACKAGE
                    or self.headers.get("Transfer-Encoding") is not None
                    or self.headers.get_content_type() != "application/octet-stream"):
                return self.reply({"error": "Пакет вне диапазона"}, 400)
            size = int(lengths[0])
            payload = self.rfile.read(size)
            if len(payload) != size:
                return self.reply({"error": "Неполный пакет"}, 400)
            try:
                return self.reply(self.server.m08.inspect_virtual(payload))
            except (OSError, ValueError, RuntimeError):
                return self.reply({"error": "Проверка недоступна"}, 503)
        elif self.command == "POST" and path == "/api/m08/virtual/start":
            if self.server.m08.mode != "virtual-test":
                return self.reply({"error": "Production: installAllowed=false"}, 403)
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= 7_500_000 or self.headers.get_content_type() != "application/json":
                return self.reply({"error": "Пакет вне диапазона"}, 400)
            body = json.loads(self.rfile.read(size), object_pairs_hook=unique_object)
            if (not isinstance(body, dict) or set(body) != {"package", "consent", "op_id"}
                    or not isinstance(body["package"], str) or type(body["consent"]) is not bool
                    or not isinstance(body.get("op_id"), str)):
                raise ValueError("Неверный запрос виртуальной установки")
            try:
                return self.reply(self.server.m08.start_checked(body["package"], body["consent"], body["op_id"]), 202)
            except PermissionError as exc:
                return self.reply({"error": str(exc)}, 403)
            except RuntimeError as exc:
                return self.reply({"error": str(exc)}, 503)
        elif self.command == "PUT" and path.startswith("/api/library/edit/"):
            if not hasattr(gallery, "edit"):
                return self.reply({"error": "Локальная библиотека недоступна"}, 400)
            name = unquote(path.rsplit("/", 1)[-1])
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= MAX_BYTES:
                return self.reply({"error": "Размер JPEG вне диапазона"}, 400)
            if self.headers.get_content_type() != "image/jpeg":
                return self.reply({"error": "Требуется JPEG"}, 400)
            return self.reply(gallery.edit(name, self.rfile.read(size)))
        elif self.command == "POST" and path == "/api/close":
            if put.queue_running:raise SdError('Передача продолжается. Можно закрыть вкладку, но не завершать Studio до окончания очереди.')
            self.server.closing.set()
            self.reply({"ok": True})
            threading.Thread(target=self.server.stop, daemon=True).start()
            return
        self.reply({"error": "Ресурс не найден"}, 404)

    def put_action(self,path,gallery):
        if self.headers.get('X-Mylo-Mode')!='user-action' or not isinstance(gallery,LocalLibrary):
            return self.reply({'error':'Требуется отдельное действие Studio по USB.'},403)
        if self.server.closing.is_set():raise SdError('Studio завершает работу.',503)
        service=self.server.photo_put
        if self.server.batch_delete.blocked():raise SdError('Сначала завершите квитанцию удаления.')
        name=path.removeprefix('/api/library/put/')
        lengths=self.headers.get_all('Content-Length',[])
        if len(lengths)!=1 or not lengths[0].isascii() or not lengths[0].isdigit() or len(lengths[0])>9 or self.headers.get('Transfer-Encoding') is not None:raise ValueError('put request')
        count=int(lengths[0])
        if name.startswith('stage/') and self.command=='PUT':
            ticket=name.removeprefix('stage/')
            if not exact_hex(ticket,32) or not 0<count<=MAX_BYTES or self.headers.get_content_type()!='image/jpeg':raise ValueError('JPEG request')
            raw=self.rfile.read(count)
            if len(raw)!=count:raise ValueError('incomplete JPEG')
            with service.lock:
                if self.server.closing.is_set():raise SdError('Studio завершает работу.',503)
                return self.reply(service.stage(gallery,ticket,raw))
        layouts={'probe':{'id'},'commit':{'ticket','confirmed'},'check':{'ticket'},'cancel':{'ticket'},'queue_remove':{'ticket'},'queue_resume':{'confirmed'}}
        if self.command!='POST' or name not in layouts:return self.reply({'error':'Ресурс не найден'},404)
        if not 2<=count<=1024 or self.headers.get_content_type()!='application/json':raise ValueError('put request')
        body=json.loads(self.rfile.read(count),object_pairs_hook=unique_object)
        if (not isinstance(body,dict) or set(body)!=layouts[name] or 'id' in body and not exact_hex(body['id'],64) or
                'ticket' in body and not exact_hex(body['ticket'],32)):raise ValueError('put request')
        # Only an explicit receipt recovery can instantiate a new transport.
        if name=='check' and gallery.source is None and getattr(gallery,'camera_on_update',False):
            rec=service._record()
            if not rec or rec['ticket']!=body['ticket']:raise SdError('Нет такой квитанции.')
            if rec['state'] in ('DONE','ABORTED'):return self.reply(service.status(gallery))
            from desktop.serial_camera import SerialCamera
            with self.server.guard:
                if gallery.source is None:gallery.library.source=gallery.source=SerialCamera()
        with service.lock:
            if self.server.closing.is_set():raise SdError('Studio завершает работу.',503)
            return self.reply(getattr(service,name)(gallery,**body))

    def sd_action(self, path, gallery):
        if self.headers.get("X-Mylo-Mode") != "user-action":
            return self.reply({"error": "Требуется отдельное действие пользователя"}, 403)
        layouts = {"list": set(), "inspect": {"listing","number"}, "prepare": {"selection","action"},
                   "commit": {"ticket","confirmed"}, "status": {"ticket"}, "abort": {"ticket"},
                   "batch_plan":{"ids"},"batch_commit":{"ticket","confirmed"},
                   "batch_check":{"ticket"},"batch_resume_local":{"ticket","confirmed"},"batch_cancel":{"ticket"}}
        name = path.removeprefix("/api/library/sd/")
        if name not in layouts:
            return self.reply({"error": "Ресурс не найден"},404)
        lengths = self.headers.get_all("Content-Length", [])
        max_size = 36000 if name=="batch_plan" else 1024
        if (len(lengths) != 1 or not lengths[0].isascii() or not lengths[0].isdigit() or
                len(lengths[0]) > 5 or not 2 <= int(lengths[0]) <= max_size or
                self.headers.get("Transfer-Encoding") is not None or
                self.headers.get_content_type() != "application/json"):
            raise ValueError("SD request")
        body = json.loads(self.rfile.read(int(lengths[0])),object_pairs_hook=unique_object)
        if (not isinstance(body,dict) or set(body) != layouts[name] or
                any(key in body and not exact_hex(body[key],32) for key in ("listing","selection","ticket"))):
            raise ValueError("SD request")
        if self.server.closing.is_set():
            raise SdError("Studio завершает работу.",503)
        # Explicit camera actions only. Folder, demo, virtual library and passive
        # UI refresh never discover USB or receive an SD mutation grant.
        if (name in ("list","status","batch_check") and isinstance(gallery,LocalLibrary) and
                getattr(gallery,"camera_on_update",False) and gallery.source is None):
            from desktop.serial_camera import SerialCamera
            with self.server.guard:
                if gallery.source is None:
                    gallery.library.source = gallery.source = SerialCamera()
        try:
            if name.startswith('batch_'):
                if not isinstance(gallery,LocalLibrary):raise SdError('Локальная библиотека недоступна.',403)
                result = getattr(self.server.batch_delete,name.removeprefix('batch_'))(gallery,**body)
            else:
                if self.server.batch_delete.blocked():raise SdError('Сначала завершите квитанцию удаления галереи.')
                result = getattr(self.server.sd_delete,name)(gallery,**body)
        except SdError as exc:
            if name == "commit":
                # Commit bridge only propagates explicit pre-wire rejections.
                return self.reply({"state":"NOT_SENT","error":str(exc)})
            raise
        return self.reply(result)

    def debugging_pc(self, path):
        if not diagnostic_enabled():
            return self.reply({"error": "Диагностический режим выключен"}, 404)
        controller = controller_for(self.server)
        if self.command == "GET" and path in ("/debugging-pc", "/debugging-pc/"):
            return self.reply((package_path("static", "debugging-pc.html")).read_bytes(),
                              mime="text/html; charset=utf-8")
        assets = {
            "/debugging-pc/static/debugging-pc.css": ("debugging-pc.css", "text/css; charset=utf-8"),
            "/debugging-pc/static/debugging-pc.js": ("debugging-pc.js", "text/javascript; charset=utf-8"),
        }
        if self.command == "GET" and path in assets:
            filename, mime = assets[path]
            return self.reply(package_path("static", filename).read_bytes(), mime=mime)
        if self.command == "GET" and path == "/debugging-pc/api/report":
            return self.reply(controller.report())
        if self.command == "GET" and path == "/debugging-pc/api/status":
            active = controller._worker is not None and controller._worker.is_alive()
            return self.reply({"running": active, "report": controller.report()})
        if self.command == "POST" and path == "/debugging-pc/api/run":
            body = self._json_body()
            if body:
                return self.reply({"error": "request options are not accepted"}, 400)
            return self.reply(controller.run_all())
        if self.command == "POST" and path == "/debugging-pc/api/stop":
            controller.stop()
            return self.reply(controller.report())
        return self.reply({"error": "Ресурс не найден"}, 404)

    def _json_body(self):
        size = int(self.headers.get("Content-Length", "0"))
        if not 0 <= size <= 8192:
            raise ValueError("Request body too large")
        body = json.loads(self.rfile.read(size) if size else b"{}")
        if not isinstance(body, dict):
            raise ValueError("JSON object required")
        return body

    def dispatch(self):
        try:
            self.request_action()
        except Conflict as exc:
            self.reply({"error": str(exc)}, 409)
        except SdError as exc:
            self.reply({"error": str(exc)}, exc.status)
        except CameraError as exc:
            self.reply({"error": str(exc)}, 503)
        except FileNotFoundError:
            self.reply({"error": "Нет папки или снимка. Обновите список."}, 404)
        except (ValueError, RecursionError):
            try:
                self.reply({"error": "Проверьте параметры или целостность снимка"}, 400)
            except OSError:
                pass
        except PermissionError:
            self.reply({"error": "Нет доступа к файлу"}, 403)
        except ConnectionError:
            pass
        except OSError:
            try:
                self.reply({"error": "Ошибка чтения или записи. Проверьте подключение."}, 503)
            except OSError:
                pass
        except Exception:
            logging.getLogger("mylo.http").exception("Unhandled loopback request failure")
            try:
                self.reply({"error": "Внутренняя ошибка локального запроса"}, 500)
            except OSError:
                pass

    do_GET = do_PUT = do_POST = dispatch


class Server(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = False

    def server_bind(self):
        if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        # Do not look up hostnames on startup.
        self.socket.bind(self.server_address)
        self.server_address = self.socket.getsockname()
        self.server_name, self.server_port = self.server_address

    def __init__(self, gallery, port=0, *, data_root=None):
        self.gallery = gallery
        super().__init__(("127.0.0.1", port), Handler, bind_and_activate=False)
        root = Path(sys._MEIPASS) if getattr(sys, "frozen", False) else Path(__file__).resolve().parents[1]
        studio_data = Path(data_root) if data_root is not None else Path(os.getenv("LOCALAPPDATA", Path.home())) / "US6-MYLO"
        self.m08 = M08Service(studio_data / "M08", root)
        self.sd_delete = SdDelete(studio_data)
        self.batch_delete = GalleryBatchDelete(self.sd_delete,studio_data)
        self.photo_put = PhotoWriteback(self.sd_delete,self.batch_delete,studio_data)
        self.session_data = {}
        self.session_path = None
        self.library_root = None
        self.library_config = {}
        self.library_config_path = Path.home() / ".mylo-library-config.json"
        self.secret = secrets.token_urlsafe(32)
        self.last = time.monotonic()
        self.guard = threading.Lock()
        self.active = 0
        self.diagnostic_controller = None
        self.closing = threading.Event()
        self.timeout = .5
        self.server_bind()
        self.server_activate()
        self.host = f"127.0.0.1:{self.server_port}"
        self.origin = "http://" + self.host
        self.key = "mylo_" + str(self.server_port)
        self.invitation = self.origin + "/open/" + self.secret

    def run(self, idle):
        last_request = time.monotonic()
        try:
            while not self.closing.is_set():
                try:
                    self.handle_request()
                except TimeoutError:
                    pass
                except OSError:
                    if self.closing.is_set():
                        break
                    raise
                with self.guard:
                    if not self.active and not self.photo_put.queue_running and time.monotonic() - self.last > idle and time.monotonic() - last_request > idle:
                        break
                if time.monotonic() - self.last < .1:
                    last_request = time.monotonic()
        finally:
            self.m08.close()

    def stop(self):
        self.closing.set()
        self.shutdown()
        self.server_close()

    def server_close(self):
        self.closing.set()
        super().server_close()
        if hasattr(self.gallery, "close"):
            self.gallery.close()


def acquire(file):
    if os.name == "nt":
        import msvcrt
        msvcrt.locking(file.fileno(), msvcrt.LK_NBLCK, 1)
    else:
        import fcntl
        fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)


def setup_usb_error_log(data_root):
    """Opt-in, error-only local trace; never forward it to root studio.log."""
    logger = logging.getLogger("mylo.usb.error")
    logger.propagate = False
    if os.getenv("MYLO_USB_ERROR_TRACE") != "1" or logger.handlers:
        return
    from logging.handlers import RotatingFileHandler

    class QuietHandler(RotatingFileHandler):
        def handleError(self, record):
            # Rotation/open failures must not leak traceback paths or mask a
            # USB failure; diagnostics never take priority over data safety.
            pass

    try:
        handler = QuietHandler(Path(data_root) / "usb-errors.jsonl", maxBytes=65536,
                               backupCount=1, encoding="utf-8", delay=True)
        handler.setFormatter(logging.Formatter("%(message)s"))
        logger.addHandler(handler)
        logger.setLevel(logging.INFO)
    except OSError:
        pass


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("dropped_folder", nargs="?", type=Path)
    parser.add_argument("--folder", type=Path)
    parser.add_argument("--demo", action="store_true", help="Демо без поиска USB-устройств")
    parser.add_argument("--library-demo", action="store_true", help="Виртуальный источник локальной библиотеки и sync")
    parser.add_argument("--local", action="store_true", help="Пустой редактор без USB")
    parser.add_argument("--no-browser", action="store_true")
    parser.add_argument("--idle", type=int, default=900)
    parser.add_argument("--data", type=Path, default=None)
    args = parser.parse_args()
    # Isolate implicit demo/editor locks and data without moving the existing real library.
    if args.data is None:
        args.data = Path(os.getenv("LOCALAPPDATA", Path.home())) / "US6-MYLO"
        if args.demo or args.library_demo:
            args.data = args.data / ("demo-session" if args.demo else "virtual-library")
        elif args.local:
            args.data = args.data / "editor-session"
    args.data.mkdir(parents=True, exist_ok=True)
    logging.basicConfig(filename=args.data / "studio.log", level=logging.INFO,
                        format="%(asctime)s %(levelname)s %(name)s %(message)s")
    setup_usb_error_log(args.data)
    library_config_path = args.data / "library-config.json"
    folder = args.folder or args.dropped_folder
    if sum(map(bool, (args.demo, args.library_demo, args.local, args.folder, args.dropped_folder))) > 1:
        parser.error("Выберите один источник снимков")
    single = bool(folder and folder.is_file() and folder.suffix.lower() in {".jpg", ".jpeg"})
    if folder and (folder.is_symlink() or not (folder.is_dir() or single)):
        raise ValueError("Укажите папку камеры или JPEG")
    if folder:
        folder = folder.resolve()
    source_name = str(folder) if folder else ("library-demo" if args.library_demo else "demo" if args.demo else "local" if args.local else "usb")
    session = args.data / "session.json"
    library_config_path = args.data / "library-config.json"

    def launch(url):
        if args.no_browser:
            print(url, flush=True)
        elif not webbrowser.open(url):
            raise OSError("Не удалось открыть браузер")

    with (args.data / "instance.lock").open("a+b") as lock:
        lock.seek(0)
        try:
            acquire(lock)
        except OSError:
            for _ in range(30):
                try:
                    record = json.loads(session.read_text(encoding="utf-8"))
                    break
                except (FileNotFoundError, json.JSONDecodeError):
                    time.sleep(.1)
            else:
                raise OSError("Повторите запуск через несколько секунд")
            if record.get("source") != source_name:
                labels = {"demo": "Демо", "local": "Локальный редактор", "usb": "Studio", "library-demo": "Виртуальная библиотека"}
                current = labels.get(record.get("source"), "Папка с фотографиями")
                requested = labels.get(source_name, "Папка с фотографиями")
                raise ValueError(f"Открыт режим «{current}». Для режима «{requested}» закройте его кнопкой «Выход» в Studio и запустите снова. Фотографии не изменены.")
            launch(f"http://127.0.0.1:{int(record['port'])}/open/{record['secret']}")
            return
        if folder or args.local:
            gallery = Gallery(args.data, folder, local=args.local or single)
        elif args.library_demo:
            source = VirtualSource(Gallery(args.data))
            gallery = LocalLibrary(args.data / "library", source)
        elif args.demo:
            gallery = SimulatedUsb(Gallery(args.data))
        else:
            # Browsing the local catalog should not wait for or probe a camera.
            gallery = LocalLibrary(args.data / "library", None)
            gallery.camera_on_update = True
        saved_session = args.data / "session.json"
        if isinstance(gallery, LocalLibrary):
            try:
                remembered = json.loads(library_config_path.read_text(encoding="utf-8")).get("library_root")
                if remembered:
                    gallery.choose_folder(Path(remembered))
                    source_name = str(folder) if folder else source_name
            except (OSError, ValueError, TypeError):
                pass
        try:
            srv = Server(gallery, 48761, data_root=args.data)
        except OSError:
            srv = Server(gallery, data_root=args.data)
        srv.session_data.update(port=srv.server_port, secret=srv.secret, source=source_name)
        srv.session_path = session
        srv.library_config_path = library_config_path
        try:
            srv.library_config = json.loads(library_config_path.read_text(encoding="utf-8"))
        except (OSError, ValueError, TypeError):
            srv.library_config = {}
        session.write_text(json.dumps(srv.session_data), encoding="utf-8")
        try:
            launch(srv.invitation)
            srv.run(max(1, args.idle))
        finally:
            if hasattr(srv, "m08"):
                srv.m08.close()
            session.unlink(missing_ok=True)


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        logging.getLogger("mylo.startup").exception("Studio startup/shutdown failure")
        if sys.stderr is None and os.name == "nt":
            import ctypes
            ctypes.windll.user32.MessageBoxW(None, str(exc), "US6:MYLO", 16)
            sys.exit(1)
        raise
