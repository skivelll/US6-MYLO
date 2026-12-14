"""Loopback-only MYLO gallery. No USB probing or persistent background service."""
import argparse
from http.cookies import SimpleCookie
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import secrets
import socket
import sys
import threading
import time
from urllib.parse import urlsplit
import webbrowser

if not __package__ and not getattr(sys, "frozen", False):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from desktop.gallery import Gallery, Conflict, thumbnail
from desktop.usb_link import SimulatedUsb

WEB = (Path(sys._MEIPASS) if getattr(sys, "frozen", False)
       else Path(__file__).resolve().parents[1]) / "web"
STATIC = {"/": ("index.html", "text/html"), "/app.js": ("app.js", "text/javascript"),
          "/style.css": ("style.css", "text/css")}


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass  # The invitation URL contains a session secret.

    def setup(self):
        super().setup()
        self.connection.settimeout(15)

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
        if self.headers.get("Host") != srv.host or self.headers.get("Origin", srv.origin) != srv.origin:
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

    def route(self, path, gallery):
        if self.command == "GET":
            if path in STATIC:
                filename, mime = STATIC[path]
                return self.reply((WEB / filename).read_bytes(), mime=mime + "; charset=utf-8")
            if path == "/api/state":
                return self.reply(gallery.state())
            if path.startswith(("/api/photo/", "/api/thumb/")):
                data = gallery.photo(path.split("/", 3)[3])
                if path.startswith("/api/thumb/"):
                    data = thumbnail(data)
                return self.reply(data, mime="image/jpeg")
        elif self.command == "PUT" and path == "/api/settings":
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= 4096 or self.headers.get_content_type() != "application/json":
                return self.reply({"error": "Требуется JSON до 4096 байт"}, 400)
            body = json.loads(self.rfile.read(size))
            revision = self.headers.get("If-Match")
            return self.reply(gallery.settings(body, int(revision.strip('"')) if revision else None))
        elif self.command == "POST" and path == "/api/close":
            self.reply({"ok": True})
            self.server.closing.set()
            return
        self.reply({"error": "Ресурс не найден"}, 404)

    def dispatch(self):
        try:
            self.request_action()
        except Conflict as exc:
            self.reply({"error": str(exc)}, 409)
        except FileNotFoundError:
            self.reply({"error": "Нет папки или снимка. Обновите список."}, 404)
        except (ValueError, RecursionError):
            self.reply({"error": "Проверьте параметры или целостность снимка"}, 400)
        except PermissionError:
            self.reply({"error": "Нет доступа к файлу"}, 403)
        except ConnectionError:
            pass
        except OSError:
            self.reply({"error": "Ошибка чтения или записи. Проверьте подключение."}, 503)

    do_GET = do_PUT = do_POST = dispatch


class Server(ThreadingHTTPServer):
    daemon_threads = False
    allow_reuse_address = False

    def server_bind(self):
        if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        # Do not look up hostnames on startup.
        self.socket.bind(self.server_address)
        self.server_address = self.socket.getsockname()
        self.server_name, self.server_port = self.server_address

    def __init__(self, gallery, port=0):
        super().__init__(("127.0.0.1", port), Handler)
        self.gallery = gallery
        self.host = f"127.0.0.1:{self.server_port}"
        self.origin = "http://" + self.host
        self.secret = secrets.token_urlsafe(32)
        self.key = "mylo_" + str(self.server_port)
        self.invitation = self.origin + "/open/" + self.secret
        self.last = time.monotonic()
        self.guard = threading.Lock()
        self.active = 0
        self.closing = threading.Event()
        self.timeout = .2

    def run(self, idle):
        while not self.closing.is_set():
            self.handle_request()
            with self.guard:
                if not self.active and time.monotonic() - self.last > idle:
                    return


def acquire(file):
    if os.name == "nt":
        import msvcrt
        msvcrt.locking(file.fileno(), msvcrt.LK_NBLCK, 1)
    else:
        import fcntl
        fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("dropped_folder", nargs="?", type=Path)
    parser.add_argument("--folder", type=Path)
    parser.add_argument("--no-browser", action="store_true")
    parser.add_argument("--idle", type=int, default=900)
    parser.add_argument("--data", type=Path, default=Path(os.getenv("LOCALAPPDATA", Path.home()))/"US6-MYLO")
    args = parser.parse_args()
    args.data.mkdir(parents=True, exist_ok=True)
    folder = args.folder or args.dropped_folder
    if folder and (folder.is_symlink() or not folder.is_dir()):
        raise ValueError("Папка недоступна")
    if folder:
        folder = folder.resolve()
    session = args.data / "session.json"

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
            if record["folder"] != str(folder):
                raise ValueError("Сначала завершите другой сеанс в браузере")
            launch(f"http://127.0.0.1:{int(record['port'])}/open/{record['secret']}")
            return
        gallery = Gallery(args.data, folder)
        if folder is None:
            gallery = SimulatedUsb(gallery)
        try:
            srv = Server(gallery, 48761)
        except OSError:
            srv = Server(gallery)
        with srv:
            session.write_text(json.dumps(dict(port=srv.server_port, secret=srv.secret,
                                               folder=str(folder))), encoding="utf-8")
            try:
                launch(srv.invitation)
                srv.run(max(1, args.idle))
            finally:
                session.unlink(missing_ok=True)


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        if sys.stderr is None and os.name == "nt":
            import ctypes
            ctypes.windll.user32.MessageBoxW(None, str(exc), "US6:MYLO", 16)
            sys.exit(1)
        raise
