"""Build and run real C++17 tests. Python 3.10+, no Python packages required."""
import argparse
import os
import pathlib
import shlex
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCES = {
    "splash": [],
    "capture": ["src/capture.cpp"],
    "storage": ["src/photo_store.cpp"],
    "filters": ["src/filters.cpp"],
    "recipes": ["src/filters.cpp", "src/settings.cpp"],
    "settings": ["src/settings.cpp"],
    "transfer": ["src/transfer.cpp"],
    "power": ["src/power.cpp"],
    "power_control": ["src/power_control.cpp", "src/power.cpp"],
    "charge_test": ["src/power_control.cpp", "src/power.cpp"],
    "usb_charging": ["src/usb_charging.cpp", "src/power_control.cpp", "src/power.cpp"],
    "battery_monitor": ["src/battery_monitor.cpp"],
    "boot_button": ["src/boot_button.cpp"],
    "usb_link": ["src/usb_link.cpp"],
    "diagnostic_buffer": [],
    "direct_wire": [],
    "focus_gate": [],
    "display_orientation": [],
    "images": ["src/images.cpp", "src/filters.cpp"],
    "gallery": ["src/gallery.cpp", "src/images.cpp", "src/filters.cpp", "src/photo_store.cpp"],
    "http": ["simulator/http_server.cpp", "src/gallery.cpp", "src/images.cpp", "src/filters.cpp", "src/transfer.cpp"],
    "host_backend": ["simulator/host_backend.cpp", "simulator/http_server.cpp", "src/capture.cpp",
                     "src/settings.cpp", "src/gallery.cpp", "src/images.cpp", "src/filters.cpp",
                     "src/photo_store.cpp", "src/transfer.cpp"],
}
SUITES = tuple(SOURCES)

def compiler():
    if os.environ.get("CXX"):
        return [os.environ["CXX"]]  # executable path; extra flags go in CXXFLAGS
    zig = ROOT / ".tools/zig-x86_64-windows-0.14.1/zig.exe"
    if sys.platform == "win32" and zig.exists():
        return [str(zig), "c++"]
    for name in ("g++", "clang++"):
        if shutil.which(name):
            return [name]
    raise SystemExit("No compiler. Windows: python tools/bootstrap.py; Linux: install g++.")

def build(name, sources, extra_flags=None):
    output = ROOT / "build" / (name + (".exe" if sys.platform == "win32" else ""))
    output.parent.mkdir(exist_ok=True)
    cmd = compiler() + ["-std=c++17", "-Wall", "-Wextra", "-Werror", "-pedantic", "-g",
                        "-I", str(ROOT / "include"), "-I", str(ROOT / "tests")]
    cmd += shlex.split(os.environ.get("CXXFLAGS", ""))
    cmd += extra_flags or []
    cmd += [str(ROOT / path) for path in sources] + ["-o", str(output)]
    print("Building " + name, flush=True)
    environment = os.environ.copy()
    environment.setdefault("ZIG_GLOBAL_CACHE_DIR", str(ROOT / ".tools/zig-cache"))
    environment.setdefault("ZIG_LOCAL_CACHE_DIR", str(ROOT / ".tools/zig-local-cache"))
    subprocess.run(cmd, cwd=ROOT, env=environment, check=True)
    return output

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("test", "demo", "all"), default="all", nargs="?")
    parser.add_argument("suite", choices=SUITES, nargs="?")
    args = parser.parse_args()
    if args.action in ("test", "all"):
        for suite in ((args.suite,) if args.suite else SUITES):
            flags = []
            if suite in ("http", "host_backend"):
                flags = ["-Isimulator", "-lws2_32" if sys.platform == "win32" else "-pthread"]
            executable = build(suite + "_tests", SOURCES[suite] + [f"tests/{suite}_tests.cpp"], flags)
            subprocess.run([str(executable)], cwd=ROOT, check=True)
    if args.action in ("demo", "all"):
        build("mylo_demo", ["src/capture.cpp", "src/photo_store.cpp", "src/filters.cpp",
                            "examples/host_demo.cpp"])

if __name__ == "__main__":
    main()
