"""Exercise real simulator files and HTTP; never claims hardware acceptance.

python tools/verify_photo_flow.py --output NEW_DIRECTORY [--source PHOTO.jpg]
Requires the same C++ compiler as tools/run.py; Python standard library only.
"""
import argparse
import csv
import hashlib
import html
import json
import pathlib
import re
import subprocess
import sys
import threading
import urllib.parse
import urllib.request

import run


def jpeg_size(data):
    """Read JPEG SOF dimensions independently of the C++ JPEG codec."""
    if not data.startswith(b"\xff\xd8") or not data.endswith(b"\xff\xd9"):
        raise ValueError("Missing JPEG markers")
    pos = 2
    while pos < len(data):
        if data[pos] != 0xFF:
            raise ValueError("Invalid JPEG header")
        while data[pos] == 0xFF:
            pos += 1
        marker = data[pos]
        pos += 1
        if marker in (0x01, *range(0xD0, 0xDA)):
            continue
        size = int.from_bytes(data[pos:pos + 2], "big")
        if size < 2 or pos + size > len(data):
            raise ValueError("Invalid JPEG segment")
        if marker in (0xC0, 0xC1, 0xC2):
            return (int.from_bytes(data[pos + 5:pos + 7], "big"),
                    int.from_bytes(data[pos + 3:pos + 5], "big"))
        if marker == 0xDA:
            break
        pos += size
    raise ValueError("No supported JPEG SOF")


def require(value, message):
    if not value:
        raise RuntimeError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=pathlib.Path)
    parser.add_argument("--source", type=pathlib.Path)
    args = parser.parse_args()
    root = args.output.resolve()
    require(not root.exists(), "Choose a new output directory")
    executable = run.build("photo_flow_probe_release", run.SOURCES["host_backend"] + ["tools/photo_flow_probe.cpp"],
                           ["-O2", "-Isimulator", "-lws2_32" if sys.platform == "win32" else "-pthread"])
    command = [str(executable), str(root)]
    if args.source:
        command.append(str(args.source.resolve()))
    process = subprocess.Popen(command, cwd=run.ROOT, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, encoding="utf-8")
    timed_out = threading.Event()
    def stop_hung_probe():
        if process.poll() is None:
            timed_out.set()
            process.kill()
    watchdog = threading.Timer(300, stop_hung_probe)
    watchdog.daemon = True
    watchdog.start()
    log = []
    report = {"scope": "HostBackend + actual JPEG files + loopback HTTP; not hardware",
              "source": str(args.source.resolve()) if args.source else "generated 1280x960 test pattern",
              "device_SD_USB_WiFi_files_verified": False}
    try:
        for line in process.stdout:
            log.append(line)
            if line.startswith("READY "):
                url = line[6:].strip()
                break
        else:
            raise RuntimeError("Probe failed before HTTP: " + "".join(log))
        with (root / "files.tsv").open(encoding="utf-8") as manifest:
            records = list(csv.DictReader(manifest, delimiter="\t"))
        require(len(records) == 144 and len({row["filename"] for row in records}) == 144,
                "Expected144 unique JPEG files")
        source = (root / "source.jpg").read_bytes()
        downloaded = root / "downloads"
        downloaded.mkdir()
        origin = urllib.parse.urlsplit(url)
        token = urllib.parse.parse_qs(origin.query)["token"][0]
        # An explicit empty proxy handler guarantees these requests stay loopback.
        client = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        def get(address):
            with client.open(address, timeout=15) as response:
                return response.read(), response.headers
        visible = set()
        page_url = url
        for _ in range(12):
            page, _ = get(page_url)
            links = re.findall(r"href='([^']+)'", page.decode("utf-8"))
            next_page = None
            for link in links:
                link = html.unescape(link)
                query = urllib.parse.parse_qs(urllib.parse.urlsplit(link).query)
                if "name" in query:
                    visible.add(query["name"][0])
                if "before" in query:
                    next_page = urllib.parse.urljoin(url, link)
            if not next_page:
                break
            require(next_page != page_url, "HTTP pagination loop")
            page_url = next_page
        else:
            raise RuntimeError("Too many HTTP pages")
        require(visible == {row["filename"] for row in records}, "HTTP gallery omitted or invented files")
        results = []
        for row in records:
            name = row["filename"]
            original = (root / "card/DCIM/100MYLO" / name).read_bytes()
            body, headers = get(urllib.parse.urlunsplit((origin.scheme, origin.netloc, "/download",
                                urllib.parse.urlencode({"token": token, "name": name}), "")))
            require(headers.get_content_type() == "image/jpeg", "Wrong MIME: " + name)
            require(headers.get_filename() == name, "Wrong download filename: " + name)
            require(body == original, "Download bytes differ: " + name)
            size = jpeg_size(body)
            require(size == (int(row["width"]), int(row["height"])), "JPEG dimensions differ: " + name)
            if row["variant"].startswith("original") or row["variant"].startswith("auto_original"):
                require(body == source, "Source bytes changed: " + name)
            (downloaded / name).write_bytes(body)
            results.append({**row, "width": size[0], "height": size[1], "bytes": len(body),
                            "sha256": hashlib.sha256(body).hexdigest(), "download_identical": True})
        # Date and each filter must produce a distinct actual file for this input.
        hashes = {row["variant"]: row["sha256"] for row in results}
        require(len(hashes) == len(results), "Duplicate variant labels")
        automatic = {label: digest for label, digest in hashes.items() if label.startswith("auto_copy_")}
        require(len(automatic) == 47, "Expected47 automatic effect copies")
        for label, digest in automatic.items():
            require(digest == hashes["manual_" + label[len("auto_copy_"):]],
                    "Automatic effects differ from manual gallery edit: " + label)
        require(len({hashes[f"manual_filter{i}_shakal0_date0"] for i in range(6)}) == 6,
                "Filters did not produce six distinct files")
        for i in range(6):
            for s in range(4):
                require(hashes[f"manual_filter{i}_shakal{s}_date0"] != hashes[f"manual_filter{i}_shakal{s}_date1"],
                        "Date did not change output")
        originals = sum(row["variant"] == "original" or row["variant"].startswith("auto_original_")
                        for row in results)
        require(originals == 49 and len(results) - originals == 95, "Unexpected original/copy counts")
        report.update(passed=True, files=len(results), originals=originals, copies=len(results) - originals,
                      automatic_combinations=48, manual_combinations=48,
                      HTTP_pagination=True, HTTP_downloads_identical=True,
                      automatic_manual_effects_identical=True,
                      original_sha256=hashlib.sha256(source).hexdigest(), results=results)
    finally:
        if process.poll() is None:
            process.stdin.write("stop\n")
            process.stdin.flush()
        try:
            remainder, _ = process.communicate(timeout=15)
            log.append(remainder)
        except subprocess.TimeoutExpired:
            process.kill()
            process.communicate()
            raise RuntimeError("Probe did not stop")
        if root.exists():
            (root / "probe.log").write_text("".join(log), encoding="utf-8")
        watchdog.cancel()
    require(not timed_out.is_set(), "Probe timed out after300seconds")
    require(process.returncode == 0, "Probe failed: " + "".join(log))
    (root / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"PASS {report['files']} real JPEGs; 48 automatic + 48 manual combinations; byte-identical HTTP downloads")
    print(root / "report.json")


if __name__ == "__main__":
    main()
