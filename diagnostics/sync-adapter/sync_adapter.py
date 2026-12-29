"""Synthetic M02.1/M02.4/M06.1 sync adapter.

This module models identity, cursor-based import, conflicts and fail-closed
mutations. It has no filesystem, network, serial, USB or product integration.
All bytes live in injected in-memory stores supplied by the tests.
"""
from __future__ import annotations

from dataclasses import dataclass, field
import base64
import hashlib
import json
import threading
from typing import Any, Callable, Iterable
from uuid import uuid4


ERRORS = {
    "STALE", "WRONG_CARD", "WRONG_SOURCE", "CONFLICT", "UNKNOWN_OP", "BUSY",
    "FORBIDDEN", "UNSUPPORTED", "NOT_FOUND", "CANCELLED", "AMBIGUOUS",
    "BAD_OFFSET", "BAD_HASH", "BAD_CONFIRMATION", "NO_CAPABILITY", "IO_ERROR",
}
MUTATIONS = {"put_edit", "delete_edit", "delete_photo"}


def sha256(data: bytes | None) -> str | None:
    return hashlib.sha256(data).hexdigest() if data is not None else None


def _revision(source_id: str, number: int, generation: int, original: bytes, edit: bytes | None) -> str:
    payload = {
        "source_id": source_id, "number": number, "generation": generation,
        "original_sha256": sha256(original), "edit_sha256": sha256(edit),
    }
    return hashlib.sha256(json.dumps(payload, sort_keys=True, separators=(",", ":")).encode()).hexdigest()


@dataclass
class Photo:
    source_id: str
    number: int
    original: bytes
    edit: bytes | None = None
    generation: int = 1

    @property
    def original_sha256(self) -> str: return sha256(self.original)  # type: ignore[return-value]
    @property
    def edit_sha256(self) -> str | None: return sha256(self.edit)
    @property
    def revision(self) -> str:
        return _revision(self.source_id, self.number, self.generation, self.original, self.edit)
    def copy(self) -> "Photo":
        return Photo(self.source_id, self.number, bytes(self.original), None if self.edit is None else bytes(self.edit), self.generation)
    def inspect(self, mount_id: str) -> dict[str, Any]:
        return {"source_id": self.source_id, "mount_id": mount_id, "number": self.number,
                "original_sha256": self.original_sha256, "edit_sha256": self.edit_sha256,
                "revision": self.revision, "generation": self.generation,
                "available_actions": sorted(("delete_edit", "put_edit", "delete_photo") if self.edit else ("put_edit", "delete_photo"))}


class SyncError(RuntimeError):
    def __init__(self, code: str, message: str = ""):
        if code not in ERRORS: raise ValueError(f"unknown error code: {code}")
        super().__init__(message or code); self.code = code


@dataclass(frozen=True)
class MutationCapability:
    dataset_id: str
    actions: frozenset[str]
    def allows(self, action: str) -> bool: return action in self.actions


@dataclass
class Operation:
    op_id: str
    digest: str
    source_id: str
    mount_id: str
    number: int
    revision: str
    action: str
    expected_original_sha256: str
    confirmation: str
    expected_edit_size: int = 0
    expected_edit_sha256: str | None = None
    state: str = "READY"
    next_offset: int = 0
    staged_edit: bytearray = field(default_factory=bytearray)
    result: dict[str, Any] | None = None
    ambiguous: bool = False
    failure: str | None = None


