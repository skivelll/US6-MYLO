"""Smoke test the packaged demo without connecting a camera or opening a browser."""
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import time
from desktop.test_desktop import request


def smoke(mode="--demo"):
    assert mode in ("--demo","--local")
    with TemporaryDirectory() as tmp:
        session = Path(tmp) / "session.json"
        cmd = ["build/desktop/US6-MYLO.exe", mode, "--data", tmp, "--idle", "20", "--no-browser"]
        with subprocess.Popen(cmd, creationflags=subprocess.CREATE_NO_WINDOW) as app:
            try:
                for _ in range(200):
                    if session.is_file() or app.poll() is not None:
                        break
                    time.sleep(.05)
                config = json.loads(session.read_text(encoding="utf8"))
                port = config["port"]
                status, _, cookie = request(port, "/open/" + config["secret"])
                assert status == 303
                for path in ["index.html", "app.js", "style.css", "sounds.js", "splash.js"]:
                    code, data, _ = request(port, "/" if path=="index.html" else "/"+path, cookie)
                    assert code == 200 and data == (Path("web")/path).read_bytes(), path
                state = json.loads(request(port,"/api/state",cookie)[1])
                if mode == "--local":
                    assert not state["photos"] and state["local"]
                else:
                    assert len(state["photos"]) == 4
                    assert state["simulated_usb"] and state["mode"]=="demo"
                    photo = state["photos"][0]
                    code, jpeg, _ = request(port, "/api/photo/"+photo["name"], cookie)
                    assert code==200 and len(jpeg)==photo["size"] and jpeg.startswith(b"\xff\xd8")
                    recipe = dict(version=1, name="Клён", base=2, p=[-100,25,57,100])
                    code, raw, _ = request(port, "/api/recipe", cookie, "PUT", dict(slot=1, recipe=recipe),
                                           **{"If-Match":'"1"'})
                    assert code == 200 and json.loads(raw)["recipes"][1] == recipe
                    assert (Path(tmp) / "demo-recipes.bin").stat().st_size == 164
                assert request(port,"/api/close",cookie,"POST",{})[0] == 200
                assert app.wait(timeout=8) == 0
                assert not session.exists()
            finally:
                if app.poll() is None:
                    app.wait(timeout=26)
    print("PASS", mode, "portable gallery opens, embedded client matches sources, clean exit")


if __name__ == "__main__":
    smoke()
    smoke("--local")
