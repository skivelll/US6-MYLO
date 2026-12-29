"""B2 host-only process isolation. All test images live under one temporary root."""
import hashlib
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from PIL import Image

exe = Path(sys.argv[1]).resolve()
out = exe.parent


def invoke(root, *args, expected=0):
    run = subprocess.run([str(exe), *map(str, args)], cwd=root, timeout=300 if not args else 20)
    if run.returncode != expected:
        raise RuntimeError((args, run.returncode, expected))


def fixtures(root):
    root.mkdir()
    (root / "sandbox.id").write_bytes(b"MYLO-B2-host")
    for i, name in enumerate("abc"):
        path = root / (name + ".jpg")
        Image.new("RGB", (48, 32), (50 * i, 140, 210)).save(path, quality=88)
        with Image.open(path) as decoded:
            decoded.load()
            assert decoded.size == (48, 32)


def snapshot(p):
    return {f.relative_to(p): hashlib.sha256(f.read_bytes()).digest()
            for f in p.rglob("*") if f.is_file()}


def exercise(temp):
    ref = temp / "reference"
    fixtures(ref)
    invoke(ref, "start", 0)
    labels = (ref / "trace.txt").read_text().splitlines()
    for j, (event, expected) in enumerate([
        ("mut2.close.after", "old"), ("rename.after", "old"),
        ("mut4.close.after", "new"), ("unlink.after", "new"),
        ("release.close.after", "new")
    ]):
        root = temp / ("process" + str(j))
        fixtures(root)
        invoke(root, "start", labels.index(event) + 1, expected=86)
        state = root / "resume"
        before = snapshot(state)
        invoke(root, "clone", 0)
        assert snapshot(state) == before
        # Interrupt again after persistence has started in recovery.
        invoke(root, "recover", 6, expected=86)
        invoke(root, expected, 0)
        invoke(root, "stable", 0)
    # Same oracle, distinct rollback domains. Each attempt gets a fresh process.
    early = temp / "early"
    fixtures(early)
    invoke(early, "start", labels.index("mut2.close.after") + 1, expected=86)
    for j, domains in enumerate([("sd",), ("device",), ("sd", "device"), ("oracle",),
                                 ("sd", "device", "oracle")]):
        root = temp / ("rollback" + str(j))
        fixtures(root)
        state = root / "resume"
        for d in ("device", "sd", "oracle"):
            shutil.copytree((early if d in domains else ref) / "resume" / d, state / d)
        # Negative control: even the trusted external reference was rolled back.
        invoke(root, "old" if len(domains) == 3 else "blocked", 0)
    for j, file in enumerate(["oracle/witness", "device/cp0", "device/mb0", "sd/mut0"]):
        root = temp / ("loss" + str(j))
        shutil.copytree(ref, root)
        (root / "resume" / file).unlink()
        invoke(root, "blocked", 0)
    print("PASS 5 double process interruptions + clones, 5 rollbacks incl. negative control, 4 losses", flush=True)


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("assertions disabled")
    with tempfile.TemporaryDirectory(prefix="synthetic-", dir=out) as tmp:
        temp = Path(tmp)
        exercise(temp)
        root = temp / "matrix"
        fixtures(root)
        invoke(root)
        shutil.copyfile(root / "filesystem.csv", out / "filesystem.csv")

