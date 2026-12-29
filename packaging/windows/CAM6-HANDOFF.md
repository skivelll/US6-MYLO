# Cam 6: готовность Windows-упаковки

Статус: **PC packaging trial passed; not a candidate.** Не прошивать и не выдавать как готовый продукт.

- Пробный файл относительно папки Cam 7: `trial-01/portable/US6-MYLO.exe`. Размер 58 655 837 байт. SHA-256 `7dff4f30fc445a9a0220a29897efa08b4708dbd9bf529238c2e9818eeacda11d`.
- Исходная проверенная база: `build/opencode-lead/diagnostics-integration-2026-12-23/source/`. Её manifest: `27084e2b5a8a11026dd9ce47c3633d3c039e629d74cd5b573c89fa1c01e70468`; 168/168 совпали до и после. Полные исходные SHA, пути, версии инструментов и вызов PyInstaller лежат в `trial-01/inputs.json`.
- Существенная граница: здесь `desktop/serial_camera.py` = `129b4d6677933a132b37eaac26b31eb17889926d28da27305c1150af04798774`. В следующей объединённой базе сверить принятый `276927ef5a08ac3130e04485b0025f4c83f9564412e117ab947d55bd99f18077`. Cam 7 проверил его на диске в USB integration-snapshot и integrated-m04. Cam 2 под отдельным ревью не подмешивался.
- 35 проверок архива/иконки/runtime, 2 проверки создаваемых ярлыков, 62 проверки launch/demo/diagnostic gate, 43 проверки импорта и повтора локальной библиотеки. В пяти запусках был реальный Chromium, профиль одноразовый. Папка с кириллицей, четыре синтетических оригинала с одинаковыми SHA после импорта и повторного запуска, отсутствие session.json/слушателя после выхода и installAllowed=false подтверждены.
- Что перенять: только рецепт упаковки, allowlist ресурсов, два EXE-лаунчера и тесты. Не переносить этот EXE в новый пакет. После принятия объединённого source и его manifest составить новый набор SHA, выполнить `BUILD-INSTRUCTIONS.md → После объединения Cam 6` и повторить обе группы browser smoke. Любой конфликт базы или изменение состава встраиваемых файлов требует повторного ревью.
- Пакет находится в `build/opencode-lead/next-wave-2026-12-23/remaining/cam7-windows-packaging/`. Пример PowerShell (из корня репозитория после определения переменных и проверки transport/manifest как в инструкции):

      & $py -B "$cam7/build_trial.py" --run merged-pc-01 --source $mergedSource --manifest $mergedManifest --manifest-sha $approvedSHA

Не запускать команду теперь без принятой объединённой базы. Установщик, цифровая подпись и SmartScreen, реальное железо/SD/USB/Wi-Fi и аппаратная приёмка не входят в этот результат.
