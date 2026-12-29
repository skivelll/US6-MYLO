"""Local demo transport. Camera folders are indexed read-only; no disk probing."""
from datetime import datetime
import hashlib
from io import BytesIO
import json
import os
from pathlib import Path
import re
import shutil
import struct
import zlib
from collections import Counter
from zipfile import ZIP_STORED, ZipFile
from threading import Event, Lock, RLock, Thread
import uuid

from PIL import Image, ImageDraw

DEFAULTS = dict(filter=0, brightness=80, volume=50, muted=False, date_stamp=False, shakal=0,
                shutter_sound=0, charge_sound=2)
NAME = re.compile(r"MYLO_\d{6}(?:_EDIT_\d{4})?\.JPG", re.ASCII | re.I)
MAX_BYTES = 16 * 1024 * 1024
SLOTS = 4
RECIPE_NAME = re.compile(r"[a-zA-Z0-9а-яА-ЯёЁ _.\-]{1,16}")


class Conflict(ValueError):
    pass


class LibraryImport:
    """Persistent, append-only local copy of a camera gallery.

    The camera object is deliberately injected. This keeps the library usable
    with the virtual camera and makes disconnects ordinary import failures.
    """
    def __init__(self, root):
        self.root = Path(root).expanduser().resolve()
        self.manifest_path = self.root / "library.json"
        self.backup_path = self.root / "library.json.bak"
        self.journal_path = self.root / "library.json.txn"
        self.operation_path = self.root / "library-operations.json"
        self.source_map_path = self.root / "sources.json"
        self.lock = RLock()
        self.operation_lock = RLock()
        self.cancelled = Event()
        self.worker = None
        self.pending_source_id = None
        self.pending_source_generation = None
        self.resume_source = None
        self.pending_operation_id = None
        self._captured_resume_snapshot = None
        self.status_value = dict(running=False, done=0, total=0, error=None,
                                 cancelled=False, source_id=None)

    @staticmethod
    def _validate_manifest(raw):
        if not isinstance(raw, dict) or raw.get("version") not in (1, 2) or not isinstance(raw.get("photos"), list):
            raise ValueError("Повреждён индекс локальной библиотеки")
        for item in raw["photos"]:
            if not isinstance(item, dict) or not isinstance(item.get("source_id"), str):
                raise ValueError("Повреждён индекс локальной библиотеки")
            if not isinstance(item.get("number"), int) or not 1 <= item["number"] <= 999999:
                raise ValueError("Повреждён индекс локальной библиотеки")
            original = item.get("original")
            if original and (not isinstance(original, dict) or not re.fullmatch(r"[0-9a-f]{64}", str(original.get("sha256", "")))):
                raise ValueError("Повреждён индекс локальной библиотеки")
            edits = item.get("edits", [])
            conflicts = item.get("conflicts", [])
            if not isinstance(edits, list) or not isinstance(conflicts, list):
                raise ValueError("Повреждённые варианты в индексе")
            local_edit = item.get("local_edit")
            records = [original, *edits, local_edit]
            if any(record is not None and not isinstance(record, dict) for record in records):
                raise ValueError("Повреждённая запись файла в индексе")
            for record in records:
                if record is None:
                    continue
                rel = Path(str(record.get("path", "")))
                if not record.get("path") or rel.is_absolute() or ".." in rel.parts:
                    raise ValueError("Недопустимый путь в индексе библиотеки")
                if not re.fullmatch(r"[0-9a-f]{64}", str(record.get("sha256", ""))):
                    raise ValueError("Повреждённая контрольная сумма в индексе")
                if not isinstance(record.get("name"), str) or not record["name"]:
                    raise ValueError("Повреждённое имя файла в индексе")
                if record.get("kind") == "edit" and not re.fullmatch(r"[0-9a-f]{64}", str(record.get("original_sha256", ""))):
                    raise ValueError("Нет привязки обработки к версии оригинала")
            if not isinstance(item.get("edits", []), list) or not isinstance(item.get("conflicts", []), list):
                raise ValueError("Повреждённые варианты в индексе")
            for edit in [*edits, local_edit]:
                if edit and "original_sha256" not in edit:
                    edit["original_sha256"] = (original or {}).get("sha256", "0" * 64)
                if edit and "kind" not in edit:
                    edit["kind"] = "edit"
            for version in item.get("versions", []):
                if not isinstance(version, dict) or not isinstance(version.get("edits", []), list):
                    raise ValueError("Повреждённая история версий")
                for record in [version.get("original"), *version.get("edits", [])]:
                    if not record:
                        continue
                    rel = Path(str(record.get("path", "")))
                    if rel.is_absolute() or ".." in rel.parts or not record.get("path"):
                        raise ValueError("Недопустимый путь версии")
                    if not re.fullmatch(r"[0-9a-f]{64}", str(record.get("sha256", ""))):
                        raise ValueError("Повреждённая контрольная сумма версии")
                    record.setdefault("kind", "edit" if "_EDIT_" in record.get("name", "") else "original")
                    if record["kind"] == "edit":
                        record.setdefault("original_sha256", (version.get("original") or {}).get("sha256", "0"*64))
            thumb = original.get("thumbnail") if isinstance(original, dict) else None
            if thumb is not None and (Path(thumb).is_absolute() or ".." in Path(thumb).parts):
                raise ValueError("Недопустимый путь миниатюры в индексе")
        if raw["version"] == 1:
            raw = dict(raw, version=2, generation=0, sync={})
            for item in raw["photos"]:
                item.setdefault("edits", [item.pop("edit")] if item.get("edit") else [])
                item.setdefault("conflicts", [])
        raw.setdefault("generation", 0)
        raw.setdefault("sync", {})
        raw.setdefault("active", {})
        for item in raw["photos"]:
            original = item.get("original")
            if original:
                original.setdefault("kind", "original")
                for edit in [*item.get("edits", []), item.get("local_edit")]:
                    if edit:
                        edit.setdefault("kind", "edit")
                        edit.setdefault("original_sha256", original["sha256"])
                raw["active"].setdefault(LibraryImport._pair_key(item["source_id"], item["number"]),
                    dict(original_sha256=original["sha256"], edit_sha256=(item.get("local_edit") or {}).get("sha256")))
        return raw

    def _load_path(self, path):
        raw = json.loads(path.read_text(encoding="utf-8"))
        return self._validate_manifest(raw)

    def _safe_path(self, relative):
        rel = Path(relative)
        if rel.is_absolute() or ".." in rel.parts:
            raise ValueError("Недопустимый путь в индексе библиотеки")
        target = (self.root / rel).resolve()
        root = self.root.resolve()
        if target != root and root not in target.parents:
            raise ValueError("Файл выходит за пределы локальной библиотеки")
        return target

    def _read(self):
        with self.lock:
            self.root.mkdir(parents=True, exist_ok=True)
            if self.manifest_path.exists() and not self.backup_path.exists():
                try:
                    self._load_path(self.manifest_path)
                    _atomic(self.backup_path, self.manifest_path.read_bytes())
                except (OSError, ValueError, json.JSONDecodeError):
                    pass
            if self.journal_path.exists():
                # A committed temp is authoritative only if its recorded hash matches.
                try:
                    txn = json.loads(self.journal_path.read_text(encoding="utf-8"))
                    candidate = self.manifest_path.with_suffix(".json.tmp")
                    if candidate.exists() and hashlib.sha256(candidate.read_bytes()).hexdigest() == txn.get("sha256"):
                        self._load_path(candidate)
                        candidate.replace(self.manifest_path)
                    self.journal_path.unlink(missing_ok=True)
                except (OSError, ValueError, json.JSONDecodeError):
                    pass
            if self.manifest_path.exists():
                try:
                    return self._load_path(self.manifest_path)
                except (OSError, ValueError, json.JSONDecodeError):
                    pass
            if self.backup_path.exists():
                try:
                    backup = self._load_path(self.backup_path)
                    _atomic(self.manifest_path, json.dumps(backup, ensure_ascii=False, indent=2).encode("utf-8"))
                    return backup
                except (OSError, ValueError, json.JSONDecodeError):
                    raise ValueError("Основной и резервный индексы повреждены; фотографии сохранены для восстановления")
            if self.manifest_path.exists():
                raise ValueError("Индекс локальной библиотеки повреждён; фотографии сохранены для восстановления")
            return {"version": 2, "generation": 0, "sync": {}, "photos": []}

    def state(self):
        with self.lock:
            data = self._read()
            self._migrate_legacy_versions(data)
            sources = sorted({p.get("source_id") for p in data["photos"] if p.get("source_id")})
            photos=[]
            for item in data["photos"]:
                original=item.get("original")
                if original:
                    pair_key = self._pair_key(item["source_id"], item["number"])
                    active = data["active"].get(pair_key)
                    if active is None:
                        active = dict(original_sha256=original["sha256"], edit_sha256=None)
                    versions = self._all_version_records(item)
                    active_original = next((record for record in versions if record.get("kind") == "original" and
                                            record.get("sha256") == active.get("original_sha256")), None)
                    # Legacy migration preserves local edits as bound to their recorded base.
                    if active_original is None:
                        active_original = original
                    active_edit = next((record for record in versions if record.get("kind") == "edit" and
                                        record.get("sha256") == active.get("edit_sha256") and
                                        record.get("original_sha256") == active_original.get("sha256")), None)
                    common = dict(date=item.get("date"), source_id=item.get("source_id"), number=item.get("number"))
                    photos.append(dict(name=active_original["name"], size=active_original["size"],
                                       sha256=active_original["sha256"], kind="original", **common,
                                       id=self._photo_id(item["source_id"], active_original["name"], active_original["sha256"])))
                    if active_edit:
                        photos.append(dict(name=active_edit["name"], size=active_edit["size"],
                                           sha256=active_edit["sha256"], kind="edit",
                                           original_sha256=active_original["sha256"], **common,
                                           id=self._photo_id(item["source_id"], active_edit["name"], active_edit["sha256"])))
            photos.sort(key=lambda p: (p.get("source_id", ""), p.get("number", 0), p["name"].lower()))
            return dict(version=1, mode="library", folder=str(self.root),
                        photos=photos,
                        free=shutil.disk_usage(self.root).free if self.root.exists() else None,
                        sources=sources, library=dict(self.status_value))

    def _migrate_legacy_versions(self, data):
        data.setdefault("active", {})
        for item in data["photos"]:
            original = item.get("original")
            if not original:
                continue
            original["kind"] = "original"
            for edit in [*item.get("edits", []), item.get("local_edit")]:
                if edit:
                    edit["kind"] = "edit"
                    edit.setdefault("original_sha256", original["sha256"])
            key = self._pair_key(item["source_id"], item["number"])
            data["active"].setdefault(key, dict(original_sha256=original["sha256"],
                                                edit_sha256=(item.get("local_edit") or {}).get("sha256")))

    @staticmethod
    def _pair_key(source_id, number):
        return f"{source_id}:{number:06d}"

    @staticmethod
    def _photo_id(source_id, name, digest=""):
        return hashlib.sha256((source_id + "\0" + name + "\0" + digest).encode("utf-8")).hexdigest()

    @staticmethod
    def _all_version_records(item):
        """One traversal for active view, candidates, by-id reads and export."""
        pending, seen, records = [item], set(), []
        while pending:
            node = pending.pop()
            pending.extend(reversed(node.get("versions", [])))
            base = node.get("original") or {}
            for record in [base, *node.get("edits", []), node.get("local_edit")]:
                if not record:
                    continue
                clean = dict(record)
                clean["kind"] = "original" if record is base else "edit"
                if record is not base:
                    clean.setdefault("original_sha256", base["sha256"])
                key = (clean["kind"], clean.get("original_sha256"), clean["sha256"])
                if key not in seen:
                    records.append(clean)
                    seen.add(key)
        return records

    @staticmethod
    def _source_dir(source_id):
        return hashlib.sha256(source_id.encode("utf-8")).hexdigest()[:24]

    def set_root(self, root):
        with self.operation_lock, self.lock:
            if self.worker and self.worker.is_alive():
                raise Conflict("Нельзя менять папку во время актуализации")
            self.root = Path(root).expanduser().resolve()
            self.manifest_path = self.root / "library.json"
            self.backup_path = self.root / "library.json.bak"
            self.journal_path = self.root / "library.json.txn"
            self.operation_path = self.root / "library-operations.json"
            self.source_map_path = self.root / "sources.json"

    def source_for(self, source, snapshot):
        explicit = snapshot.get("source_id")
        if isinstance(explicit, str) and explicit:
            return explicit
        source_key = snapshot.get("source_key")
        if not isinstance(source_key, str) or not source_key:
            return None
        try:
            mapping = json.loads(self.source_map_path.read_text(encoding="utf-8"))
        except FileNotFoundError:
            mapping = {}
        if source_key not in mapping:
            mapping[source_key] = "source-" + uuid.uuid4().hex
            self.root.mkdir(parents=True, exist_ok=True)
            _atomic(self.source_map_path, json.dumps(mapping, ensure_ascii=False).encode("utf-8"))
        return mapping[source_key]

    def open_edit(self, name, data):
      with self.operation_lock:
        return self._open_edit(name, data)

    def _open_edit(self, name, data):
        raw = bytes(data)
        if not 0 < len(raw) <= MAX_BYTES or not raw.startswith(b"\xff\xd8") or not raw.endswith(b"\xff\xd9"):
            raise ValueError("Повреждённый JPEG")
        digest = hashlib.sha256(raw).hexdigest()
        with self.operation_lock, self.lock:
          index = self._read()
          for item in index["photos"]:
            original = item.get("original", {})
            active = index.get("active", {}).get(self._pair_key(item["source_id"], item["number"]), {})
            selected_original = next((r for r in self._all_version_records(item) if r.get("kind") == "original" and
                                      r.get("sha256") == active.get("original_sha256")), original)
            if (name == self._photo_id(item["source_id"], selected_original.get("name", ""), selected_original.get("sha256", "")) or
                    selected_original.get("name", "").lower() == name.lower()):
                source = self._source_dir(item["source_id"])
                rel = Path("photos") / source / f"{item['number']:06d}_EDIT_{digest[:12]}.JPG"
                dest = self.root / rel
                dest.parent.mkdir(parents=True, exist_ok=True)
                _atomic(dest, raw)
                edit_record = dict(name=f"MYLO_{item['number']:06d}_EDIT_0001.JPG",
                                          size=len(raw), sha256=digest,
                                          path=str(rel).replace("\\", "/"), kind="edit",
                                          original_sha256=selected_original["sha256"])
                pair = index.setdefault("active", {}).setdefault(self._pair_key(item["source_id"], item["number"]),
                    dict(original_sha256=selected_original["sha256"], edit_sha256=None))
                pair["edit_sha256"] = digest
                if not any(r.get("original_sha256") == selected_original["sha256"] and
                           r["sha256"] == digest for r in self._all_version_records(item)):
                    item.setdefault("edits", []).append(edit_record)
                item["local_edit"] = edit_record
                self._save(index)
                return {"ok": True, "sha256": digest}
        raise FileNotFoundError

    def conflicts(self):
        with self.operation_lock:
            data = self._read()
            groups = {}
            for item in data["photos"]:
                if item.get("conflicts") or item.get("pending_conflicts"):
                    key = (item["source_id"], item["number"])
                    groups.setdefault(key, []).append(item)
            result = []
            for (source_id, number), versions in groups.items():
                item = versions[0]
                candidates = self._conflict_candidates(data, item)
                active = data["active"].get(self._pair_key(source_id, number))
                fingerprint = self._conflict_fingerprint(source_id, number,
                                                         [active, item.get("last_observed"), candidates])
                result.append({"source_id": source_id, "number": number,
                               "revision": fingerprint,
                               "active": data["active"].get(self._pair_key(source_id, number)),
                               "candidates": candidates})
            return result

    @staticmethod
    def _conflict_fingerprint(source_id, number, candidates):
        payload = json.dumps([source_id, number, candidates], sort_keys=True, separators=(",", ":"))
        return hashlib.sha256(payload.encode()).hexdigest()

    def resolve(self, source_id, number, revision, original_sha256=None, edit_sha256=None, chosen_sha256=None):
        with self.operation_lock:
            data = self._read()
            group = [item for item in data["photos"] if item.get("source_id") == source_id
                     and item.get("number") == number]
            if not group:
                raise FileNotFoundError("Версия конфликта изменилась")
            item = group[-1]
            conflict_entry = next((entry for entry in self.conflicts()
                                   if entry["source_id"] == source_id and entry["number"] == number), None)
            if not conflict_entry:
                raise Conflict("Конфликт уже разрешён")
            current_revision = conflict_entry["revision"]
            if revision != current_revision:
                raise Conflict("Список версий изменился; обновите конфликт перед выбором")
            for record in [r for version in group for r in self._all_version_records(version)]:
                path = self._safe_path(record["path"])
                if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != record["sha256"]:
                    raise OSError("Кандидат изменился или отсутствует; выбор не сохранён")
            if chosen_sha256:
                chosen = next((r for r in self._all_version_records(item) if r.get("sha256") == chosen_sha256), None)
                if not chosen:
                    raise ValueError("Выбранная версия отсутствует")
                if chosen.get("kind") == "edit":
                    original_sha256, edit_sha256 = chosen.get("original_sha256"), chosen["sha256"]
                else:
                    original_sha256, edit_sha256 = chosen["sha256"], None
            original = next((r for r in self._all_version_records(item) if r.get("kind") == "original" and
                             r.get("sha256") == original_sha256), None)
            if original is None:
                raise ValueError("Выбранный оригинал отсутствует")
            if edit_sha256 is not None and not any(r.get("kind") == "edit" and r.get("sha256") == edit_sha256 and
                                                   r.get("original_sha256") == original_sha256
                                                    for r in self._all_version_records(item)):
                raise ValueError("Выбранная обработка относится к другой версии оригинала")
            pair = dict(original_sha256=original_sha256, edit_sha256=edit_sha256)
            data.setdefault("active", {})[self._pair_key(source_id, number)] = pair
            for version in group:
                version["conflicts"] = []
                version["pending_conflicts"] = []
            self._save(data)
            return {"ok": True, "source_id": source_id, "number": number,
                    "original_sha256": original_sha256, "edit_sha256": edit_sha256}

    def _conflict_candidates(self, data, item):
        versions = [p for p in data["photos"] if p.get("source_id") == item["source_id"] and
                    p.get("number") == item["number"]]
        records = [r for version in versions for r in self._all_version_records(version)]
        verified = []
        for record in records:
            path = self._safe_path(record["path"])
            try:
                raw = path.read_bytes()
            except OSError:
                continue
            if hashlib.sha256(raw).hexdigest() == record["sha256"]:
                verified.append({"sha256": record["sha256"], "name": record["name"],
                    "kind": record.get("kind", "edit" if "_EDIT_" in record.get("name", "") else "original"),
                    "original_sha256": record.get("original_sha256"),
                    "thumbnail": record.get("thumbnail"), "size": len(raw),
                    "id": self._photo_id(item["source_id"], record["name"], record["sha256"])})
        originals = {r["sha256"]: r for r in verified if r["kind"] == "original"}
        edits = [r for r in verified if r["kind"] == "edit"]
        return [dict(original=original, edits=[edit for edit in edits if edit.get("original_sha256") == digest])
                for digest, original in originals.items()]

    def sync(self, source, snapshot=None):
        """Idempotently stage and index one virtual remote snapshot; never deletes blobs."""
        with self.operation_lock:
            if snapshot is None:
                snapshot = source.state()
            if snapshot.get("_catalog_v1"):
                if not getattr(source, "catalog_snapshot_matches_token", lambda value: False)(snapshot):
                    return {"error": "Каталог или USB-сеанс изменился. Получите новый список.",
                            "source_id": snapshot.get("source_id")}
            if snapshot.get("_catalog_v1"):
                if not getattr(source, "catalog_snapshot_is_current", lambda value: False)(snapshot):
                    return {"error": "Каталог или USB-сеанс изменился. Получите новый список.",
                            "source_id": snapshot.get("source_id")}
                self._active_catalog_snapshot = snapshot
            source_id = self.source_for(source, snapshot) or self.pending_source_id
            if not source_id:
                raise ValueError("Задайте source_id для виртуального источника")
            current_generation = getattr(source, "session_generation", None)
            if (current_generation is not None and self.pending_source_id == source_id and
                    self.pending_source_generation is not None and current_generation != self.pending_source_generation):
                raise ValueError("USB-сеанс изменился. Получите новый каталог перед повторным импортом.")
            if self.pending_source_generation is None:
                self.pending_source_generation = current_generation
            data = self._read()
            self._migrate_legacy_versions(data)
            cursor = data.setdefault("sync", {}).get(source_id)
            remote_hash = self._snapshot_hash(snapshot)
            self._current_remote_hash = remote_hash
            op_id = hashlib.sha256((source_id + remote_hash).encode()).hexdigest()
            operations = {}
            if self.operation_path.exists():
                operations = json.loads(self.operation_path.read_text(encoding="utf-8"))
            if operations.get(op_id, {}).get("phase") == "committed" and cursor == remote_hash and not any(
                    item.get("source_id") == source_id and (item.get("conflicts") or item.get("pending_conflicts")) for item in data["photos"]):
                try:
                    if snapshot.get("_catalog_v1"):
                        checker = getattr(source, "catalog_check_snapshot", None)
                        if not callable(checker):
                            raise OSError("Нет проверки исходного снимка каталога")
                        checker(snapshot)
                    elif bool(getattr(source, "catalog_fast_enabled", lambda: False)()):
                        source.catalog_check()
                    self._verify_snapshot_blobs(source_id, snapshot, data)
                except Exception as exc:
                    self._sync_owns_final_check = False
                    return dict(operation_id=op_id, resumed=False, unchanged=False, error=str(exc), source_id=source_id)
                self._sync_owns_final_check = False
                return dict(operation_id=op_id, resumed=False, unchanged=True, source_id=source_id)
            self._last_group_check_source = None
            self._checks_this_sync = 0
            self._check_phase = "groups"
            operations[op_id] = dict(source_id=source_id, remote_sha256=remote_hash, phase="staging")
            _atomic(self.operation_path, json.dumps(operations, indent=2).encode())
            self.pending_source_id = source_id
            if not self.pending_source_generation:
                self.pending_source_generation = current_generation
            self.resume_source = source
            self.pending_operation_id = op_id
            self.cancelled.clear()
            self.status_value.update(error=None, cancelled=False)
            self.status_value["running"] = True
            self._sync_owns_final_check = True
            try:
                self._run_locked(source, snapshot)
            finally:
                self._sync_owns_final_check = False
            if self.status_value.get("error"):
                return dict(operation_id=op_id, resumed=True, error=self.status_value["error"], source_id=source_id)
            if self.status_value.get("cancelled"):
                operations[op_id]["phase"] = "cancelled"
                _atomic(self.operation_path, json.dumps(operations, indent=2).encode())
                return dict(operation_id=op_id, resumed=True, cancelled=True, source_id=source_id)
            # A cancellation can arrive while the final payload is being staged.
            # Do not advance the cursor just because the import loop has ended.
            if self.cancelled.is_set():
                self._set_status(running=False, cancelled=True)
                operations[op_id]["phase"] = "cancelled"
                _atomic(self.operation_path, json.dumps(operations, indent=2).encode())
                return dict(operation_id=op_id, resumed=True, cancelled=True, source_id=source_id)
            data = self._read()
            if self._status_has_unresolved(data, source_id):
                return dict(operation_id=op_id, resumed=True, unchanged=False, conflicts=True, source_id=source_id)
            try:
                if snapshot.get("_catalog_v1"):
                    self._sync_owns_final_check = True
                    checker = getattr(source, "catalog_check_snapshot", None)
                    if not callable(checker):
                        raise OSError("Нет проверки исходного снимка каталога")
                    checker(snapshot)
                elif bool(getattr(source, "catalog_fast_enabled", lambda: False)()):
                    source.catalog_check()
                self._check_phase = "final"
                self._verify_snapshot_blobs(source_id, snapshot, data)
            except Exception as exc:
                self._sync_owns_final_check = False
                return dict(operation_id=op_id, resumed=True, unchanged=False, error=str(exc), source_id=source_id)
            data.setdefault("sync", {})[source_id] = remote_hash
            self._save(data)
            operations[op_id]["phase"] = "committed"
            _atomic(self.operation_path, json.dumps(operations, indent=2).encode())
            self.resume_source = None
            self.pending_operation_id = None
            self._last_group_check_source = None
            self._checks_this_sync = 0
            self._check_phase = "groups"
            self._sync_owns_final_check = False
            return dict(operation_id=op_id, resumed=cursor != remote_hash, unchanged=False, source_id=source_id)

    @staticmethod
    def _validate_import_snapshot(source, snapshot):
        validator = getattr(source, "catalog_validate_snapshot", None)
        if not callable(validator):
            raise OSError("USB-сеанс каталога завершился до итоговой проверки")
        validator(snapshot)

    @staticmethod
    def _snapshot_hash(snapshot):
        remote = sorted((p["name"], p.get("sha256"), p.get("size"), p.get("date"))
                        for p in snapshot.get("photos", []))
        groups = {}
        for photo in snapshot.get("photos", []):
            match = re.fullmatch(r"MYLO_(\d{6})(?:_EDIT_\d{4})?\.JPG", photo.get("name", ""), re.I)
            if match:
                groups.setdefault(match.group(1), []).append(
                    (photo["name"], photo.get("sha256"), photo.get("size"), photo.get("date")))
        remote.append(sorted((number, tuple(sorted(members))) for number, members in groups.items()))
        return hashlib.sha256(json.dumps(remote, separators=(",", ":")).encode()).hexdigest()

    @staticmethod
    def _snapshot_index(snapshot):
        """Build the lookup used by identity and per-file checks exactly once."""
        by_name = {}
        for photo in snapshot.get("photos", []):
            key = photo["name"].casefold()
            if key in by_name:
                raise ValueError("Повторяется имя в каталоге камеры")
            by_name[key] = photo
        signature = Counter((photo["name"], photo.get("sha256"), photo.get("size"))
                            for photo in snapshot.get("photos", []))
        return signature, by_name

    def _matching_pending_sync(self, source, snapshot=None):
        """Return only a journaled sync for this exact source and current snapshot."""
        if snapshot is None:
            snapshot = source.state()
        source_id = self.source_for(source, snapshot)
        if not source_id or not self.operation_path.exists():
            return None
        remote_hash = self._snapshot_hash(snapshot)
        operation_id = hashlib.sha256((source_id + remote_hash).encode()).hexdigest()
        try:
            operations = json.loads(self.operation_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return None
        operation = operations.get(operation_id)
        if (operation and operation.get("source_id") == source_id and
                operation.get("remote_sha256") == remote_hash and
                operation.get("phase") in ("staging", "cancelled")):
            return operation_id
        return None

    @staticmethod
    def _status_has_unresolved(data, source_id):
        return any(item.get("source_id") == source_id and (item.get("conflicts") or item.get("pending_conflicts"))
                   for item in data["photos"])

    def _verify_snapshot_blobs(self, source_id, snapshot, data):
        for meta in snapshot.get("photos", []):
            match = re.fullmatch(r"MYLO_(\d{6})(?:_EDIT_(\d{4}))?\.JPG", meta.get("name", ""), re.I)
            if not match:
                continue
            number = int(match.group(1))
            known = [r for item in data["photos"] if item.get("source_id") == source_id and item.get("number") == number
                     for r in self._all_version_records(item) if r.get("name", "").lower() == meta["name"].lower() and
                     (not meta.get("sha256") or r.get("sha256") == meta["sha256"])]
            if not known:
                raise OSError(f"Файл {meta['name']} отсутствует в проверенной локальной версии")
            for record in known:
                path = self._safe_path(record["path"])
                if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != record["sha256"]:
                    raise OSError(f"Локальная копия {meta['name']} отсутствует или повреждена")

    def resume_sync(self, operation_id=None, snapshot=None):
        with self.operation_lock:
            if snapshot is None:
                snapshot = self._captured_resume_snapshot
            if operation_id is not None:
                operations = json.loads(self.operation_path.read_text(encoding="utf-8"))
                pending = operations.get(operation_id)
                if pending is None or pending.get("phase") not in ("staging", "cancelled"):
                    raise ValueError("Незавершённая операция синхронизации не найдена")
                source = getattr(self, "source", None)
                if source is None:
                    raise ValueError("Подключите тот же виртуальный источник для возобновления")
                snapshot = source.state() if snapshot is None else snapshot
                attached_source_id = self.source_for(source, snapshot)
                if (attached_source_id != pending.get("source_id") or
                        self._snapshot_hash(snapshot) != pending.get("remote_sha256")):
                    raise ValueError("Источник или снимок изменился; незавершённый обмен сохранён")
                self.resume_source = source
                self.pending_source_id = attached_source_id
                self.pending_operation_id = operation_id
            elif self.resume_source is None:
                if not self.operation_path.exists():
                    raise ValueError("Нет незавершённого обмена для возобновления")
                operations = json.loads(self.operation_path.read_text(encoding="utf-8"))
                pending = next((op for op in reversed(list(operations.values()))
                                if op.get("phase") in ("staging", "cancelled")), None)
                if pending is None:
                    raise ValueError("Нет незавершённого обмена для возобновления")
                source = getattr(self, "source", None)
                if source is None:
                    raise ValueError("Подключите тот же виртуальный источник для возобновления")
                self.resume_source = source
                self.pending_source_id = pending["source_id"]
                self.pending_operation_id = hashlib.sha256(
                    (pending["source_id"] + pending["remote_sha256"]).encode()).hexdigest()
            operations = json.loads(self.operation_path.read_text(encoding="utf-8"))
            operation = operations.get(self.pending_operation_id)
            if operation is None or operation.get("phase") not in ("staging", "cancelled"):
                raise ValueError("Незавершённая операция синхронизации не найдена")
            snapshot = self.resume_source.state() if snapshot is None else snapshot
            attached_source_id = self.source_for(self.resume_source, snapshot)
            if attached_source_id != operation.get("source_id"):
                raise ValueError("Подключён другой источник; возобновление отклонено")
            return self.sync(self.resume_source, snapshot=snapshot)

    def has_pending_sync(self):
        if self.resume_source is not None:
            return True
        if not self.operation_path.exists():
            return False
        try:
            operations = json.loads(self.operation_path.read_text(encoding="utf-8"))
            return any(operation.get("phase") in ("staging", "cancelled")
                       for operation in operations.values())
        except (OSError, ValueError, AttributeError):
            return False

    def resolve_and_resume(self, source_id, number, revision, original_sha256=None, edit_sha256=None, chosen_sha256=None):
        with self.operation_lock:
            self.resolve(source_id, number, revision, original_sha256, edit_sha256, chosen_sha256)
            return self.resume_sync()

    def resolve_and_continue(self, source_id, number, revision, original_sha256=None,
                             edit_sha256=None, chosen_sha256=None):
        """Resolve first; resume only an exactly matching journaled virtual sync."""
        with self.operation_lock:
            source = getattr(self, "source", None)
            discovery_error = None
            connected_source_id = None
            snapshot = None
            if source is not None:
                try:
                    snapshot = source.state()
                    connected_source_id = self.source_for(source, snapshot)
                except Exception as exc:
                    discovery_error = str(exc)
            operation_id = None
            is_virtual_source = source is not None and source.__class__.__name__ in (
                "VirtualSource", "SimulatedSource")
            if (discovery_error is None and is_virtual_source and
                    connected_source_id == source_id):
                try:
                    operation_id = self._matching_pending_sync(source, snapshot=snapshot)
                except Exception as exc:
                    operation_id = None
                    discovery_error = str(exc)
            resolution = self.resolve(source_id, number, revision, original_sha256,
                                      edit_sha256, chosen_sha256)
            result = {"resolved": resolution, "sync": {"attempted": False,
                      "pending": self.has_pending_sync()}}
            if discovery_error is not None:
                result["sync"] = {"attempted": True, "ok": False,
                                  "error": discovery_error, "pending": self.has_pending_sync()}
                return result
            if operation_id is None:
                return result
            try:
                self._captured_resume_snapshot = snapshot
                try:
                    resumed = self.resume_sync(operation_id)
                finally:
                    self._captured_resume_snapshot = None
                result["sync"] = {"attempted": True, "ok": not any(
                    resumed.get(key) for key in ("error", "cancelled", "conflicts")),
                    "result": resumed, "pending": self.has_pending_sync()}
            except Exception as exc:
                result["sync"] = {"attempted": True, "ok": False, "error": str(exc),
                                  "pending": self.has_pending_sync()}
            return result

    def export_bundle(self):
        out = BytesIO()
        with ZipFile(out, "w", ZIP_STORED) as archive:
            index = self._read()
            archive.writestr("library.json", self.manifest_path.read_bytes())
            exported = set()
            for item in index["photos"]:
                for record in self._all_version_records(item):
                    if record["path"] in exported:
                        continue
                    exported.add(record["path"])
                    if record:
                        raw = self._safe_path(record["path"]).read_bytes()
                        if hashlib.sha256(raw).hexdigest() != record["sha256"]:
                            raise OSError("Локальная копия повреждена")
                        archive.writestr(record["path"], raw)
        return out.getvalue()

    def _save(self, data):
        with self.lock:
            self.root.mkdir(parents=True, exist_ok=True)
            data["version"] = 2
            data["generation"] = int(data.get("generation", 0)) + 1
            encoded = json.dumps(data, ensure_ascii=False, indent=2).encode("utf-8")
            tmp = self.manifest_path.with_suffix(".json.tmp")
            with tmp.open("wb") as stream:
                stream.write(encoded); stream.flush(); os.fsync(stream.fileno())
            if self.manifest_path.exists():
                try:
                    self._load_path(self.manifest_path)
                    _atomic(self.backup_path, self.manifest_path.read_bytes())
                except (OSError, ValueError, json.JSONDecodeError):
                    if not self.backup_path.exists():
                        raise ValueError("Не удалось сохранить резервную копию индекса")
            txn = json.dumps({"sha256": hashlib.sha256(encoded).hexdigest(),
                              "generation": data["generation"]}).encode("utf-8")
            _atomic(self.journal_path, txn)
            tmp.replace(self.manifest_path)
            self.journal_path.unlink(missing_ok=True)
            shutil.copy2(self.manifest_path, self.backup_path)

    def photo(self, name):
        data = self._read()
        for item in data["photos"]:
            active = data.get("active", {}).get(self._pair_key(item["source_id"], item["number"]), {})
            records = self._all_version_records(item)
            active_original = active.get("original_sha256") or item.get("original", {}).get("sha256")
            active_edit = active.get("edit_sha256")
            candidates = [r for r in records if r.get("sha256") == active_original or
                          (r.get("sha256") == active_edit and r.get("original_sha256") == active_original)]
            # Exact IDs may address archived blobs, filenames resolve only the active pair.
            if not NAME.fullmatch(name):
                candidates = [r for r in records if self._photo_id(item.get("source_id", ""), r.get("name", ""), r.get("sha256", "")) == name]
            else:
                candidates = [r for r in candidates if r.get("name", "").lower() == name.lower()]
            for candidate in candidates:
                if candidate and (candidate.get("name") == name or
                                  self._photo_id(item.get("source_id", ""), candidate.get("name", ""), candidate.get("sha256", "")) == name):
                    path = self._safe_path(candidate["path"])
                    raw = path.read_bytes()
                    if hashlib.sha256(raw).hexdigest() != candidate["sha256"]:
                        raise OSError("Локальная копия повреждена")
                    return raw
        raise FileNotFoundError

    def thumbnail(self, name):
        index = self._read()
        for item in index["photos"]:
            active = index.get("active", {}).get(self._pair_key(item["source_id"], item["number"]), {})
            original = next((r for r in self._all_version_records(item) if r.get("kind") == "original" and
                             r.get("sha256") == active.get("original_sha256")), item.get("original") or {})
            if original.get("name") == name or self._photo_id(item.get("source_id", ""), original.get("name", ""), original.get("sha256", "")) == name:
                path = original.get("thumbnail")
                if path:
                    return self._safe_path(path).read_bytes()
        return thumbnail(self.photo(name))

    def _set_status(self, **values):
        with self.lock:
            self.status_value.update(values)

    def cancel(self):
        self.cancelled.set()

    def update(self, source):
        with self.lock:
            if self.worker and self.worker.is_alive():
                raise Conflict("Актуализация уже выполняется")
            self.cancelled.clear()
            self.status_value.update(running=True, done=0, total=0, error=None,
                                     cancelled=False, source_id=None)
            self.root.mkdir(parents=True, exist_ok=True)
            if not os.access(self.root, os.W_OK):
                raise PermissionError("Нет доступа на запись в папку библиотеки")
            try:
                probe = self.root / ".mylo-write-check"
                probe.write_bytes(b"")
                probe.unlink()
            except OSError as exc:
                raise PermissionError("Нет доступа на запись в папку библиотеки") from exc
            self.worker = Thread(target=self._run, args=(source,), daemon=True)
            self.worker.start()

    def _run(self, source):
        with self.operation_lock:
            self._sync_owns_final_check = False
            self._run_locked(source)

    def _merge_group(self, data, source, source_id, number, group, item_lookup=None,
                     thumbnail_cache=None, expected_generation=None,
                     expected_source_identity=None, expected_snapshot_signature=None):
        """Keep one history per frame. Remote observation never implies user choice."""
        key = self._pair_key(source_id, number)
        item = item_lookup.get(key) if item_lookup is not None else next(
            (p for p in data["photos"] if p["source_id"] == source_id
             and p["number"] == number), None)
        item_original = json.loads(json.dumps(item)) if item is not None else None
        records = self._all_version_records(item) if item else []
        folder = Path("photos") / self._source_dir(source_id)
        group_created = []
        group_staged = []
        fast_catalog = bool(getattr(source, "catalog_fast_enabled", lambda: False)())

        def receive(meta, parent=None):
            kind = "edit" if parent else "original"
            sha = meta.get("sha256")
            for r in records:
                if (r["kind"], r.get("original_sha256"), r["sha256"]) == (kind, parent, sha):
                    path = self._safe_path(r["path"])
                    if path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == sha:
                        return r
            temp_path = None
            if hasattr(source, "photo_to"):
                import tempfile
                fd, temp_name = tempfile.mkstemp(prefix=".mylo-usb-", suffix=".partial", dir=self.root)
                os.close(fd)
                temp_path = Path(temp_name)
                try:
                    with temp_path.open("w+b") as staged:
                        # Bind transport reads to the source represented by the
                        # current listing. MYL1 cannot attest card identity, so
                        # a changed/unknown listing aborts before publication.
                        generation = getattr(source, "session_generation", None)
                        if generation is not None and not fast_catalog:
                            if expected_generation is None or generation != expected_generation:
                                raise OSError("USB-сеанс или ID источника изменились. Получите каталог заново.")
                            before = source.state()
                            if getattr(source, "session_generation", None) != expected_generation:
                                raise OSError("USB-сеанс изменился при проверке каталога. Получите каталог заново.")
                            before_id = self.source_for(source, before)
                            if before_id != expected_source_identity:
                                raise OSError("Идентификатор источника исчез или изменился. Обновите каталог.")
                            before_listing, before_index = self._snapshot_index(before)
                            if before_listing != expected_snapshot_signature:
                                raise OSError("Каталог изменился относительно исходного снимка. Получите список заново.")
                            expected_listing = before_listing
                            expected_entry = before_index.get(meta["name"].casefold())
                            if expected_entry is None or expected_entry.get("size") != meta.get("size"):
                                raise OSError("Каталог изменился. Обновите список перед повторным импортом.")
                            expected_sha = meta.get("sha256")
                            if expected_sha and expected_entry.get("sha256") != expected_sha:
                                raise OSError("Хеш каталога изменился. Обновите список перед повторным импортом.")
                        elif not fast_catalog:
                            before = source.state()
                            before_id = self.source_for(source, before)
                            if before_id != expected_source_identity:
                                raise OSError("Идентификатор источника исчез или изменился. Обновите каталог.")
                            before_listing, before_index = self._snapshot_index(before)
                            if before_listing != expected_snapshot_signature:
                                raise OSError("Каталог изменился относительно исходного снимка. Получите список заново.")
                            expected_listing = before_listing
                            expected_entry = before_index.get(meta["name"].casefold())
                            if expected_entry is None or expected_entry.get("size") != meta.get("size"):
                                raise OSError("Каталог изменился. Обновите список перед повторным импортом.")
                            expected_sha = meta.get("sha256")
                            if expected_sha and expected_entry.get("sha256") != expected_sha:
                                raise OSError("Хеш каталога изменился. Обновите список перед повторным импортом.")
                        if fast_catalog:
                            received = source.catalog_photo_to(meta["name"], meta["sha256"], staged, cancel=self.cancelled)
                        else:
                            received = source.photo_to(meta["name"], staged, cancel=self.cancelled)
                        if generation is not None and not fast_catalog:
                            if getattr(source, "session_generation", None) != generation:
                                raise OSError("USB-сеанс изменился во время чтения. Обновите каталог.")
                            after = source.state()
                            if getattr(source, "session_generation", None) != expected_generation:
                                raise OSError("USB-сеанс изменился при финальной проверке. Получите новый каталог.")
                            after_id = self.source_for(source, after)
                            after_index = {entry["name"].casefold(): entry for entry in after.get("photos", [])}
                            after_listing = Counter((entry["name"], entry.get("sha256"), entry.get("size"))
                                                    for entry in after.get("photos", []))
                            after_entry = after_index.get(meta["name"].casefold())
                            if (after_id != expected_source_identity or
                                    after_listing != expected_listing or after_entry is None):
                                raise OSError("ID источника изменился во время чтения. Обновите каталог.")
                        elif not fast_catalog:
                            after = source.state()
                            after_id = self.source_for(source, after)
                            after_index = {entry["name"].casefold(): entry for entry in after.get("photos", [])}
                            after_listing = Counter((entry["name"], entry.get("sha256"), entry.get("size"))
                                                    for entry in after.get("photos", []))
                            after_entry = after_index.get(meta["name"].casefold())
                            if (after_id != expected_source_identity or
                                    after_listing != expected_listing or after_entry is None):
                                raise OSError("Источник или каталог изменился во время чтения. Обновите список.")
                        staged.seek(0)
                        digest_state = hashlib.sha256()
                        while True:
                            chunk = staged.read(64 * 1024)
                            if not chunk:
                                break
                            digest_state.update(chunk)
                        digest = digest_state.hexdigest()
                        if ((sha and digest != sha) or received != meta.get("size") or
                                staged.seek(0, os.SEEK_END) != meta.get("size")):
                            raise OSError("Неверные размер или контрольная сумма JPEG")
                        staged.seek(0)
                        # Force a complete decode while the only copy is still
                        # private. Pillow verify() catches damaged entropy data
                        # that size/SHA metadata alone cannot establish.
                        with Image.open(staged, formats=["JPEG"]) as decoded:
                            if decoded.width * decoded.height > 16_000_000:
                                raise ValueError("Снимок слишком большой")
                            decoded.load()
                            thumb_bytes = thumbnail_image(decoded) if not parent else None
                        staged.seek(0)
                        # Keep validated bytes private until the complete group
                        # has been read and its catalog check has succeeded.
                        if (generation is not None and not fast_catalog and
                                getattr(source, "session_generation", None) != expected_generation):
                            raise OSError("USB-сеанс изменился перед публикацией. Получите новый каталог.")
                        rel = folder / f"{number:06d}_{digest}.JPG"
                        # Hold a second private staging file for group-level
                        # authorization and publication after every member passed.
                        group_fd, group_name = tempfile.mkstemp(prefix=".mylo-group-", suffix=".partial", dir=self.root)
                        with os.fdopen(group_fd, "wb") as held:
                            staged.seek(0)
                            shutil.copyfileobj(staged, held, 64 * 1024)
                            held.flush(); os.fsync(held.fileno())
                        group_staged.append((Path(group_name), rel, digest, thumb_bytes if not parent else None))
                finally:
                    temp_path.unlink(missing_ok=True)
                rec = dict(name=meta["name"], sha256=digest, size=received, kind=kind, path=rel.as_posix())
                if parent:
                    rec["original_sha256"] = parent
                else:
                    thumb = rel.with_name(rel.stem + "_THUMB.JPG")
                    rec["thumbnail"] = thumb.as_posix()
                    if thumbnail_cache is not None:
                        thumbnail_cache[digest] = thumb_bytes
                return rec
            raw = source.photo(meta["name"])
            digest = hashlib.sha256(raw).hexdigest()
            if (sha and digest != sha) or len(raw) != meta.get("size", len(raw)):
                raise OSError("Неверные размер или контрольная сумма JPEG")
            # Legacy in-memory sources get identical decode-before-publish semantics.
            with Image.open(BytesIO(raw), formats=["JPEG"]) as decoded:
                if decoded.width * decoded.height > 16_000_000:
                    raise ValueError("Снимок слишком большой")
                decoded.load()
                thumb_bytes = thumbnail_image(decoded) if not parent else None
            rel = folder / f"{number:06d}_{digest}.JPG"
            dest = self.root / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            _atomic(dest, raw)
            group_created.append(dest)
            rec = dict(name=meta["name"], sha256=digest, size=len(raw), kind=kind, path=rel.as_posix())
            if parent:
                rec["original_sha256"] = parent
            else:
                thumb = rel.with_name(rel.stem + "_THUMB.JPG")
                _atomic(self.root / thumb, thumb_bytes)
                group_created.append(self.root / thumb)
                if thumbnail_cache is not None:
                    thumbnail_cache[digest] = thumb_bytes
                rec["thumbnail"] = thumb.as_posix()
            return rec

        try:
            base = receive(group["original"])
            digest = base["sha256"]
            edits = [receive(meta, digest) for meta in group["edits"]]
            if fast_catalog:
                active_catalog = getattr(self, "_active_catalog_snapshot", None)
                if active_catalog is None:
                    raise OSError("Снимок каталога больше не действует")
                source.catalog_validate_snapshot(active_catalog)
                self._last_group_check_source = source_id
                self._active_group_check_source = source_id
                self._checks_this_sync = getattr(self, "_checks_this_sync", 0) + 1
            for held_path, rel, held_digest, thumb_bytes in group_staged:
                dest = self.root / rel
                dest.parent.mkdir(parents=True, exist_ok=True)
                if dest.exists():
                    if hashlib.sha256(dest.read_bytes()).hexdigest() != held_digest:
                        raise OSError("Конфликт содержимого в адресе фотографии")
                else:
                    os.replace(held_path, dest)
                    group_created.append(dest)
                if thumb_bytes is not None:
                    thumb_path = dest.with_name(dest.stem + "_THUMB.JPG")
                    if not thumb_path.exists():
                        _atomic(thumb_path, thumb_bytes)
                        group_created.append(thumb_path)
        except Exception:
            if item_original is not None:
                item.clear()
                item.update(item_original)
            elif item is not None:
                data["photos"].remove(item)
                if item_lookup is not None:
                    item_lookup.pop(key, None)
            for path in reversed(group_created):
                path.unlink(missing_ok=True)
            raise
        finally:
            for held_path, _, _, _ in group_staged:
                held_path.unlink(missing_ok=True)
        incoming = sorted({r["sha256"] for r in edits})
        remote_members = sorted(([r["name"], r["sha256"], r["size"]]
                                 for r in [base, *edits]), key=lambda member: tuple(member))
        remote = dict(original_sha256=digest, edits=incoming,
                      date=group["original"].get("date"), members=remote_members)
        if not item:
            item = dict(source_id=source_id, number=number, original=base, edits=[],
                        date=group["original"].get("date"), conflicts=[], recipe=None, edit=None)
            data["photos"].append(item)
            if item_lookup is not None:
                item_lookup[key] = item
        pair = data["active"].setdefault(key, dict(original_sha256=digest, edit_sha256=None))
        known_bases = {r["sha256"] for r in records if r["kind"] == "original"}
        if records and digest not in known_bases:
            item.setdefault("versions", []).append(dict(original=base, edits=[], date=group["original"].get("date")))
        known_edits = {r["sha256"] for r in records if r.get("original_sha256") == digest}
        for edit in edits:
            if edit["sha256"] not in known_edits:
                item["edits"].append(edit)
                known_edits.add(edit["sha256"])
        # Replaying a source after explicit resolution must not change the selected pair.
        previous = item.get("last_observed")
        # Legacy manifests predate the group member signature. Treat only a
        # structurally equivalent previous observation as unchanged; absent
        # members trigger normal conflict analysis rather than hiding drift.
        comparable_previous = previous
        if isinstance(previous, dict) and "members" in previous:
            comparable_previous = dict(previous, members=sorted(
                ([member[0], member[1], member[2]] for member in previous["members"]),
                key=lambda member: tuple(member)))
        if comparable_previous == remote:
            if item.get("date") != group["original"].get("date"):
                item["date"] = group["original"].get("date")
            item["date"] = group["original"].get("date")
            return
        item["last_observed"] = remote
        item["date"] = group["original"].get("date")
        changed_base = pair["original_sha256"] != digest
        local = pair.get("edit_sha256")
        divergent = bool(incoming and local and local not in incoming)
        if changed_base or divergent or len(group["edits"]) > 1:
            item["conflicts"] = [dict(kind="source-changed" if changed_base else "edit-changed",
                                      incoming_sha256=digest, edits=incoming)]
            data.setdefault("sync", {}).pop(source_id, None)
        elif not item.get("conflicts") and not item.get("pending_conflicts"):
            if incoming:
                pair["edit_sha256"] = incoming[0]
            elif previous and local in previous["edits"] and not item.get("local_edit"):
                pair["edit_sha256"] = None

    def _run_locked(self, source, snapshot=None):
        data = None
        source_id = None
        try:
            if snapshot is None:
                snapshot = source.state()
                active_snapshot = snapshot
            else:
                active_snapshot = snapshot
            self._active_catalog_snapshot = active_snapshot if active_snapshot.get("_catalog_v1") else None
            snapshot_generation = getattr(source, "session_generation", None)
            if self._active_catalog_snapshot is not None:
                if active_snapshot.get("_catalog_session_generation") != snapshot_generation:
                    raise ValueError("Переданный снимок каталога устарел или относится к другому сеансу")
            source_identity = self.source_for(source, snapshot)
            source_id = source_identity
            if not isinstance(source_id, str) or not source_id:
                # A volatile pending ID is not evidence that an unidentifiable
                # MYL1 medium survived a disconnect. Isolate every fresh listing
                # unless the source supplies a stable ID or source_key.
                if self._read()["photos"]:
                    raise ValueError("Камера не передаёт ID карты. Невозможно доказать, что это прежний источник.")
                source_id = "unknown-" + uuid.uuid4().hex
                self.pending_source_id = source_id
                self.pending_source_generation = snapshot_generation
            else:
                if self.pending_source_id != source_id:
                    self.pending_source_generation = snapshot_generation
                self.pending_source_id = source_id
            photos = snapshot.get("photos", [])
            required = sum(p.get("size", 0) for p in photos if type(p.get("size")) is int)
            self.root.mkdir(parents=True, exist_ok=True)
            if shutil.disk_usage(self.root).free < required + 2 * 1024 * 1024:
                raise OSError("Недостаточно места для полной локальной библиотеки")
            self._set_status(total=len(photos), source_id=source_id)
            data = self._read()
            self._migrate_legacy_versions(data)
            item_lookup = {self._pair_key(item["source_id"], item["number"]): item
                           for item in data["photos"]}
            thumbnail_cache = {}
            groups = {}
            snapshot_signature, _ = self._snapshot_index(snapshot)
            for meta in photos:
                match = re.fullmatch(r"MYLO_(\d{6})(?:_EDIT_(\d{4}))?\.JPG", meta.get("name", ""), re.I)
                if not match:
                    raise ValueError("Имя снимка не соответствует контракту")
                number = int(match.group(1))
                group = groups.setdefault(number, {"original": None, "edits": []})
                if match.group(2):
                    if any(old.get("name", "").lower() == meta.get("name", "").lower() for old in group["edits"]):
                        raise ValueError("Повторяется имя обработанной версии")
                    group["edits"].append(meta)
                else:
                    if group["original"] is not None:
                        raise ValueError("Повторяется имя оригинала")
                    group["original"] = meta
            ordered_numbers = sorted(groups)
            checkpoint_every = 256
            for index, number in enumerate(ordered_numbers):
                if self.cancelled.is_set():
                    self._save(data)
                    self._set_status(running=False, cancelled=True)
                    return
                group = groups[number]
                if group["original"] is None:
                    raise ValueError(f"Для MYLO_{number:06d} отсутствует оригинал")
                self._active_group_check_source = None
                self._merge_group(data, source, source_id, number, group,
                                  item_lookup=item_lookup, thumbnail_cache=thumbnail_cache,
                                  expected_generation=snapshot_generation,
                                  expected_source_identity=source_identity,
                                  expected_snapshot_signature=snapshot_signature)
                fast_enabled = bool(getattr(source, "catalog_fast_enabled", lambda: False)())
                if self.cancelled.is_set():
                    self._save(data)
                    self._set_status(running=False, cancelled=True)
                    return
                self._set_status(done=index + 1)
                if (index + 1) % checkpoint_every == 0 or index + 1 == len(ordered_numbers):
                    self._save(data)
            # A started v1 operation is fenced by its accepted snapshot, even
            # if capability disappeared after the last group. update() has no
            # sync() caller to own final validation, so it performs it here.
            if self._active_catalog_snapshot is not None and not getattr(
                    self, "_sync_owns_final_check", False):
                self._validate_import_snapshot(source, self._active_catalog_snapshot)
            self.pending_source_id = None
            self.pending_source_generation = None
            self._sync_owns_final_check = False
            self._set_status(running=False)
        except Exception as exc:
            # Persist all fully completed groups before reporting an interruption.
            if data is not None:
                try:
                    self._save(data)
                except Exception as checkpoint_error:
                    exc = OSError(f"{exc}; checkpoint write failed: {checkpoint_error}")
            self.pending_source_id = None
            self.pending_source_generation = None
            self._sync_owns_final_check = False
            if getattr(self, "_check_phase", None) == "final":
                self._last_group_check_source = source_id
            self._set_status(running=False, error=str(exc))


class LocalLibrary:
    """Gallery facade that survives removal of the camera source."""
    def __init__(self, root, source):
        self.source = source
        self.library = LibraryImport(root)
        self.library.source = source
        self.settings_cache = None
        self.last_state = None

    def state(self):
        try:
            live = self.source.state()
            self.last_state = live
            self.settings_cache = {k: live[k] for k in ("settings", "recipes", "revision") if k in live}
        except Exception:
            live = dict(version=1, settings=self.settings_cache.get("settings", DEFAULTS.copy())
                        if self.settings_cache else DEFAULTS.copy(),
                        recipes=self.settings_cache.get("recipes", [None] * SLOTS)
                        if self.settings_cache else [None] * SLOTS,
                        revision=self.settings_cache.get("revision", 0) if self.settings_cache else 0,
                        photos=None)
        result = self.library.state()
        result.update({k: live.get(k, self.settings_cache.get(k) if self.settings_cache else
                                   ({"settings": DEFAULTS.copy(), "recipes": [None] * SLOTS,
                                     "revision": 0}[k]))
                       for k in ("settings", "recipes", "revision")})
        result["mode"] = "library"
        result["source_connected"] = live.get("photos") is not None
        result["virtual_source"] = self.source.__class__.__name__ in ("VirtualSource", "SimulatedSource")
        result["sync_pending"] = self.library.has_pending_sync()
        return result

    def photo(self, name):
        return self.library.photo(name)

    def thumbnail(self, name):
        return self.library.thumbnail(name)

    def edit(self, name, data):
        return self.library.open_edit(name, data)

    def update(self):
        # usb_link imports gallery validators; defer the shared HTTP 503 error type.
        from .usb_link import CameraError
        source = self.source
        try:
            state = source.state() if source is not None else None
        except OSError as exc:
            raise CameraError("Подключите камеру, чтобы актуализировать локальную библиотеку") from exc
        if state is None or state.get("photos") is None:
            raise CameraError("Подключите камеру, чтобы актуализировать локальную библиотеку")
        self.library.update(source)
        return self.library.state()["library"]

    def select_source(self, source_id):
        if not isinstance(source_id, str) or not source_id:
            raise ValueError("Выберите источник")
        self.library.pending_source_id = source_id
        return {"source_id": source_id}

    def cancel_update(self):
        self.library.cancel()
        return self.library.state()["library"]

    def choose_folder(self, root):
        root = Path(root).expanduser().resolve()
        self.library.set_root(root)
        self.settings_cache = None
        return self.state()

    def settings(self, values, revision=None):
        result = self.source.settings(values, revision)
        self.settings_cache = dict(settings=result, recipes=self.state()["recipes"], revision=self.state()["revision"])
        return result

    def recipe(self, slot, recipe, revision):
        result = self.source.recipe(slot, recipe, revision)
        self.settings_cache = None
        return result

    def close(self):
        close = getattr(self.source, "close", None)
        if close:
            close()

    def export_bundle(self):
        return self.library.export_bundle()


class VirtualSource:
    """Read-only, deterministic camera-like source for sync/conflict workflows."""
    def __init__(self, gallery):
        self.gallery = gallery

    def state(self):
        state = self.gallery.state()
        photos = []
        for photo in state.get("photos", []):
            raw = self.gallery.photo(photo["name"])
            photos.append(dict(photo, sha256=hashlib.sha256(raw).hexdigest()))
        return dict(state, mode="virtual", source_id="virtual-demo-card", photos=photos)

    def photo(self, name):
        return self.gallery.photo(name)


def validate_recipe(recipe):
    if recipe is None:
        return None
    if (not isinstance(recipe, dict) or recipe.keys() != {"version", "name", "base", "p"}
            or type(recipe["version"]) is not int or recipe["version"] != 1
            or type(recipe["base"]) is not int or not 0 <= recipe["base"] <= 5
            or not isinstance(recipe["name"], str)
            or not RECIPE_NAME.fullmatch(recipe["name"]) or recipe["name"].strip() != recipe["name"]
            or not isinstance(recipe["p"], list) or len(recipe["p"]) != 4
            or any(type(x) is not int or not -100 <= x <= 100 for x in recipe["p"])):
        raise ValueError("Неверный формат фильтра камеры")
    return dict(recipe, p=recipe["p"].copy())


def validate_bank(slots):
    if not isinstance(slots, list) or len(slots) != SLOTS:
        raise ValueError("Неверное число слотов фильтров")
    return [validate_recipe(recipe) for recipe in slots]


def check_update(slot, recipe, revision):
    if type(slot) is not int or not 0 <= slot < SLOTS:
        raise ValueError("Нет такого слота")
    if type(revision) is not int or not 0 <= revision <= 0xffffffff:
        raise Conflict("Обновите страницу перед записью фильтра.")
    return validate_recipe(recipe)


def validate(settings, *, custom=False):
    if not isinstance(settings, dict) or settings.keys() != DEFAULTS.keys():
        raise ValueError("Неполные или неизвестные настройки")
    for key, default in DEFAULTS.items():
        if type(settings[key]) is not type(default):
            raise ValueError("Неверный тип настройки")
    for key, low, high in (("filter", 0, 5 + (SLOTS if custom else 0)), ("brightness", 10, 100),
                           ("volume", 0, 100), ("shakal", 0, 3),
                           ("shutter_sound", 0, 7), ("charge_sound", 0, 7)):
        if not low <= settings[key] <= high:
            raise ValueError("Значение вне диапазона")
    return settings.copy()


def with_bank(settings, recipes):
    clean = validate(settings, custom=True)
    index = clean["filter"] - 6
    if index >= 0 and recipes[index] is None:
        raise ValueError("Фильтр ещё не установлен")
    return clean


def _checksum(config):
    body = json.dumps(config, sort_keys=True, separators=(",", ":")).encode("ascii")
    return hashlib.sha256(body).hexdigest()


def _atomic(path, data):
    tmp = path.with_suffix(path.suffix + ".tmp")
    with tmp.open("wb") as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    tmp.replace(path)


def pack_bank(slots, revision):
    raw = bytearray(struct.pack("<4sI", b"MYR1", revision))
    for recipe in validate_bank(slots):
        if recipe is None:
            raw.extend(bytes(38))
        else:
            raw.extend(struct.pack("<33sB4b", recipe["name"].encode("utf8"),
                                   recipe["base"], *recipe["p"]))
    return bytes(raw) + struct.pack("<I", zlib.crc32(raw))


def sample(i):
    # Synthetic color charts in sensor orientation. No personal data in a build.
    palettes = [
        ("#fe987d", "#fff1a2", "#882752", "#351c56", "#202548"),
        ("#7ec9eb", "#fff7c5", "#296b86", "#004e50", "#243747"),
        ("#c4bdf1", "#fff3fd", "#8672c4", "#46327d", "#152156"),
        ("#fff0cc", "#f6ad51", "#aa5d54", "#6d3849", "#311730"),
    ]
    sky, sun, far, near, edge = palettes[i]
    image = Image.new("RGB", (900, 1200), sky)
    pen = ImageDraw.Draw(image)
    x, y = (250, 620, 480, 320)[i], 330 + i * 60
    pen.ellipse((x-178, y-178, x+178, y+178), fill=sun)
    for j, color in enumerate((far, near, edge)):
        top = 410 + j * 189
        ridge = [(k*180, top + ((k*53 + j*27 + i*59) % 7) * 33) for k in range(6)]
        pen.polygon(ridge + [(900,1200),(0,1200)], fill=color)
    for j, color in enumerate((edge, near, far, sky, sun)):
        pen.rectangle((55 + j*45, 1110, 98 + j*45, 1152), fill=color)
    out = BytesIO()
    exif = Image.Exif()
    if i == 2:
        exif[34665] = {36867: "2026:12:14 10:11:12"}
    image.transpose(Image.Transpose.ROTATE_270).save(out, "JPEG", quality=94, exif=exif)
    return out.getvalue()


def thumbnail(data):
    if not data.endswith(b"\xff\xd9"):
        raise ValueError("Файл не дочитан")
    with Image.open(BytesIO(data), formats=["JPEG"]) as image:
        if image.width * image.height > 16_000_000:
            raise ValueError("Снимок слишком большой")
        orientation = image.getexif().get(274)
        image.thumbnail((480, 480))
        out = BytesIO()
        # Retain orientation without leaking unrelated EXIF into previews.
        tags = Image.Exif()
        if orientation in range(1, 9):
            tags[274] = orientation
        image.save(out, "JPEG", quality=88, exif=tags.tobytes() if tags else b"")
        return out.getvalue()


def thumbnail_image(image):
    """Build a preview from an already fully decoded JPEG image."""
    orientation = image.getexif().get(274)
    image.thumbnail((480, 480))
    out = BytesIO()
    tags = Image.Exif()
    if orientation in range(1, 9):
        tags[274] = orientation
    image.save(out, "JPEG", quality=88, exif=tags.tobytes() if tags else b"")
    return out.getvalue()


def capture_date(path):
    # A camera edit inherits the capture time, never the edit timestamp.
    original = re.sub(r"_EDIT_\d{4}(?=\.JPG$)", "", path.name, flags=re.I)
    note = path.with_name(original + ".date")
    try:
        if not note.is_symlink() and note.is_file() and note.stat().st_size == 10:
            with note.open("rb") as record:
                raw = record.read(11)
            if re.fullmatch(rb"\d{4}-\d\d-\d\d", raw):
                return datetime.strptime(raw.decode("ascii"), "%Y-%m-%d").date().isoformat()
    except (ValueError, OSError):
        pass
    try:
        with Image.open(path, formats=["JPEG"]) as image:
            tags = image.getexif()
            value = tags.get(36867) or tags.get_ifd(34665).get(36867)
            if value:
                return datetime.strptime(value, "%Y:%m:%d %H:%M:%S").date().isoformat()
    except (ValueError, TypeError, OSError, SyntaxError, Image.DecompressionBombError):
        pass
    return None


def capture_date_bytes(data):
    """Read a capture date from a JPEG fixture without inventing dates."""
    try:
        with Image.open(BytesIO(data), formats=["JPEG"]) as image:
            tags = image.getexif()
            value = tags.get(36867) or tags.get_ifd(34665).get(36867)
            if value:
                return datetime.strptime(value, "%Y:%m:%d %H:%M:%S").date().isoformat()
    except (ValueError, TypeError, OSError, SyntaxError, Image.DecompressionBombError):
        pass
    return None


def oriented(path):
    try:
        with Image.open(path, formats=["JPEG"]) as im:
            return im.getexif().get(274) in range(1, 9)
    except (OSError, ValueError, TypeError, Image.DecompressionBombError):
        return False


class Gallery:
    def __init__(self, data_dir, folder=None, *, local=False):
        self.lock = Lock()
        self.file = data_dir / "demo.json"
        self.folder = folder.resolve() if folder is not None else None
        self.single = bool(self.folder and self.folder.is_file())
        self.version = 1
        self.current = DEFAULTS.copy()
        self.slots = [None] * SLOTS
        self.backup = self.file.with_suffix(".bak")
        self.previous = None
        self.local = local
        for path in (self.file, self.backup):
            try:
                raw = path.read_bytes()
                if len(raw) > 8192:
                    continue
                saved = json.loads(raw)
                if not isinstance(saved, dict):
                    continue
                # Legacy settings had two keys and no recipe data.
                if saved.keys() != {"settings", "revision"}:
                    digest = saved.pop("checksum")
                    if digest != _checksum(saved):
                        continue
                slots = validate_bank(saved.get("recipes", self.slots))
                settings = saved["settings"]
                if isinstance(settings, dict) and settings.keys() == DEFAULTS.keys() - {"shutter_sound", "charge_sound"}:
                    settings = dict(settings, shutter_sound=0, charge_sound=2)
                active = with_bank(settings, slots)
                revision = saved["revision"]
                if type(revision) is not int or not 0 <= revision <= 0xffffffff:
                    continue
            except (OSError, KeyError, ValueError, RecursionError):
                continue
            self.current, self.version, self.slots = active, revision, slots
            self.previous = raw
            break
        self.samples = {} if folder or local else {
            f"MYLO_{i+1:06}.JPG": sample(i) for i in range(4)
        }

    def state(self):
        if self.single:
            p = self.folder
            photos = [dict(name="MYLO_000001.JPG", size=p.stat().st_size, date=capture_date(p),
                           oriented=not NAME.fullmatch(p.name) or oriented(p))]
            free = None
        elif self.folder:
            photos = [dict(name=p.name, size=p.stat().st_size, date=capture_date(p), oriented=oriented(p))
                      for p in sorted(self.folder.iterdir())
                      if NAME.fullmatch(p.name) and not p.is_symlink() and p.is_file()]
            free = shutil.disk_usage(self.folder).free
        else:
            photos = [dict(name=name, size=len(data), date=capture_date_bytes(data))
                      for name, data in self.samples.items()]
            free = None
        with self.lock:
            return dict(version=1, mode="demo", revision=self.version, settings=self.current.copy(),
                        recipes=validate_bank(self.slots), photos=photos, free=free,
                        folder=bool(self.folder), local=self.local, clock_valid=True)

    def _commit(self, settings, slots):
        revision = (self.version+1) & 0xffffffff
        config = dict(revision=revision, settings=settings, recipes=slots)
        raw = json.dumps(dict(config, checksum=_checksum(config)), ensure_ascii=False).encode("utf8")
        if self.previous is not None:
            _atomic(self.backup, self.previous)
        _atomic(self.file, raw)
        self.previous, self.current, self.version, self.slots = raw, settings, revision, slots
        # Derived artifact for the simulator. A failed export must not replay a committed change.
        try:
            _atomic(self.file.with_name("demo-recipes.bin"), pack_bank(slots, revision))
        except OSError:
            pass

    def settings(self, values, revision=None):
        with self.lock:
            clean = with_bank(values, self.slots)
            if revision is not None and revision != self.version:
                raise Conflict("Настройки изменены в другой вкладке. Обновите страницу.")
            self._commit(clean, self.slots)
            return clean.copy()

    def recipe(self, slot, recipe, revision):
        clean = check_update(slot, recipe, revision)
        with self.lock:
            if revision != self.version:
                raise Conflict("Фильтры изменились. Обновите страницу.")
            slots = self.slots.copy()
            slots[slot] = clean
            active = self.current.copy()
            if clean is None and active["filter"] == 6 + slot:
                active["filter"] = 0
            self._commit(active, slots)
            return dict(version=1, recipes=validate_bank(slots), revision=self.version)

    def photo(self, name):
        if not (NAME.fullmatch(name) or (self.single and name == "мой кадр.jpeg")):
            raise FileNotFoundError
        if not self.folder:
            if name not in self.samples:
                raise FileNotFoundError
            return self.samples[name]
        if self.single and name != "MYLO_000001.JPG":
            raise FileNotFoundError
        path = self.folder if self.single else self.folder / name
        if path.is_symlink() or not path.is_file() or (not self.single and path.resolve().parent != self.folder):
            raise FileNotFoundError
        size = path.stat().st_size
        if not 0 < size <= MAX_BYTES:
            raise ValueError("Размер файла вне допустимого диапазона")
        with path.open("rb") as source:
            data = source.read(size + 1)
        if len(data) != size:
            raise OSError("Файл изменился во время чтения")
        return data
