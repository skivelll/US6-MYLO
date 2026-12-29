"""Framework-free diag.v1 orchestration core.

The core only calls injected Python functions. It never executes shell commands,
opens devices, performs network access, or writes user data.
"""
from __future__ import annotations

from dataclasses import dataclass, field
from datetime import datetime, timezone
import json
import re
import threading
import time
from typing import Any, Callable, Iterable, Mapping, Protocol
from uuid import uuid4

STATUSES = ("pending", "running", "passed", "failed", "manual_required", "skipped", "cancelled", "timed_out", "blocked")
CATEGORIES = ("api", "browser", "manual", "hardware")
EVIDENCE = ("host", "browser", "hardware")
SUMMARY_STATUSES = ("passed", "failed", "manual_required", "skipped", "cancelled", "timed_out", "blocked")
_SECRET = re.compile(r"(?i)(token|secret|password|cookie|authorization|api[_-]?key|private[_-]?key)")
_SECRET_TEXT = re.compile(r"(?i)\b(token|secret|password|cookie|authorization|api[_-]?key|private[_-]?key)\s*[:=]\s*[^\s,;]+")
_COMMAND_TEXT = re.compile(r"(?i)(^|\s)(powershell|cmd(?:\.exe)?|python(?:\.exe)?|node(?:\.exe)?|git|rm|rmdir|del|erase|format)\s")


class DiagnosticError(Exception):
    def __init__(self, code: str, message: str):
        super().__init__(message)
        self.code = code


class Cancelled(DiagnosticError):
    def __init__(self): super().__init__("CANCELLED", "Step cancelled")


class Reconnectable(Protocol):
    def reconnect(self, attempt: int) -> bool: ...


class ResourceBusy(DiagnosticError):
    def __init__(self, resource: str): super().__init__("RESOURCE_BUSY", f"Resource is already owned: {resource}")


class ResourceOwner:
    """Process-local exclusive ownership; no OS/device locks are attempted."""
    def __init__(self): self._lock = threading.Lock(); self._owners: set[str] = set()
    def acquire(self, resource: str) -> None:
        with self._lock:
            if resource in self._owners: raise ResourceBusy(resource)
            self._owners.add(resource)
    def release(self, resource: str) -> None:
        with self._lock: self._owners.discard(resource)


@dataclass(frozen=True)
class TestDataCapability:
    """Explicit authority scoped to one synthetic dataset and named actions."""
    dataset_id: str
    allowed_actions: frozenset[str]
    def __post_init__(self):
        if not self.dataset_id.strip() or not self.allowed_actions:
            raise ValueError("Capability must name a dataset and allowed actions")


def now() -> str: return datetime.now(timezone.utc).isoformat(timespec="milliseconds")


def redact(value: Any) -> Any:
    """Return JSON-safe evidence with secrets and personal content removed."""
    if isinstance(value, Mapping):
        return {str(k): ("[REDACTED]" if _SECRET.search(str(k)) else redact(v)) for k, v in value.items()}
    if isinstance(value, (list, tuple)): return [redact(v) for v in value]
    if isinstance(value, (str, int, float, bool)) or value is None:
        if isinstance(value, str):
            value = _SECRET_TEXT.sub(lambda m: f"{m.group(1)}=[REDACTED]", value)
            if _COMMAND_TEXT.search(value): return "[REDACTED_COMMAND]"
            if ("\\" in value or "/" in value) and len(value) > 3: return "[REDACTED_PATH]"
        return value
    return "[REDACTED]"


