"""Verify the copied, synthetic M08 package fixtures and their local seal."""
from __future__ import annotations

import hashlib
import json
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
VECTORS = ROOT / "build" / "codex" / "m083" / "vectors"
MANIFEST = VECTORS / "SHA256SUMS.txt"


def main() -> None:
    rows: dict[str, str] = {}
    for line in MANIFEST.read_text(encoding="ascii").splitlines():
        digest, relative = line.split("  ", 1)
        if relative in rows:
            raise SystemExit(f"duplicate M08 fixture manifest entry: {relative}")
        rows[relative] = digest

    actual = {path.name for path in VECTORS.iterdir() if path.is_file() and path != MANIFEST}
    if actual != set(rows):
        raise SystemExit(f"M08 fixture manifest coverage mismatch: unlisted={sorted(actual - set(rows))}, missing={sorted(set(rows) - actual)}")

    for relative, expected_hash in rows.items():
        actual_hash = hashlib.sha256((VECTORS / relative).read_bytes()).hexdigest()
        if actual_hash != expected_hash:
            raise SystemExit(f"M08 fixture SHA mismatch: {relative}")

    vector_rows = json.loads((VECTORS / "vectors.json").read_text(encoding="utf-8"))
    referenced = {item["file"] for item in vector_rows if "file" in item}
    if not referenced.issubset(actual):
        raise SystemExit(f"vectors.json references missing fixtures: {sorted(referenced - actual)}")
    for item in vector_rows:
        filename = item.get("file")
        expected_hash = item.get("sha256")
        if filename and expected_hash:
            actual_hash = hashlib.sha256((VECTORS / filename).read_bytes()).hexdigest()
            if actual_hash != expected_hash:
                raise SystemExit(f"vectors.json SHA mismatch: {filename}")

    for key in ("test-only.pem", "other-test.pem"):
        if b"BEGIN PUBLIC KEY" not in (VECTORS / key).read_bytes():
            raise SystemExit(f"expected public test key not found: {key}")

    print(f"M08_VECTOR_FIXTURES=PASS files={len(actual)} vectors={len(vector_rows)}")


if __name__ == "__main__":
    main()
