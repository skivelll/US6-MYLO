"""Install a pinned, local Windows C++ toolchain. No global PATH changes."""
import hashlib
import pathlib
import sys
import urllib.request
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
VERSION = "0.14.1"
SHA256 = "554f5378228923ffd558eac35e21af020c73789d87afeabf4bfd16f2e6feed2c"

def main():
    if sys.platform != "win32":
        raise SystemExit("Use your system C++17 compiler (g++ or clang++) on Linux/macOS.")
    target = ROOT / ".tools"
    target.mkdir(exist_ok=True)
    archive = target / "zig.zip"
    print("Downloading pinned Zig C++ toolchain...", flush=True)
    urllib.request.urlretrieve(
        f"https://ziglang.org/download/{VERSION}/zig-x86_64-windows-{VERSION}.zip", archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != SHA256:
        raise SystemExit("Toolchain checksum mismatch; not extracting.")
    with zipfile.ZipFile(archive) as package:
        package.extractall(target)
    print(target / f"zig-x86_64-windows-{VERSION}" / "zig.exe")

if __name__ == "__main__":
    main()
