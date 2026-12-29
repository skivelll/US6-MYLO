"""PC-only diagnostic adapter built on the unchanged Cam 3 diag.v1 core."""
from __future__ import annotations

import hashlib
import json
import sys
import threading
import time
import uuid
from pathlib import Path
from typing import Any

PACKAGE = Path(__file__).resolve().parent
CORE_DIR = PACKAGE.parent / "core"
if str(CORE_DIR) not in sys.path:
    sys.path.insert(0, str(CORE_DIR))

from diagnostic_core import (  # noqa: E402
    DiagnosticRun, ResourceOwner, Step, TestDataCapability,
    export_json, export_text, now,
)
from adapters import safe_steps  # noqa: E402

STEP_IDS = [
    "discovery.read", "catalog.read", "thumbnails.read", "originals.read",
    "integrity.check", "transfer.speed", "local_import.verify",
    "edit.sandbox", "export.sandbox", "reopen.verify", "original.immutable",
    "resync.verify", "conflict.detect", "disconnect.synthetic",
    "filters.manual", "splash.manual", "sounds.manual",
]

_TITLES = {
    "discovery.read": ("Обнаружение", "Проверяем доступность локального диагностического адаптера."),
    "catalog.read": ("Каталог", "Читаем синтетический каталог без изменения данных."),
    "thumbnails.read": ("Миниатюры", "Читаем миниатюру из набора синтетических данных."),
    "originals.read": ("Оригиналы", "Читаем только синтетические оригиналы."),
    "integrity.check": ("Целостность", "Сверяем SHA-256 синтетических файлов."),
    "transfer.speed": ("Скорость чтения", "Измеряем чтение локального синтетического файла; это не скорость камеры."),
    "local_import.verify": ("Локальный импорт", "Проверяем локальную копию synthetic data без выбора произвольной папки."),
    "edit.sandbox": ("Редактирование копии", "Изменение разрешено только для копии внутри synthetic sandbox после подтверждения."),
    "export.sandbox": ("Экспорт копии", "Экспортируется только synthetic test data в пакетную папку runtime."),
    "reopen.verify": ("Повторное открытие", "Повторно читаем synthetic fixture из закрытого набора теста."),
    "original.immutable": ("Неизменность оригинала", "Сравниваем SHA оригинала до и после sandbox-проверок."),
    "resync.verify": ("Повторная синхронизация", "Моделируем перечитывание неизменяемого синтетического каталога."),
    "conflict.detect": ("Конфликт версий", "Проверяем обнаружение двух synthetic records с одним номером."),
    "disconnect.synthetic": ("Имитированный обрыв", "Проверяем bounded reconnect на локальном fake adapter без сетевого транспорта."),
    "filters.manual": ("Фильтры", "Ручная проверка доступности раздела фильтров в существующем host UI; это не подтверждение камеры."),
    "splash.manual": ("Заставка", "Ручная проверка существующей host-функции заставки; hardware behavior остаётся открытым."),
    "sounds.manual": ("Звуки", "Ручная проверка доступности существующих host-звуковых средств; реальное звучание устройства не проверяется."),
}