@dataclass
class Step:
    id: str; title: str; description: str; category: str; evidence: str; expected: str
    action: Callable[["StepContext"], Any] | None = None
    actual: str = ""; status: str = "pending"; started_at: str | None = None; finished_at: str | None = None
    duration_ms: int | None = None; error_code: str | None = None; error_message: str | None = None
    manual_instruction: str | None = None; manual_confirmation: bool | None = None
    retryable: bool = True; destructive: bool = False; requires_hardware: bool = False
    read_only: bool = True; idempotent: bool = True
    evidence_data: dict[str, Any] = field(default_factory=dict); attempts: list[dict[str, Any]] = field(default_factory=list)
    destructive_confirmation: str | None = None
    def record(self) -> dict[str, Any]:
        return {"id": self.id, "title": self.title, "description": self.description, "category": self.category, "evidence": self.evidence, "expected": self.expected, "actual": self.actual, "status": self.status, "started_at": self.started_at, "finished_at": self.finished_at, "duration_ms": self.duration_ms, "error_code": self.error_code, "error_message": self.error_message, "manual_instruction": self.manual_instruction, "manual_confirmation": self.manual_confirmation, "retryable": self.retryable, "destructive": self.destructive, "requires_hardware": self.requires_hardware, "evidence_data": redact(self.evidence_data), "attempts": redact(self.attempts), "read_only": self.read_only, "idempotent": self.idempotent}


@dataclass
class StepContext:
    cancel_event: threading.Event
    reconnect: Reconnectable | None = None
    reconnect_limit: int = 0
    reconnect_attempts: list[dict[str, Any]] = field(default_factory=list)
    def check_cancelled(self) -> None:
        if self.cancel_event.is_set(): raise Cancelled()
    def reconnect_bounded(self) -> int:
        for attempt in range(1, self.reconnect_limit + 1):
            self.check_cancelled()
            ok = bool(self.reconnect and self.reconnect.reconnect(attempt))
            self.reconnect_attempts.append({"attempt": attempt, "connected": ok})
            if ok: return attempt
        raise DiagnosticError("RECONNECT_EXHAUSTED", "Bounded reconnect attempts exhausted")


