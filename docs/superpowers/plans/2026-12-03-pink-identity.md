# Pink identity Implementation Plan

> **For agentic workers:** Execute assigned tasks through subagents, with an independent reviewer before delivery. User explicitly requested execution and final review of a ready solution.

**Goal:** Рабочий розовый интерфейс и два анимированных загрузчика для проверки пользователем.
**Architecture:** Существующий DeviceUi остаётся общим для платы/симулятора. Лёгкий header-only LVGL loader имеет собственный lifecycle. Симулятор предоставляет отдельный режим просмотра анимаций.
**Tech Stack:** C++17, LVGL 8.3.11, SDL2.
**Spec:** ../specs/2026-12-03-pink-identity-design.md

## Global Constraints
- 240×240, кириллица, 42px зоны касания, нет тонирования фото.
- Существующие semantic control IDs и поведение навигации сохранить.
- Не добавлять фиктивные проценты и искусственные задержки операций.
- Не прошивать плату, не менять сторонние проекты.

## Review Focus
- Длинные ошибки не перекрывают кнопки.
- QR остаётся чёрно-белым с quiet zone.
- Таймер/анимация удаляются вместе с loader.
- Прозрачный/розовый текст не снижает контраст на кнопках.
- Блокирующие операции не выдают себя за асинхронные.

### Task 1: Theme (agent theme)
Files: ui/device_ui.cpp, include/mylo/device_ui.hpp.
- [x] Перекрасить экраны и состояния кнопок, сохранив геометрию/ID.
- [x] Проверить ошибки, фото, QR и навигацию.
Interface: existing DeviceUi public API; new loader integration coordinated with root.

### Task 2: Mascot/loaders and preview (agent loaders)
Files: ui/mylo_loader.hpp, simulator/main.cpp.
Interface: mylo::create_loader(lv_obj_t* parent, bool large) -> lv_obj_t*; returned object owns lifecycle.
- [x] Создать кошку/сигару средствами LVGL, цикл скуривания с дымом.
- [x] Добавить --identity-preview и --identity-snapshot (headless framebuffer captures).
- [x] Проверить цикл, удаление, многократное создание и возврат в рабочий UI.

### Task 3: Integration and delivery (root)
Files: docs/UI_DESIGN.md, launch scripts, preview artifacts, integration only after agent edits.
- [x] Собрать python tools/build_ui.py и запустить python tools/run.py all.
- [x] Снять экраны и анимации для пользователя; сохранить запускаемый preview.
- [x] Проверить доступную сборку ESP32.

### Task 4: Independent review (agent reviewer)
- [x] Проверить код/сборки и реальные framebuffer snapshots по spec.
- [x] Сообщить дефекты с конкретными файлами и условиями.
- [x] Исправить найденное и повторить затронутые проверки перед выдачей.