class CameraStore:
    """Synthetic camera-side catalog. Every mutation is atomic at model level."""
    def __init__(self, source_id: str = "source-A", mount_id: str = "mount-A", photos: Iterable[Photo] = ()):
        self.source_id = source_id; self.mount_id = mount_id; self.generation = 1
        self.photos: dict[int, Photo] = {photo.number: photo.copy() for photo in photos}
        self.operations: dict[str, Operation] = {}; self.completed: dict[str, dict[str, Any]] = {}
        self.active_op: str | None = None; self._lock = threading.RLock()
        self.fail_chunk_at: int | None = None; self.fail_commit = False; self.lose_commit_ack = False
    def replace_mount(self, mount_id: str, source_id: str | None = None) -> None:
        with self._lock:
            self.mount_id = mount_id
            if source_id is not None: self.source_id = source_id
            self.generation += 1
    def mutate_external(self, number: int, *, original: bytes | None = None, edit: bytes | None = None, remove: bool = False) -> None:
        with self._lock:
            photo = self.photos[number]
            if remove: del self.photos[number]
            else:
                self.generation += 1
                self.photos[number] = Photo(self.source_id, number, original if original is not None else photo.original,
                                            edit if edit is not None else photo.edit, self.generation)
    def inspect(self, number: int) -> dict[str, Any]:
        with self._lock:
            if self.source_id == "": raise SyncError("WRONG_SOURCE")
            if number not in self.photos: raise SyncError("NOT_FOUND")
            return self.photos[number].inspect(self.mount_id)
    def snapshot(self) -> dict[int, Photo]:
        with self._lock: return {number: photo.copy() for number, photo in self.photos.items()}
    def _catalog(self) -> list[dict[str, Any]]:
        return [self.photos[n].inspect(self.mount_id) for n in sorted(self.photos)]

    def prepare(self, *, source_id: str, mount_id: str, number: int, revision: str,
                original_sha256: str, action: str, capability: MutationCapability | None,
                confirmation: str, edit_size: int = 0, edit_sha256: str | None = None) -> dict[str, Any]:
        with self._lock:
            if action not in MUTATIONS: raise SyncError("UNSUPPORTED")
            if capability is None or capability.dataset_id != source_id or not capability.allows(action): raise SyncError("NO_CAPABILITY")
            if not confirmation.strip(): raise SyncError("BAD_CONFIRMATION")
            if self.active_op is not None: raise SyncError("BUSY")
            if source_id != self.source_id: raise SyncError("WRONG_SOURCE")
            if mount_id != self.mount_id: raise SyncError("WRONG_CARD")
            photo = self.photos.get(number)
            if photo is None: raise SyncError("NOT_FOUND")
            if photo.revision != revision or photo.original_sha256 != original_sha256: raise SyncError("STALE")
            if action == "delete_edit" and photo.edit is None: raise SyncError("UNSUPPORTED")
            digest_input = {"source_id": source_id, "mount_id": mount_id, "number": number, "revision": revision,
                            "action": action, "original_sha256": original_sha256, "edit_size": edit_size, "edit_sha256": edit_sha256}
            digest = hashlib.sha256(json.dumps(digest_input, sort_keys=True, separators=(",", ":")).encode()).hexdigest()
            op = Operation(uuid4().hex, digest, source_id, mount_id, number, revision, action, original_sha256,
                           confirmation, edit_size, edit_sha256)
            self.operations[op.op_id] = op; self.active_op = op.op_id
            return {"state": "READY", "op_id": op.op_id, "digest": digest, "next_offset": 0,
                    "delete_jpegs": 2 if action == "delete_photo" and photo.edit else (1 if action == "delete_photo" else 0),
                    "replace": action == "put_edit"}

    def chunk(self, op_id: str, digest: str, offset: int, data: bytes) -> dict[str, Any]:
        with self._lock:
            op = self.operations.get(op_id)
            if op is None: raise SyncError("UNKNOWN_OP")
            if op.ambiguous: raise SyncError("AMBIGUOUS")
            if digest != op.digest: raise SyncError("CONFLICT")
            if op.action != "put_edit": raise SyncError("UNSUPPORTED")
            if offset > op.next_offset: raise SyncError("BAD_OFFSET")
            if offset < op.next_offset:
                end = offset + len(data)
                if end > op.next_offset: raise SyncError("BAD_OFFSET")
                if bytes(op.staged_edit[offset:end]) != data: raise SyncError("CONFLICT")
                return {"state": "READY", "next_offset": op.next_offset, "idempotent": True}
            if self.fail_chunk_at is not None and offset >= self.fail_chunk_at:
                op.failure = "IO_ERROR"; op.state = "FAILED"; self._release(op); raise SyncError("IO_ERROR")
            op.staged_edit.extend(data); op.next_offset += len(data)
            return {"state": "READY", "next_offset": op.next_offset}

    def commit(self, op_id: str, digest: str, confirmed: bool) -> dict[str, Any]:
        with self._lock:
            op = self.operations.get(op_id)
            if op is None: raise SyncError("UNKNOWN_OP")
            if op.ambiguous: raise SyncError("AMBIGUOUS")
            if digest != op.digest: raise SyncError("CONFLICT")
            if not confirmed or op.confirmation == "": raise SyncError("BAD_CONFIRMATION")
            if op.state == "DONE": return dict(op.result or {})
            if op.state == "FAILED": raise SyncError("IO_ERROR")
            if self.fail_commit:
                op.ambiguous = True; op.state = "UNKNOWN"; raise SyncError("AMBIGUOUS")
            photo = self.photos.get(op.number)
            if photo is None or photo.revision != op.revision or photo.original_sha256 != op.expected_original_sha256:
                op.failure = "STALE"; self._release(op); raise SyncError("STALE")
            before_original = photo.original
            if op.action == "put_edit":
                if len(op.staged_edit) != op.expected_edit_size:
                    op.failure = "BAD_HASH"; self._release(op); raise SyncError("BAD_HASH")
                if sha256(bytes(op.staged_edit)) != op.expected_edit_sha256:
                    op.failure = "BAD_HASH"; self._release(op); raise SyncError("BAD_HASH")
                photo.edit = bytes(op.staged_edit)
            elif op.action == "delete_edit": photo.edit = None
            elif op.action == "delete_photo": del self.photos[op.number]
            else: self._release(op); raise SyncError("UNSUPPORTED")
            self.generation += 1
            if op.number in self.photos: self.photos[op.number].generation = self.generation
            result = {"state": "DONE", "op_id": op.op_id, "action": op.action, "source_id": self.source_id,
                      "mount_id": self.mount_id, "number": op.number, "original_sha256": sha256(before_original),
                      "revision": self.photos[op.number].revision if op.number in self.photos else None,
                      "generation": self.generation}
            op.state = "DONE"; op.result = result; self.completed[op.digest] = result; self._release(op)
            if self.lose_commit_ack: op.ambiguous = True; raise SyncError("AMBIGUOUS")
            return result

    def _release(self, op: Operation) -> None:
        if self.active_op == op.op_id: self.active_op = None

    def status(self, op_id: str, digest: str) -> dict[str, Any]:
        with self._lock:
            op = self.operations.get(op_id)
            if op is None: raise SyncError("UNKNOWN_OP")
            if digest != op.digest: raise SyncError("CONFLICT")
            return {"state": op.state, "op_id": op.op_id, "digest": op.digest, "next_offset": op.next_offset,
                    "result": op.result, "failure": op.failure, "ambiguous": op.ambiguous}