class DiagnosticRun:
    def __init__(self, steps: Iterable[Step], *, build_name="MYLO diagnostics", build_version="dev", resource="diagnostics", owner: ResourceOwner | None = None, timeout_s=10.0, reconnect_limit=0, reconnect: Reconnectable | None = None, test_data_capability: TestDataCapability | None = None, checkpoint: Callable[[dict[str, Any]], None] | None = None):
        if timeout_s <= 0: raise ValueError("timeout_s must be finite and positive")
        self.steps = list(steps); self.build = {"name": build_name, "version": build_version, "diagnostic": True}; self.resource = resource; self.owner = owner or ResourceOwner(); self.timeout_s = timeout_s; self.reconnect_limit = max(0, reconnect_limit); self.reconnect = reconnect; self.test_data_capability = test_data_capability; self.checkpoint = checkpoint
        self.run_id = uuid4().hex; self.cancel_event = threading.Event(); self._active = False; self._started = now(); self._finished: str | None = None
        self._manual_observations: list[str] = []
        self._workers: dict[str, threading.Thread] = {}
        self._release_state = {"lock": threading.Lock(), "deferred": False, "released": False}
        for step in self.steps: self._validate_step(step)
    @staticmethod
    def _validate_step(step: Step) -> None:
        if step.status not in STATUSES or step.category not in CATEGORIES or step.evidence not in EVIDENCE: raise ValueError("Invalid diag.v1 step enum")
        if step.requires_hardware and step.evidence != "hardware": raise ValueError("Hardware step must use hardware evidence")
    def stop(self) -> None: self.cancel_event.set()
    def confirm_manual(self, step_id: str) -> None:
        step = self._find(step_id)
        if step.status != "manual_required": raise ValueError("Step is not awaiting manual confirmation")
        step.manual_confirmation = True; step.status = "pending"
    def record_manual_observation(self, observation: str) -> None:
        self._manual_observations.append(str(redact(observation)))
    def authorize_destructive(self, step_id: str, confirmation: str) -> None:
        step = self._find(step_id)
        if not step.destructive: raise ValueError("Step is not destructive")
        capability=self.test_data_capability
        if capability is None or step.id not in capability.allowed_actions: raise ValueError("Scoped test-data capability is required")
        expected=f"{capability.dataset_id}|{step.id}|{step.expected}"
        if confirmation.strip()!=expected: raise ValueError("Confirmation must name dataset, step, and exact effect")
        step.destructive_confirmation = confirmation.strip(); step.status = "pending"
    def skip_manual(self, step_id: str) -> None:
        step = self._find(step_id)
        if step.status != "manual_required": raise ValueError("Step is not awaiting manual confirmation")
        step.manual_confirmation = False; step.status = "skipped"; step.finished_at = now()
    def retry(self, step_id: str) -> dict[str, Any]:
        step = self._find(step_id)
        if not step.retryable or not step.read_only or not step.idempotent or step.destructive or step.status not in ("failed", "timed_out", "cancelled"): raise ValueError("Only retryable idempotent read-only steps may be retried")
        worker = self._workers.get(step_id)
        if worker is not None and worker.is_alive(): raise ResourceBusy(self.resource)
        self.owner.acquire(self.resource)
        try:
            with self._release_state["lock"]: self._release_state.update(deferred=False, released=False)
            self.cancel_event.clear(); self._execute(step, retry=True)
        finally: self._finish_ownership()
        return step.record()
    def run(self, *, safe_only=False) -> dict[str, Any]:
        self.owner.acquire(self.resource); self._active = True
        with self._release_state["lock"]: self._release_state.update(deferred=False, released=False)
        try:
            for step in self.steps:
                if safe_only and (not step.read_only or step.destructive or step.requires_hardware): self._blocked(step, "SAFE_SUITE_ONLY"); continue
                if step.status != "pending": continue
                self._execute(step)
                if self.checkpoint: self.checkpoint(self.report())
                if step.status == "manual_required": break
                if self.cancel_event.is_set(): break
        finally:
            self._active = False; self._finished = now()
            self._finish_ownership()
        return self.report()
    def _finish_ownership(self):
        with self._release_state["lock"]:
            if self._release_state["deferred"] and any(worker.is_alive() for worker in self._workers.values()): return
            if not self._release_state["released"]:
                self._release_state["released"] = True; self.owner.release(self.resource)
    def _find(self, step_id):
        for step in self.steps:
            if step.id == step_id: return step
        raise KeyError(step_id)
    def _blocked(self, step, code):
        step.status="blocked"; step.error_code=code; step.error_message="Operation is blocked by diagnostic safety policy"; step.finished_at=now()
    def _execute(self, step: Step, retry=False):
        capability=self.test_data_capability
        if step.destructive and (capability is None or step.id not in capability.allowed_actions or not step.destructive_confirmation): self._blocked(step, "EXPLICIT_TEST_DATA_CONFIRMATION_REQUIRED"); return
        if step.requires_hardware or step.evidence == "hardware" or step.category == "hardware": self._blocked(step, "HARDWARE_REQUIRED"); return
        if step.category == "manual" and step.manual_confirmation is not True:
            step.status="manual_required"; step.manual_instruction = step.manual_instruction or "Подтвердите ручной шаг явно после выполнения инструкции."; return
        if step.action is None: self._blocked(step, "NO_ACTION"); return
        if retry: step.attempts.append({"status": step.status, "error_code": step.error_code, "error_message": step.error_message, "finished_at": step.finished_at})
        step.status="running"; step.started_at=now(); step.finished_at=None; step.error_code=None; step.error_message=None
        started=time.monotonic(); ctx=StepContext(self.cancel_event, self.reconnect, self.reconnect_limit)
        outcome: dict[str, Any] = {}
        def invoke():
            try: outcome["value"] = step.action(ctx)
            except BaseException as exc: outcome["error"] = exc
            finally:
                with self._release_state["lock"]:
                    if self._release_state["deferred"] and not self._release_state["released"]:
                        self._release_state["released"] = True; self.owner.release(self.resource)
        thread=threading.Thread(target=invoke, daemon=True); self._workers[step.id]=thread; thread.start(); thread.join(self.timeout_s)
        elapsed=max(0, int((time.monotonic()-started)*1000)); step.duration_ms=elapsed; step.finished_at=now()
        if thread.is_alive():
            step.status="timed_out"; step.error_code="TIMEOUT"; step.error_message="Step exceeded finite timeout"; self.cancel_event.set()
            with self._release_state["lock"]:
                self._release_state["deferred"] = True
                if not thread.is_alive() and not self._release_state["released"]:
                    self._release_state["released"] = True; self.owner.release(self.resource)
            return
        if ctx.reconnect_attempts: step.evidence_data["reconnect_attempts"] = ctx.reconnect_attempts
        error=outcome.get("error")
        if error is None:
            if self.cancel_event.is_set(): step.status="cancelled"; step.error_code="CANCELLED"; step.error_message="Run stopped"
            elif step.evidence == "hardware": self._blocked(step, "HARDWARE_REQUIRED")
            else:
                step.status="passed"; step.actual=str(redact(outcome.get("value", "")))
                if isinstance(outcome.get("value", {}), Mapping):
                    step.evidence_data={**step.evidence_data, **redact(outcome["value"])}
            return
        if isinstance(error, Cancelled): step.status="cancelled"; step.error_code=error.code; step.error_message=str(error)
        elif isinstance(error, DiagnosticError): step.status="failed"; step.error_code=error.code; step.error_message=str(redact(str(error)))
        else: step.status="failed"; step.error_code="STEP_ERROR"; step.error_message="Step failed"
    def report(self) -> dict[str, Any]:
        records=[step.record() for step in self.steps]; summary={key:sum(1 for s in records if s["status"]==key) for key in SUMMARY_STATUSES}
        statuses={s["status"] for s in records}; status="cancelled" if "cancelled" in statuses else "failed" if statuses & {"failed","timed_out","blocked"} else "manual_required" if "manual_required" in statuses else "running" if "running" in statuses else "pending" if "pending" in statuses else "passed"
        return {"schema":"mylo.diagnostic.report.v1", "build":self.build, "run_id":self.run_id, "started_at":self._started, "finished_at":self._finished or now(), "status":status, "steps":records, "manual_observations":redact(self._manual_observations), "errors":[s["error_code"] for s in records if s["error_code"]], "summary":summary}

    def save_intermediate(self, path) -> None:
        export_json(self.report(), path)


