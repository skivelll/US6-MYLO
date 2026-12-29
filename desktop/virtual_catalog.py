"""Explicit in-memory MYL1 peer for the catalog-v1 desktop experiment."""
import hashlib
import json
from io import BytesIO

from .usb_link import CHUNK, HEADER, MAGIC, pack, read_frame


class _VirtualCatalogGrant:
    __slots__ = ()


VIRTUAL_CATALOG_GRANT = _VirtualCatalogGrant()


class VirtualCatalogTransport:
    """A test-created byte transport. It never opens an OS device."""
    catalog_capability = VIRTUAL_CATALOG_GRANT

    def __init__(self, files, page_size=48, card_id="a" * 32, mount_id="b" * 32,
                 fail_check_at=None, mutate_at=None, unknown_version=None, corrupt_catalog=False):
        self.files = dict(files)
        self.page_size = page_size
        self.card_id, self.mount_id = card_id, mount_id
        self.source_id = card_id
        self.generation = 1
        self.fail_check_at = fail_check_at
        self.mutate_at = mutate_at
        self.unknown_version = unknown_version
        self.corrupt_catalog = corrupt_catalog
        self.token_counter = 0
        self._revoked_tokens = set()
        self._legacy_client = False
        self._snapshot_stale = False
        self.sequence = 0
        self.input = BytesIO()
        self.output = BytesIO()
        self.closed = False
        self.counts = dict(pages=0, elements=0, index=0, walks=0, checks=0,
                           photos=0, repeats=0, json_bytes=0, jpeg_bytes=0,
                           requests=0, server_scans=0)
        self._refresh()
        self.catalog = None
        self.legacy = False
        self._greeted = False

    def _authorize(self, request):
        catalog = self.catalog
        if (catalog is None or request.get("token") != catalog.get("token") or
                request.get("token") in self._revoked_tokens):
            return False
        if (catalog.get("card_id") != self.card_id or
                catalog.get("mount_id") != self.mount_id or
                catalog.get("generation") != f"{self.generation:016x}"):
            self._revoked_tokens.add(catalog["token"])
            self.catalog = None
            return False
        return True

    def _refresh(self):
        self.entries = []
        for name, payload in self.files.items():
            self.entries.append(dict(name=name, size=len(payload),
                                     sha256=hashlib.sha256(payload).hexdigest(), date="2026-12-20"))
        self.entries.sort(key=lambda item: item["name"].casefold())
        self.index = {item["name"].casefold(): item for item in self.entries}
        self.counts["server_scans"] += 1

    @property
    def in_waiting(self):
        return len(self.input.getvalue()) - self.input.tell()

    def reset_input_buffer(self):
        self.input = BytesIO()

    def close(self):
        self.closed = True

    def read(self, count):
        return self.input.read(min(count, 97))

    def write(self, data):
        if data in (b"Y", b"Z"):
            if data == b"Y": self.legacy = True; self._legacy_client = True
            self.input = BytesIO(b"MYLO/1 READY\n" if self.legacy else b"MYLO/2 READY\n")
            return len(data)
        seq = HEADER.unpack_from(data)[1]
        request = json.loads(read_frame(BytesIO(data), seq, 1024))
        self.counts["requests"] += 1
        op = request["op"]
        result, jpeg = {}, b""
        if op == "state":
            offset = request["offset"]
            if offset > 0 and self.catalog is None:
                result = dict(version=1, error="catalog_expired")
                encoded = json.dumps(result, separators=(",", ":")).encode()
                self.input = BytesIO(pack(seq, encoded))
                return len(data)
            if offset == 0 or self.catalog is None:
                self._snapshot_stale = False
                if self.catalog is not None:
                    self._revoked_tokens.add(self.catalog["token"])
                self.token_counter += 1
                token = f"{self.token_counter:032x}"
                self.catalog = dict(v=1, card_id=self.card_id, mount_id=self.mount_id,
                                    generation=f"{self.generation:016x}", token=token,
                                    count=len(self.entries))
                if self.unknown_version is not None: self.catalog["v"] = self.unknown_version
                if self.corrupt_catalog: self.catalog.pop("token", None)
            page = self.entries[offset:offset + self.page_size]
            catalog = None if self.legacy else self.catalog
            result = dict(version=1, mode="usb", can_set_clock=True, folder=False, sd=True,
                          source_id=self.card_id, card_id=self.card_id, clock_valid=True, revision=1, settings=dict(filter=0, brightness=80,
                          volume=50, muted=False, date_stamp=False, shakal=0,
                          shutter_sound=0, charge_sound=2), recipes=[None] * 4, free=1 << 30,
                          photos=page, next=(offset + len(page) if offset + len(page) < len(self.entries) else None),
                           catalog=catalog)
            if self.legacy:
                result["photos"] = [{k:v for k,v in row.items() if k != "sha256"} for row in page]
            self.counts["pages"] += 1
            self.counts["elements"] += len(page)
            self.counts["index"] += len(page)
            if offset == 0: self.counts["walks"] += 1
        elif op == "catalog_page":
            if self.legacy or not self._authorize(request):
                result = dict(version=1,error="invalid")
                encoded = json.dumps(result,separators=(",",":")).encode()
                self.input = BytesIO(pack(seq,encoded)); return len(data)
            offset = request["offset"]
            page = self.entries[offset:offset + self.page_size]
            result = dict(version=1, catalog=self.catalog, offset=offset, photos=page,
                          next=(offset + len(page) if offset + len(page) < len(self.entries) else None))
            self.counts["pages"] += 1
            self.counts["elements"] += len(page)
            self.counts["index"] += len(page)
        elif op == "catalog_photo":
            if self.legacy or not self._authorize(request):
                result = dict(version=1, error="catalog_expired")
                encoded = json.dumps(result, separators=(",", ":")).encode()
                self.input = BytesIO(pack(seq, encoded))
                return len(data)
            meta = self.index.get(request["name"].casefold())
            if meta is None or meta["name"] != request["name"] or meta["sha256"] != request["sha256"]:
                result = dict(version=1, error="catalog_stale")
            else:
                jpeg = self.files[meta["name"]]
                result = dict(version=1, catalog=self.catalog, name=meta["name"],
                              size=len(jpeg), sha256=meta["sha256"])
                self.counts["photos"] += 1
                self.counts["jpeg_bytes"] += len(jpeg)
        elif op == "catalog_check":
            self.counts["checks"] += 1
            if not self._authorize(request):
                result = dict(version=1, error="invalid")
                encoded = json.dumps(result, separators=(",", ":")).encode()
                self.input = BytesIO(pack(seq, encoded))
                return len(data)
            if self.fail_check_at == self.counts["checks"]:
                result = dict(version=1, error="catalog_stale")
                encoded = json.dumps(result, separators=(",", ":")).encode()
                self.input = BytesIO(pack(seq, encoded))
                return len(data)
            else:
                if self.mutate_at == self.counts["checks"]:
                    self._snapshot_stale = True
                    self.generation += 1
                    self._revoked_tokens.add(self.catalog["token"])
                if self.mutate_at == self.counts["checks"]:
                    self.entries = [dict(row) for row in self.entries]
                    self.index = {row["name"].casefold(): row for row in self.entries}
                current = dict(self.catalog, generation=f"{self.generation:016x}")
                if self.mutate_at == self.counts["checks"]:
                    result = dict(version=1, error="catalog_stale")
                else:
                    result = dict(version=1, catalog=current, ok=True)
        elif op == "photo":
            meta = self.index.get(request.get("name", "").casefold())
            if meta is None or meta["name"] != request.get("name"):
                result = dict(version=1, error="missing")
            else:
                jpeg = self.files[meta["name"]]
                result = dict(version=1, name=meta["name"], size=len(jpeg))
                if not self._legacy_client:
                    result["sha256"] = meta["sha256"]
        encoded = json.dumps(result, separators=(",", ":")).encode()
        self.counts["json_bytes"] += len(encoded)
        response = pack(seq, encoded)
        for start in range(0, len(jpeg), CHUNK):
            response += pack(seq, jpeg[start:start + CHUNK])
        self.input = BytesIO(response)
        return len(data)