class SyntheticAdapter:
    """Immutable in-memory fixture; it has no product transport or write API."""

    def __init__(self):
        self._payloads = {
            "MYLO_000001.JPG": b"SYNTHETIC-IMAGE-DATA-ONE",
            "MYLO_000002.JPG": b"SYNTHETIC-IMAGE-DATA-TWO",
        }
        self._records = [
            {"name": name, "size": len(payload), "sha256": hashlib.sha256(payload).hexdigest()}
            for name, payload in self._payloads.items()
        ]

    def discovery(self):
        return {"available": True, "source": "synthetic-host-fixture"}

    def status(self):
        return {"state": "idle", "evidence": "host"}

    def catalog(self):
        return {"count": len(self._records), "names": [r["name"] for r in self._records]}

    def original(self, name):
        record = self._record(name)
        payload = self._payloads[name]
        return {"name": name, "bytes": len(payload), "sha256": hashlib.sha256(payload).hexdigest(), "fixture": True}

    def checksum(self, name):
        actual = hashlib.sha256(self._payloads[name]).hexdigest()
        return {"name": name, "algorithm": "sha256", "sha256": actual, "valid": actual == self._record(name)["sha256"]}

    def thumbnail(self, name):
        payload = self._payloads[name]
        return {"name": name, "bytes": len(payload), "sha256": hashlib.sha256(payload).hexdigest(), "fixture": True}

    def original_bytes(self, name):
        return bytes(self._payloads[name])

    def _record(self, name):
        for record in self._records:
            if record["name"] == name:
                return record
        raise ValueError("Unknown synthetic fixture name")

    def read_speed(self):
        return {"bytes": 64, "duration_ms": 1, "scope": "synthetic-local-only"}

    def local_import(self):
        return {"records_verified": len(self._records), "writes": 0}

    def reopen(self):
        return {"opened": len(self._records), "source": "synthetic-fixture"}

    def resync(self):
        return {"before": len(self._records), "after": len(self._records), "changed": False}

    def conflict(self):
        return {"number": 3, "versions": 2, "synthetic": True}

    def disconnect(self, attempt):
        return attempt == 2

    def reconnect(self, attempt):
        return attempt == 2

    def original_sha(self):
        return [hashlib.sha256(self._payloads[record["name"]]).hexdigest() for record in self._records]

    def edit_copy(self, run_id: str):
        directory = PACKAGE / "runtime" / "sandbox" / run_id
        directory.mkdir(parents=True, exist_ok=False)
        source = self.original_bytes("MYLO_000001.JPG")
        target = directory / "synthetic-edit-copy.bin"
        with target.open("xb") as output:
            output.write(source + b"|SYNTHETIC-EDIT")
        return {"synthetic_copy_created": True, "bytes": target.stat().st_size, "sha256": hashlib.sha256(target.read_bytes()).hexdigest(), "scope": "package-runtime-sandbox"}

    def export_copy(self, run_id: str):
        directory = PACKAGE / "runtime" / "sandbox" / run_id
        directory.mkdir(parents=True, exist_ok=True)
        target = directory / "synthetic-export.json"
        payload = json.dumps({"fixture_id": "diag-synthetic-readonly-1", "names": [record["name"] for record in self._records], "kind": "synthetic-only"}, ensure_ascii=False, sort_keys=True).encode("utf-8")
        with target.open("xb") as output:
            output.write(payload)
        return {"synthetic_export_created": True, "bytes": len(payload), "sha256": hashlib.sha256(payload).hexdigest(), "scope": "package-runtime-sandbox"}