class LocalStore:
    def __init__(self): self.records: dict[tuple[str, int], dict[str, Any]] = {}
    def snapshot(self):
        return {
            f"{source_id}:{number}": json.loads(json.dumps(record, sort_keys=True))
            for (source_id, number), record in self.records.items()
        }


class SyncAdapter:
    def __init__(self, camera: CameraStore, local: LocalStore | None = None):
        self.camera = camera; self.local = local or LocalStore(); self.cursor = 0; self.cancelled = False
        self.connected = True; self.reconnect_count = 0; self._resume_items: list[dict[str, Any]] = []
    def disconnect(self) -> None: self.connected = False
    def reconnect(self) -> bool: self.reconnect_count += 1; self.connected = True; return True
    def inspect(self, number: int) -> dict[str, Any]:
        if not self.connected: raise SyncError("IO_ERROR")
        return self.camera.inspect(number)
    def import_sync(self, *, cursor: int = 0, fail_after: int | None = None, cancel_after: int | None = None,
                    reconnect: bool = True) -> dict[str, Any]:
        if not self.connected:
            if reconnect: self.reconnect()
            else: raise SyncError("IO_ERROR")
        catalog = self.camera._catalog(); results=[]; start=cursor
        for index, remote in enumerate(catalog[cursor:], start=cursor):
            if self.cancelled:
                self.cursor=index; self._resume_items=results
                return {"state":"CANCELLED", "cursor":self.cursor, "results":results}
            if fail_after is not None and len(results) >= fail_after:
                self.disconnect(); self.cursor=index; self._resume_items=results
                return {"state":"DISCONNECTED", "cursor":self.cursor, "results":results}
            key=(remote["source_id"], remote["number"])
            self.local.records[key]={"source_id":remote["source_id"], "mount_id":remote["mount_id"], "number":remote["number"],
                                     "original_sha256":remote["original_sha256"], "edit_sha256":remote["edit_sha256"],
                                     "camera_revision":remote["revision"], "local_edit_sha256":remote["edit_sha256"],
                                     "last_successful_sync":remote["revision"], "camera_generation":remote["generation"]}
            results.append({"number":remote["number"],"status":"imported","revision":remote["revision"]}); self.cursor=index+1
        return {"state":"DONE", "cursor":self.cursor, "results":results}
    def cancel(self) -> None: self.cancelled=True
    def resume(self, *, reconnect: bool = True) -> dict[str, Any]:
        self.cancelled=False
        return self.import_sync(cursor=self.cursor, reconnect=reconnect)
    def compare(self, number: int, local_edit: bytes | None = None) -> dict[str, Any]:
        remote=self.inspect(number); record=self.local.records.get((remote["source_id"],number))
        if record is None: return {"state":"CAMERA_ONLY", "camera":remote, "local":None}
        local_sha=sha256(local_edit) if local_edit is not None else record.get("local_edit_sha256")
        camera_changed=remote["revision"] != record["last_successful_sync"]
        pc_changed=local_sha != record.get("last_successful_sync_edit_sha256", record.get("edit_sha256"))
        state="CONFLICT" if camera_changed and pc_changed else "CAMERA_CHANGED" if camera_changed else "PC_CHANGED" if pc_changed else "UNCHANGED"
        return {"state":state,"camera":remote,"local":record}
    def resolve(self, number: int, choice: str, local_edit: bytes | None = None) -> dict[str, Any]:
        comparison=self.compare(number, local_edit)
        if comparison["state"] != "CONFLICT": raise SyncError("CONFLICT")
        if choice not in {"camera", "pc", "keep_both"}: raise SyncError("BAD_CONFIRMATION")
        return {"state":"RESOLVED", "choice":choice, "number":number, "camera_revision":comparison["camera"]["revision"]}
    def prepare_mutation(self, number: int, action: str, *, capability: MutationCapability | None,
                         confirmation: str, expected_revision: str | None = None,
                         expected_source_id: str | None = None, expected_mount_id: str | None = None,
                         original_sha256: str | None = None, edit_size: int = 0, edit_sha256: str | None = None) -> dict[str, Any]:
        if action not in MUTATIONS: raise SyncError("UNSUPPORTED")
        remote=self.inspect(number)
        if expected_source_id is not None and expected_source_id != remote["source_id"]: raise SyncError("WRONG_SOURCE")
        if expected_mount_id is not None and expected_mount_id != remote["mount_id"]: raise SyncError("WRONG_CARD")
        expected_confirmation=f"{remote['source_id']}|{number}|{action}|{expected_revision or remote['revision']}"
        if confirmation != expected_confirmation: raise SyncError("BAD_CONFIRMATION")
        return self.camera.prepare(source_id=remote["source_id"], mount_id=remote["mount_id"], number=number,
                                   revision=expected_revision or remote["revision"], original_sha256=original_sha256 or remote["original_sha256"],
                                   action=action, capability=capability, confirmation=confirmation,
                                   edit_size=edit_size, edit_sha256=edit_sha256)
    def status(self, op_id: str, digest: str) -> dict[str, Any]: return self.camera.status(op_id, digest)
    def chunk(self, op_id: str, digest: str, offset: int, data: bytes) -> dict[str, Any]: return self.camera.chunk(op_id, digest, offset, data)
    def commit(self, op_id: str, digest: str) -> dict[str, Any]: return self.camera.commit(op_id, digest, True)


def fixture_camera() -> CameraStore:
    return CameraStore(photos=[Photo("source-A", 1, b"original-one", b"edit-one"), Photo("source-A", 2, b"original-two")])

