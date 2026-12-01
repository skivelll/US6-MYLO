# MYLO Host Foundation Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [x]`) syntax for tracking.

**Goal:** Проверяемый на ПК цикл съёмки, безопасный каталог фотографий и шесть согласованных цветовых пресетов.

**Architecture:** Переносимое ядро C++17 выдаёт команды и принимает результаты с идентификатором операции. Файловый адаптер ПК и RGB565-пресеты тестируются через публичные интерфейсы. Демо исполняет тот же код; драйверы и LVGL не входят в этот первый участок.

**Tech Stack:** C++17, стандартная библиотека, Python 3.10+ как переносимый сборочный runner, GCC/Clang или локальный Zig 0.14.1.

**Spec:** ../specs/2026-12-01-firmware-design.md

## Global Constraints

- Устройство `US6:MYLO`; целевая плата LILYGO T-Camera Plus S3 V1.2.
- Оригинал не перезаписывается; эффекты работают с копией.
- Ядро не зависит от Arduino/LVGL, не ждёт фокус/запись внутри обработчика кнопки.
- Поздние результаты старой операции не меняют текущую.
- На ПК не утверждать проверку камеры, сенсора, USB, зарядки или FPS.
- Реализация вручную в этой сессии: пользователь явно попросил начать, повторного выбора способа исполнения не требуется.

## Review Focus

- Повторное нажатие и удержание кнопки не создают несколько снимков — capture_tests.
- Поздний результат после ошибки/отмены не сохраняет чужой кадр — capture_tests.
- Перезапуск и оставшийся временный файл не приводят к перезаписи — storage_tests.
- Пустые/чужие/повреждённые файлы и границы номера не ломают каталог — storage_tests.
- Неизменность исходного RGB565 и диапазоны каналов, включая чёрный/белый — filters_tests.

## Task 1: Capture state machine and host toolchain

Files: `include/mylo/capture.hpp`, `src/capture.cpp`, `tests/capture_tests.cpp`, `tests/test.hpp`, `tools/run.py`, `tools/bootstrap.py`.

Interfaces: `CaptureController::press()`, `release()`, `focus_result(id, bool)`, `accept_unfocused()`, `capture_result(id, bool)`, `save_result(id, bool)`, `tick(elapsed_ms)`, `cancel()`, `commands()` and read-only `state()/error()/operation()`. Commands identify Focus/Capture/Save/SuccessSound and operation. Buffer ownership remains in adapter; CaptureController only sequences outcomes.

- [x] Write test `one_shot`: press emits Focus; success emits Capture; capture success emits Save; save success returns Preview and emits SuccessSound.
- [x] Run `python tools/run.py test capture`; expect missing implementation failure.
- [x] Implement the interface, 3000 ms focus timeout and stale-event rejection. States Preview/Focusing/FocusFailed/Capturing/Saving/Error. Releasing is required to rearm shutter. `cancel` resets to Preview, invalidates operation, and emits Cancel for the old adapter operation so it releases resources. Errors are cleared by explicit cancel/return to preview. No-card maps to save failure at this stage.
- [x] Add and run repeat/held press, focus failure and timeout, explicit unfocused capture, capture/write failures, late events after cancel and retry, wrong-state completion tests. Expected all PASS.
- [x] Commit task.

## Task 2: Photo directory

Files: `include/mylo/photo_store.hpp`, `src/photo_store.cpp`, `tests/storage_tests.cpp`.

Interfaces: `PhotoStore(root)`, `save_original(vector<uint8_t>) -> SaveResult`, `list(offset, limit) -> vector<Photo>`. Photo contains number and path; results distinguish InvalidJpeg/Unavailable/Exhausted/WriteFailed. Single writer per store/root; tests and demo must not share their root. No delete API in this slice.

- [x] Write restart/no-overwrite integration test: save JPEG bytes, reconstruct store, save again; first file unchanged and names MYLO_000001.JPG / MYLO_000002.JPG.
- [x] Run `python tools/run.py test storage`; expect missing implementation failure.
- [x] Implement numbered files under DCIM/100MYLO. Reserve both final and temporary names; skip unrelated names; recover counter from directory. Validate JPEG framing (not full decoding), write/close temporary file, rename without intentional replacement; document exclusive single-writer precondition and lack of FAT crash guarantees.
- [x] Test stale temporary name, range 999999, missing/unusable root, malformed JPEG, paging, unrelated names. Expected all PASS.
- [x] Commit task.

## Task 3: Filter catalogue and CPU transforms

Files: `include/mylo/filters.hpp`, `src/filters.cpp`, `tests/filters_tests.cpp`.

Interfaces: enum `FilterId` with Clean/WarmMemory/Summer2007/ColdYard/PinkNoise/Mono; `filter_name(FilterId)`, `filter_rgb565(FilterId, const uint16_t*, uint16_t*, size_t) -> bool`. Non-overlapping input/output buffers; exact in-place use allowed; partial overlap rejected. Unknown enum rejected. Clean is bit-exact. Zero count accepts null buffers.

- [x] Write clean bit-exact/source-unchanged test and names test for all six Russian labels.
- [x] Run `python tools/run.py test filters`; expect missing implementation failure.
- [x] Implement bounded integer per-pixel transforms, no full-frame allocation. Seed visual character from spec; fixed values are provisional until real camera review.
- [x] Add neutral grey becomes warm/cold/pink tests, red/green/blue luminance ordering, in-place vs separate, invalid/null/overlap, colour gamut endpoints. Expected all PASS.
- [x] Commit task.

## Task 4: Reproducible demo, CI and documentation

Files: `examples/host_demo.cpp`, `.github/workflows/host.yml`, `README.md`, `docs/STATUS.md`.

Consumes task 1–3 interfaces. Demo takes a real JPEG path and output directory, runs simulated focus/capture and real PhotoStore write, reports saved path; it does not claim to apply filters to JPEG. Separate generated RGB565 chart is exported as six PPM images using the actual transform, not a duplicate Python implementation.

- [x] Run tests and demo build using `python tools/run.py all`; verify all test executables and compiler warnings.
- [x] Run demo on a generated valid test JPEG; decode copied file independently, compare source bytes; inspect six chart previews, label synthetic input clearly.
- [x] Add Linux GCC and Windows Zig CI. Document bootstrap, commands, boundaries, exclusive store ownership, implemented/deferred features and hardware checklist. Mark task statuses.
- [x] Final fresh-agent review of code/spec, fix material findings with regression tests, run full suite; commit verified changes.

The longer product roadmap remains in the spec. This plan intentionally finishes a reusable first slice rather than placeholder firmware drivers.