def export_json(report: Mapping[str, Any], path) -> None:
    with open(path, "w", encoding="utf-8") as out: json.dump(redact(report), out, ensure_ascii=False, indent=2); out.write("\n")


def export_text(report: Mapping[str, Any], path) -> None:
    lines=["MYLO diagnostic report", f"Run: {report['run_id']}", f"Build: {report['build']['name']} {report['build']['version']} (diagnostic={report['build']['diagnostic']})", f"Status: {report['status']}", f"Started: {report['started_at']}", f"Finished: {report['finished_at']}", "", "Steps:"]
    for step in report["steps"]:
        lines.append(f"- {step['id']} | {step['status']} | {step['category']}/{step['evidence']} | {step['duration_ms']} ms | {step['started_at']} -> {step['finished_at']}")
        if step["error_code"] or step["error_message"]: lines.append(f"  Error: {step['error_code'] or ''} {step['error_message'] or ''}".rstrip())
        if step["manual_instruction"]: lines.append(f"  Manual instruction: {step['manual_instruction']} (confirmed={step['manual_confirmation']})")
    lines += ["", "Errors:"] + [f"- {item}" for item in report["errors"]]
    lines += ["", "Manual observations:"] + [f"- {item}" for item in report["manual_observations"]]
    lines += ["", "Summary: " + json.dumps(report["summary"], ensure_ascii=False, sort_keys=True)]
    with open(path, "w", encoding="utf-8") as out: out.write("\n".join(lines)+"\n")