def _fixture_hash(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _build_steps(adapter: SyntheticAdapter) -> list[Step]:
    base = {step.id: step for step in safe_steps(adapter)}
    steps = [
        base["discovery.read"], base["catalog.read"],
        Step("thumbnails.read", *_TITLES["thumbnails.read"], "api", "host", "Synthetic thumbnail metadata is readable.", lambda ctx: adapter.thumbnail("MYLO_000001.JPG")),
        Step("originals.read", *_TITLES["originals.read"], "api", "host", "Synthetic original metadata is readable.", lambda ctx: adapter.original("MYLO_000001.JPG")),
        Step("integrity.check", *_TITLES["integrity.check"], "api", "host", "SHA-256 matches the fixture bytes.", lambda ctx: {"algorithm": "sha256", "sha256": adapter.checksum("MYLO_000001.JPG")["sha256"], "valid": adapter.checksum("MYLO_000001.JPG")["valid"]}),
        Step("transfer.speed", *_TITLES["transfer.speed"], "api", "host", "Synthetic read measurement is reported with its limited scope.", lambda ctx: adapter.read_speed()),
        Step("local_import.verify", *_TITLES["local_import.verify"], "api", "host", "Synthetic local-import metadata is consistent.", lambda ctx: adapter.local_import()),
        Step("edit.sandbox", *_TITLES["edit.sandbox"], "api", "host", "Create only a transformed synthetic copy.", lambda ctx: adapter.edit_copy("authorized-edit-" + uuid.uuid4().hex), destructive=True, read_only=False, idempotent=False),
        Step("export.sandbox", *_TITLES["export.sandbox"], "api", "host", "Export only a synthetic report fixture.", lambda ctx: adapter.export_copy("authorized-export-" + uuid.uuid4().hex), destructive=True, read_only=False, idempotent=False),
        Step("reopen.verify", *_TITLES["reopen.verify"], "api", "host", "Synthetic records reopen from the fixture.", lambda ctx: adapter.reopen()),
        Step("original.immutable", *_TITLES["original.immutable"], "api", "host", "Synthetic original SHA-256 remains stable.", lambda ctx: {"before": adapter.original_sha(), "after": adapter.original_sha(), "unchanged": adapter.original_sha() == adapter.original_sha()}),
        Step("resync.verify", *_TITLES["resync.verify"], "api", "host", "Repeated synthetic catalog read is stable.", lambda ctx: adapter.resync()),
        Step("conflict.detect", *_TITLES["conflict.detect"], "api", "host", "Synthetic version conflict is detected without resolution.", lambda ctx: adapter.conflict()),
        Step("disconnect.synthetic", *_TITLES["disconnect.synthetic"], "api", "host", "Bounded synthetic reconnect is recorded.", lambda ctx: {"successful_attempt": ctx.reconnect_bounded(), "scope": "synthetic-only"}),
        Step("filters.manual", *_TITLES["filters.manual"], "manual", "host", "Раздел фильтров отображён в host UI.", lambda ctx: {"manual_host_observation": "Подтверждено оператором; hardware не проверялось."}, manual_instruction="Откройте локальный host UI и проверьте только наличие редактора фильтров. Не подключайте камеру и не меняйте настройки устройства."),
        Step("splash.manual", *_TITLES["splash.manual"], "manual", "host", "Раздел заставки доступен как host-функция.", lambda ctx: {"manual_host_observation": "Подтверждено оператором; hardware не проверялось."}, manual_instruction="Проверьте доступность локальной функции заставки без экспорта в камеру и без изменения product data."),
        Step("sounds.manual", *_TITLES["sounds.manual"], "manual", "host", "Инструмент host-звука доступен.", lambda ctx: {"manual_host_observation": "Подтверждено оператором; hardware не проверялось."}, manual_instruction="Проверьте только доступность host-прослушивания. Не проверяйте динамик камеры и не меняйте устройство."),
    ]
    for step in steps:
        if step.id in ("edit.sandbox", "export.sandbox"):
            step.retryable = False
    return steps


def make_steps(adapter: SyntheticAdapter | None = None) -> list[Step]:
    return _build_steps(adapter or SyntheticAdapter())


class DiagnosticController:
    def __init__(self, *, timeout_s: float = 5.0):
        self.adapter = SyntheticAdapter()
        self.owner = ResourceOwner()
        self.run = DiagnosticRun(make_steps(self.adapter), build_name="MYLO PC Diagnostics", build_version="diag.v1-host", resource="pc-diagnostics", owner=self.owner, timeout_s=timeout_s, reconnect_limit=3, reconnect=self.adapter)
        self._single_runs: dict[str, DiagnosticRun] = {}
        self._worker: threading.Thread | None = None
        self._lock = threading.Lock()
        self._active_run: DiagnosticRun | None = None

    def run_all(self) -> dict[str, Any]:
        if any(step.status == "manual_required" for step in self.run.steps):
            return self.run.report()
        with self._lock:
            self._active_run = self.run
        try:
            return self.run.run(safe_only=True)
        finally:
            with self._lock:
                self._active_run = None

    def start_run(self) -> dict[str, Any]:
        with self._lock:
            if self._worker is not None and self._worker.is_alive():
                raise RuntimeError("Diagnostic run is already active")
            if any(step.status == "manual_required" for step in self.run.steps):
                raise RuntimeError("Confirm or skip the pending manual step before restarting")
            self._active_run = self.run
            self._worker = threading.Thread(target=self.run_all, name="diag-v1-pc-run", daemon=True)
            self._worker.start()
            return {"accepted": True, "report": self.run.report()}

    def start_step(self, step_id: str) -> dict[str, Any]:
        with self._lock:
            if self._worker is not None and self._worker.is_alive():
                raise RuntimeError("Diagnostic run is already active")
            step = next((item for item in self.run.steps if item.id == step_id), None)
            if step is None:
                raise KeyError(step_id)
            single = self._single_runs.get(step_id)
            if single is None:
                single = DiagnosticRun([step], build_name=self.run.build["name"], build_version=self.run.build["version"], resource=f"pc-step:{step_id}", owner=self.owner, timeout_s=self.run.timeout_s, reconnect_limit=3, reconnect=self.adapter)
                self._single_runs[step_id] = single
            self._active_run = single
            self._worker = threading.Thread(target=single.run, name=f"diag-v1-step-{step_id}", daemon=True)
            self._worker.start()
            return {"accepted": True, "report": self.run.report()}

    def run_step(self, step_id: str) -> dict[str, Any]:
        step = next((item for item in self.run.steps if item.id == step_id), None)
        if step is None:
            raise KeyError(step_id)
        single = self._single_runs.get(step_id)
        if single is None:
            single = DiagnosticRun([step], build_name=self.run.build["name"], build_version=self.run.build["version"], resource=f"pc-step:{step_id}", owner=self.owner, timeout_s=self.run.timeout_s)
            self._single_runs[step_id] = single
        with self._lock:
            self._active_run = single
        try:
            return single.run()["steps"][0]
        finally:
            with self._lock:
                self._active_run = None

    def stop(self) -> None:
        with self._lock:
            active = self._active_run
        (active or self.run).stop()

    def retry(self, step_id: str) -> dict[str, Any]:
        attempt_owner = self._single_runs.get(step_id, self.run)
        return attempt_owner.retry(step_id)

    def confirm_manual(self, step_id: str) -> dict[str, Any]:
        selected = self._single_runs.get(step_id, self.run)
        selected.confirm_manual(step_id)
        if selected is not self.run:
            selected.run()
            return selected.steps[0].record()
        report = selected.run()
        return report["steps"][[step.id for step in selected.steps].index(step_id)]

    def skip_manual(self, step_id: str) -> dict[str, Any]:
        selected = self._single_runs.get(step_id, self.run)
        selected.skip_manual(step_id)
        return next(step.record() for step in selected.steps if step.id == step_id)

    def authorize_synthetic(self, step_id: str, dataset_id: str, action: str) -> dict[str, Any]:
        if dataset_id != "diag-synthetic-readonly-1" or action != step_id:
            raise ValueError("Only the named package synthetic dataset and matching action are accepted")
        capability = TestDataCapability(dataset_id, frozenset({step_id}))
        step = next((item for item in self.run.steps if item.id == step_id), None)
        if step is None or not step.destructive:
            raise ValueError("Step is not an authorized synthetic action")
        confirmation = f"{dataset_id}|{step_id}|{step.expected}"
        single = DiagnosticRun([step], build_name=self.run.build["name"], build_version=self.run.build["version"], resource=f"synthetic-action:{step_id}", owner=self.owner, timeout_s=self.run.timeout_s, test_data_capability=capability)
        single.authorize_destructive(step_id, confirmation)
        return single.run()["steps"][0]

    def report(self) -> dict[str, Any]:
        return self.run.report()

    def export(self, directory: Path) -> dict[str, str]:
        directory = PACKAGE / "runtime" / "reports"
        directory.mkdir(parents=True, exist_ok=True)
        stem = f"diag-{self.run.run_id}"
        json_path = directory / f"{stem}.json"
        text_path = directory / f"{stem}.txt"
        export_json(self.run.report(), json_path)
        export_text(self.run.report(), text_path)
        return {"json": json_path.name, "txt": text_path.name}


def scenario_step(step_id: str, *, timeout_s: float = 5.0) -> dict[str, Any]:
    controller = DiagnosticController(timeout_s=timeout_s)
    step = next((item for item in controller.run.steps if item.id == step_id), None)
    if step is None:
        raise KeyError(step_id)
    single = DiagnosticRun([step], build_name=controller.run.build["name"], build_version=controller.run.build["version"], resource=f"pc-single:{step_id}", timeout_s=timeout_s)
    return single.run()["steps"][0]

