"""Explicit local virtual-test adapter for the M08 Node host model."""
import base64
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import uuid

MAX_PACKAGE = 6_557_780


class M08Service:
    def __init__(self, data_root, project_root, fixture_root=None):
        self.root = Path(project_root).resolve()
        self.resource_root = Path(getattr(sys, "_MEIPASS", self.root)).resolve() if getattr(sys, "frozen", False) else self.root
        # Test-only fixture roots are injected by isolated Python tests.  They
        # are never read from an HTTP request, package, or browser value.
        self.fixture_root = Path(fixture_root).resolve() if fixture_root else self.resource_root
        self.data = Path(data_root).resolve()
        self.history_path = self.data / "m08-history.json"
        self.device_path = self.data / "m08-virtual-device.json"
        self.record_path = self.data / "m08-operation.json"
        self.log_path = self.data / "m08-host.log"
        self.data.mkdir(parents=True, exist_ok=True)
        self.mode = "production"
        self.lock = threading.RLock()
        self.closing = False
        self.job = None
        self.child = None
        self.last_op_id = None
        self.checked = None
        self.check_epoch = 0
        self._recover_record()

    def node(self):
        if getattr(sys, "frozen", False):
            candidates = [self.resource_root / "node.exe" / "node.exe",
                          self.resource_root / "node.exe",
                          Path(sys.executable).with_name("node.exe")]
            for bundled in candidates:
                if bundled.is_file():
                    return str(bundled)
            return None
        return shutil.which("node")

    def resource(self, relative):
        candidate = self.resource_root.joinpath(*Path(relative).parts)
        if not candidate.is_file():
            raise FileNotFoundError(f"\u041d\u0435\u0434\u043e\u0441\u0442\u0430\u044e\u0449\u0438\u0439 \u0440\u0435\u0441\u0443\u0440\u0441 M08: {candidate}")
        return candidate

    def status(self):
        with self.lock:
            record = self._read_record()
            history = self._read_history()
            if not history and record and record.get("phase") == "CONFIRMED" and record.get("result"):
                history = [record["result"]]
            job = {k:v for k,v in (self.job or {}).items() if k not in ("worker","temp")}
            if record and self.last_op_id is None:
                self.last_op_id = record["op_id"]
                job = self._record_job(record)
            elif record and record.get("op_id") == self.last_op_id and not job.get("running"):
                job = self._record_job(record)
        return {"mode": self.mode, "installAllowed": False,
                "device": self.virtual_status() if self.mode == "virtual-test" else None,
                "job": job, "history": history[-100:]}

    def _read_history(self):
        try:
            value = json.loads(self.history_path.read_text(encoding="utf-8"))
            return value if isinstance(value, list) else []
        except (OSError, ValueError, TypeError):
            return []

    def _append_history(self, result):
        history = self._read_history()
        history.append(result)
        temp = self.history_path.with_name(self.history_path.name + ".tmp-" + uuid.uuid4().hex)
        try:
            temp.write_text(json.dumps(history[-100:], ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
            os.replace(temp, self.history_path)
        finally:
            temp.unlink(missing_ok=True)

    @staticmethod
    def _record_job(record):
        return {"running": False, "op_id": record["op_id"], "package_id": record.get("package_id"),
                "phase": record["phase"], "progress": record.get("progress", []),
                "result": record.get("result"), "error": record.get("error")}

    def _read_record(self):
        try:
            record = json.loads(self.record_path.read_text(encoding="utf-8"))
            if (record.get("schema") != 1 or not isinstance(record.get("op_id"), str)
                    or not isinstance(record.get("phase"), str)):
                return None
            return record
        except (OSError, ValueError, AttributeError, TypeError):
            return None

    def _write_record(self, record, fail_at=None):
        if record.get("phase") == "CONFIRMED" and getattr(self, "_r4_fail_confirm_writes", 0):
            self._r4_fail_confirm_writes -= 1
            raise OSError("injected final-confirmation persistence failure")
        self.data.mkdir(parents=True, exist_ok=True)
        raw = json.dumps(record, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
        temp = self.record_path.with_name(self.record_path.name + ".tmp-" + uuid.uuid4().hex)
        if fail_at == "before_temp":
            raise OSError("injected record failure before temp creation")
        try:
            with temp.open("xb") as stream:
                stream.write(raw)
                if fail_at == "after_write":
                    raise OSError("injected record failure after write")
                stream.flush()
                os.fsync(stream.fileno())
                if fail_at == "after_fsync":
                    raise OSError("injected record failure after fsync")
            check = json.loads(temp.read_text(encoding="utf-8"))
            if check != record:
                raise OSError("M08 operation record readback mismatch")
            if fail_at == "after_readback":
                raise OSError("injected record failure after readback")
            for attempt in range(5):
                try:
                    if fail_at == "before_replace":
                        raise OSError("injected record failure before replace")
                    os.replace(temp, self.record_path)
                    break
                except PermissionError:
                    if attempt == 4:
                        raise
                    time.sleep(0.02 * (attempt + 1))
                except OSError:
                    raise
            if fail_at == "after_replace":
                raise OSError("injected record failure after replace")
        finally:
            temp.unlink(missing_ok=True)

    def _recover_record(self):
        record = self._read_record()
        if not record:
            return
        self.last_op_id = record["op_id"]
        if record["phase"] in ("STARTING", "RUNNING", "ACTIVATING", "REBOOTING"):
            record.update(phase="RECOVERY_REQUIRED", result=None,
                          error="Host was interrupted; inspect virtual device before a new operation")
            record["updated_at"] = time.time()
            self._write_record(record)

    def virtual_status(self):
        previous = None
        try:
            # Device state survives Studio restarts in the host-only fixture.
            previous = json.loads(self.device_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            pass
        record = self._read_record()
        if record and record.get("phase") in ("CONFIRMED", "ROLLED_BACK", "RECOVERY_REQUIRED", "FAILED") and isinstance(record.get("device"), dict):
            previous = record["device"]
        state = previous or {}
        running = state.get("running", 0)
        return {"device_id": "synthetic-camera", "product": "US6:MYLO",
                "board_id": "lilygo-t-camera-plus-s3-v1.2", "chip": "ESP32-S3",
                "chip_rev": 1, "settings": 2, "channel": "mylo", "version": state.get("version", "1.0.0"),
                "build_id": state.get("build_id", "a"*24), "release_seq": state.get("release_seq", 10),
                "update_api": 1, "slot_bytes": 6553600, "flash_bytes": 16777216,
                "layout_sha256": "bd0f7954aca2ef7d925ee21aaa1f3dc8822d1d6ce5cbbd26a135e5886bfff6ce",
                "bootloader_sha256": "1051ac3e564bb9368a635af94a219d01c6263dc7a89a5e132bd01fef925026a2",
                "running": running, "boot": running, "target": 1-running, "confirmed": True, "rollback": True,
                "source": "synthetic-fixture"}

    def enable_virtual(self):
        with self.lock:
            if self.job and self.job.get("running"):
                raise ValueError("Дождитесь завершения текущей виртуальной операции")
            self._invalidate_check()
            self.mode = "virtual-test"
            self.job = {"running": False, "phase": "IDLE"}
        return self.status()

    def enable_virtual_from_request(self, body):
        if body != {"mode": "virtual-test"}:
            raise ValueError("Virtual test mode включается только явным локальным действием")
        return self.enable_virtual()

    def disable_virtual(self):
        with self.lock:
            if self.job and self.job.get("running"):
                raise ValueError("Виртуальная операция выполняется")
            self._invalidate_check()
            self.mode = "production"
            self.job = {"running": False, "phase": "IDLE"}
        return self.status()

    def reconcile_virtual(self, op_id, device_id):
        with self.lock:
            record = self._read_record()
            if (self.mode != "virtual-test" or not record or record.get("op_id") != op_id
                    or record.get("device_id") != device_id
                    or record.get("phase") not in ("RECOVERY_REQUIRED", "FAILED")):
                raise ValueError("Virtual operation does not match recovery record")
            current = self.virtual_status()
            expected = record.get("device", {})
            if record.get("service_required"):
                raise RuntimeError("RECOVERY_REQUIRED")
            if record.get("phase") == "RECOVERY_REQUIRED" and current.get("build_id") != expected.get("build_id", "a" * 24):
                raise RuntimeError("Virtual device differs from last verified state")
            record.update(phase="FAILED", result=None,
                          error="Explicit reconciliation found no confirmed proof; safe to start a new operation",
                          updated_at=time.time())
            self._write_record(record)
            self.last_op_id = op_id
            self.job = self._record_job(record)
        return self.status()

    def _invalidate_check(self):
        self.check_epoch += 1
        self.checked = None

    def _can_inspect(self):
        if self.mode != "virtual-test" or self.closing:
            raise PermissionError("Production: installAllowed=false")
        if (self.job or {}).get("running") or (self._read_record() or {}).get("phase") == "RECOVERY_REQUIRED":
            raise RuntimeError("Проверка заблокирована")

    def inspect_virtual(self, payload):
        with self.lock:
            self._can_inspect()
            self._invalidate_check()
            epoch = self.check_epoch
            device = self.virtual_status()
        node = self.node()
        if not node or not 12 <= len(payload) <= MAX_PACKAGE:
            raise ValueError("Проверка недоступна")
        try:
            response = subprocess.run([node, str(self.resource('desktop/m08_inspect.cjs')), json.dumps(device)],
                                      input=payload, capture_output=True, check=True, timeout=15,
                                      creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
            report = json.loads(response.stdout)
        except subprocess.SubprocessError as exc:
            raise RuntimeError("Проверка недоступна") from exc
        with self.lock:
            self._can_inspect()
            if epoch != self.check_epoch or device != self.virtual_status():
                raise RuntimeError("Статус изменился")
            if (report.get('stage') == 'CHECKED' and report.get('compatible') is True
                    and report.get('installAllowed') is False and report.get('errors') == []):
                report['op_id'] = uuid.uuid4().hex
                self.checked = (report['op_id'], report['package_id'], hashlib.sha256(payload).digest(), device)
            return report

    def start_checked(self, encoded, consent, op_id):
        with self.lock:
            self._can_inspect()
            payload = base64.b64decode(encoded, validate=True)
            end = 10 + int.from_bytes(payload[8:10], 'little')
            if consent is not True or self.checked != (op_id, hashlib.sha256(payload[:end]).hexdigest(),
                                                       hashlib.sha256(payload).digest(), self.virtual_status()):
                raise PermissionError("Повторите проверку и подтвердите запуск")
            return self.start(encoded, consent, op_id)

    def start(self, package_b64, consent, op_id, fault=None):
        if self.mode != "virtual-test":
            raise PermissionError("Production installAllowed=false")
        if consent is not True:
            raise ValueError("Требуется явное подтверждение")
        if not isinstance(op_id, str) or len(op_id) != 32 or any(c not in "0123456789abcdef" for c in op_id):
            raise ValueError("Некорректный operation ID")
        if not isinstance(package_b64, str) or len(package_b64) > ((MAX_PACKAGE + 2) // 3) * 4:
            raise ValueError("Размер пакета вне диапазона")
        try:
            package = base64.b64decode(package_b64, validate=True)
        except ValueError as exc:
            raise ValueError("Некорректная локальная передача пакета") from exc
        if not 12 <= len(package) <= MAX_PACKAGE:
            raise ValueError("Размер пакета вне диапазона")
        with self.lock:
            self._invalidate_check()
            if self.closing:
                raise RuntimeError("Host is shutting down")
            if self.job and self.job.get("running"):
                raise ValueError("Виртуальная операция уже выполняется")
            if op_id == self.last_op_id:
                raise ValueError("operation ID already used")
            previous = self._read_record()
            if previous and previous["phase"] in ("STARTING", "RUNNING", "ACTIVATING", "REBOOTING", "RECOVERY_REQUIRED"):
                raise RuntimeError("\u041f\u0440\u0435\u0434\u044b\u0434\u0443\u0449\u0430\u044f \u0432\u0438\u0440\u0442\u0443\u0430\u043b\u044c\u043d\u0430\u044f \u043e\u043f\u0435\u0440\u0430\u0446\u0438\u044f \u0442\u0440\u0435\u0431\u0443\u0435\u0442 \u0441\u0432\u0435\u0440\u043a\u0438")
            current = dict(self.virtual_status())
            expected = {k: current[k] for k in current}
            if len(package) < 12 or package[:8] != b"MYLOFW01":
                raise ValueError("Некорректный пакет")
            manifest_size = int.from_bytes(package[8:10], "little")
            signed_end = 10 + manifest_size
            if signed_end + 2 > len(package):
                raise ValueError("Некорректный пакет")
            signature_size = int.from_bytes(package[signed_end:signed_end + 2], "little")
            signed_end += 2 + signature_size
            if signed_end > len(package):
                raise ValueError("Некорректный пакет")
            package_id = hashlib.sha256(package[:10 + manifest_size]).hexdigest()
            try:
                manifest = json.loads(package[10:10 + manifest_size].decode("utf-8"))
                image = package[signed_end:]
                expected_package = {"package_id": package_id,
                                    "image_sha256": hashlib.sha256(image).hexdigest(),
                                    "version": manifest["version"],
                                    "build_id": manifest["build_id"],
                                    "release_seq": manifest["release_seq"]}
            except (KeyError, TypeError, ValueError, UnicodeDecodeError) as exc:
                raise ValueError("Некорректный manifest пакета") from exc
            prior_history = self._read_history()
            previous_proof = (prior_history[-1] if prior_history else {})
            expected_proof = {**expected_package, "device_id": expected["device_id"],
                              "previous": {"version": expected["version"],
                                           "build_id": expected["build_id"],
                                           "release_seq": expected["release_seq"],
                                           "running": expected["running"],
                                           "image_sha256": previous_proof.get("image_sha256")}}
            node = self.node()
            if not node:
                raise RuntimeError("Node.js host runtime недоступен; portable пакет должен содержать node.exe")
            try:
                runner = self.resource("desktop/m08_runner.cjs")
                self.resource("desktop/m08_host.cjs")
                self.resource("tools/m08_package.cjs")
                self.resource("simulator/m08_ota.cjs")
                self.resource("build/codex/m083/vectors/test-only.pem")
                self.resource("build/codex/m083/vectors/vectors.json")
            except FileNotFoundError as exc:
                raise RuntimeError(str(exc)) from exc
            self.data.mkdir(parents=True, exist_ok=True)
            folder = Path(tempfile.mkdtemp(prefix="m08-", dir=self.data))
            package_path = folder / "selected.mylo-fw"
            config_path = folder / "request.json"
            result_path = folder / "result.json"
            progress_path = folder / "progress.json"
            package_path.write_bytes(package)
            config_path.write_text(json.dumps({"mode": "virtual-test", "root": str(self.fixture_root),
                "packagePath": str(package_path), "historyPath": str(self.history_path),
                "devicePath": str(self.device_path),
                "operationRecordPath": str(self.record_path), "operationId": op_id,
                "progressPath": str(progress_path), "consent": True, "failPoint": fault,
                "deviceOverride": getattr(self, "_r6_device_override", {"device_id":"synthetic-camera"}),
                "expectedDevice": expected, "expectedProof": expected_proof}), encoding="utf-8")
            self.last_op_id = op_id
            record = {"schema": 1, "op_id": op_id, "package_id": package_id,
                      "device_id": expected["device_id"], "phase": "STARTING", "progress": [],
                      "result": None, "error": None, "device": expected, "updated_at": time.time()}
            self._write_record(record)
            self.job = {"running": True, "op_id": op_id, "package_id": package_id,
                        "phase": "Подготовка", "progress": [], "result": None}
            thread = threading.Thread(target=self._run,
                args=(node, runner, config_path, result_path, progress_path, folder, op_id, package_id,
                      expected_proof), daemon=False)
            thread.start()
            self.worker = thread
            self.job["worker"] = thread
            self.job["temp"] = folder
        return self.status()

    def _run(self, node, runner, config, result_path, progress_path, temp, op_id, package_id, expected_proof):
        process = None
        try:
            progress = None
            # Node writes progress atomically while the synchronous simulator
            # runs. Poll it concurrently with the process, never wait for the
            # result file before launching the process.
            with self.lock:
                self.job["phase"] = "Проверка пакета"
            try:
                log = self.log_path.open("ab", buffering=0)
                self._log("START", {"node": node, "runner": str(runner), "config": str(config),
                                     "result": str(result_path)})
                process = subprocess.Popen([node, str(runner), str(config), str(result_path)],
                    cwd=self.resource_root, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
                    creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
                with self.lock:
                    self.child = process
            except OSError as exc:
                self._log("SPAWN_ERROR", {"error": repr(exc)})
                raise RuntimeError("Не удалось запустить host-валидатор") from exc
            started = __import__("time").monotonic()
            while process.poll() is None:
                try:
                    next_progress = json.loads(progress_path.read_text(encoding="utf-8"))
                    if isinstance(next_progress, list) and next_progress != progress:
                        progress = next_progress
                        with self.lock:
                            self.job["progress"] = progress
                            self.job["phase"] = progress[-1].get("phase", "Передача") if progress else "Проверка пакета"
                            record = self._read_record() or {}
                            record.update(phase="RUNNING", progress=progress, updated_at=time.time())
                            self._write_record(record)
                except (OSError, ValueError, TypeError):
                    pass
                if __import__("time").monotonic() - started > 120:
                    break
                threading.Event().wait(0.05)
            if process.poll() is None:
                self._stop_process(process)
                raise TimeoutError("Виртуальная модель превысила лимит 120 секунд")
            process.wait()
            response = json.loads(result_path.read_text(encoding="utf-8")) if result_path.exists() else {}
            with self.lock:
                record = self._read_record() or {}
                returned = response.get("result") or {}
                result = response.get("result") or {}
                bound = (record.get("op_id") == op_id and record.get("package_id") == package_id
                         and record.get("device_id") == expected_proof["device_id"]
                         and bool(record.get("simulator_op_id"))
                         and result.get("op_id") == op_id
                         and result.get("simulator_op_id") == record.get("simulator_op_id")
                         and result.get("package_id") == expected_proof["package_id"]
                         and result.get("device_id") == record.get("device_id")
                         and result.get("installAllowed") is False)
                confirmed_valid = (bound and result.get("phase") == "CONFIRMED"
                                   and all(result.get(key) == expected_proof[key]
                                           for key in ("image_sha256", "version", "build_id", "release_seq")))
                previous = expected_proof["previous"]
                rollback_valid = (bound and result.get("phase") == "ROLLED_BACK"
                                  and result.get("version") == previous["version"]
                                  and result.get("build_id") == previous["build_id"]
                                  and result.get("release_seq") == previous["release_seq"]
                                  and result.get("slot") == previous["running"]
                                  and result.get("image_sha256") == previous["image_sha256"])
                if (process.returncode == 0 and response.get("ok")
                        and rollback_valid):
                    record.update(phase="ROLLED_BACK", progress=returned.get("progress", []),
                                  result=returned, error="Health self-test rejected candidate; previous confirmed state restored",
                                  device={"version": previous["version"], "build_id": previous["build_id"],
                                         "release_seq": previous["release_seq"], "running": previous["running"],
                                         "sha256": previous["image_sha256"]},
                                  updated_at=time.time())
                    self._write_record(record)
                    self.job = self._record_job(record)
                elif process.returncode == 0 and response.get("ok") and confirmed_valid:
                    result = response["result"]
                    state = {"version": result["version"], "build_id": result["build_id"],
                             "release_seq": result["release_seq"], "running": result["slot"],
                             "sha256": result["image_sha256"]}
                    final_record = dict(record)
                    final_record.update(phase="CONFIRMED", progress=result.get("progress", []), result=result,
                                        error=None, device=state, updated_at=time.time())
                    self._write_record(final_record)
                    record = final_record
                    self._append_history(result)
                    self.device_path.unlink(missing_ok=True)
                    self.job = self._record_job(record)
                else:
                    error = response.get("error") or "Operation proof mismatch"
                    service_required = response.get("phase") == "RECOVERY_REQUIRED"
                    record.update(phase="RECOVERY_REQUIRED" if service_required or response.get("phase") in ("INTERRUPTED", "UNCONFIRMED") else "FAILED",
                                  service_required=service_required,
                                  result=None, error=error, updated_at=time.time())
                    self._write_record(record)
                    self._log("RUN_FAILED", {"code": process.returncode, "response": response})
                    self.job = self._record_job(record)
        except Exception as exc:
            self._log("HOST_ERROR", {"error": repr(exc)})
            with self.lock:
                persisted = self._read_record()
                record = persisted or {"schema": 1, "op_id": op_id, "package_id": package_id,
                                       "device_id": "synthetic-camera", "device": dict(self.virtual_status())}
                if record.get("op_id") != op_id or record.get("phase") == "CONFIRMED":
                    record = {"schema": 1, "op_id": op_id, "package_id": package_id,
                              "device_id": "synthetic-camera", "device": dict(self.virtual_status())}
                record.update(phase="FAILED", result=None, error=str(exc) or "Не удалось подтвердить результат",
                              updated_at=time.time())
                self._write_record(record)
                self.job = self._record_job(record)
        finally:
            if process is not None and process.poll() is None:
                self._stop_process(process)
            if "log" in locals():
                log.close()
            with self.lock:
                if self.child is process:
                    self.child = None
            shutil.rmtree(temp,ignore_errors=True)

    def _log(self, event, fields):
        try:
            record = {"event": event, **fields}
            with self.log_path.open("a", encoding="utf-8") as stream:
                stream.write(json.dumps(record, ensure_ascii=False) + "\n")
        except OSError:
            pass

    @staticmethod
    def _stop_process(process):
        if process.poll() is not None:
            return
        process.terminate()
        try:
            process.wait(timeout=2)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=2)

    def lifecycle_snapshot(self):
        with self.lock:
            worker = getattr(self, "worker", None)
            child = self.child
            return {"closing": self.closing,
                    "worker_alive": bool(worker and worker.is_alive()),
                    "child_running": bool(child and child.poll() is None),
                    "phase": (self.job or {}).get("phase"),
                    "running": bool((self.job or {}).get("running"))}

    def close(self):
        with self.lock:
            self.closing = True
            worker = getattr(self, "worker", None)
            child = self.child
            if child and child.poll() is None:
                self._stop_process(child)
        if worker and worker.is_alive():
            worker.join(timeout=125)
        if worker and worker.is_alive():
            self._log("CLOSE_TIMEOUT", {"error": "host worker did not stop within 125 seconds"})
        if child and child.poll() is None:
            self._stop_process(child)
        if worker and worker.is_alive():
            worker.join(timeout=2)

