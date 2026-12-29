# Windows Studio · пробная упаковка по рецепту 7 cam opencode

## После объединения Cam 6

Используйте PowerShell в чистой рабочей копии каталога `build/opencode-lead/remaining-wave-merge-2026-12-23` с сохранённой структурой репозитория. Потребуется около 1–2 ГиБ свободного места. Зависимости берутся с диска. Камеру не подключайте.

**Источник `$approvedSHA`** — SHA-256 файла `SOURCE-SHA256SUMS.txt`, который 5 cam opencode укажет в положительном заключении по этой редакции. Вставьте 64 шестнадцатеричные цифры из заключения. Локальный `Get-FileHash` служит для сравнения. Не подставляйте вместо утверждённого значения локальный результат, сумму общего индекса, прежней базы или EXE. До подтверждения допускается только техническая проверка состава с явно обозначенной контрольной суммой проверяемого снимка.

### Проверка состава без сборки

```powershell
$ErrorActionPreference = 'Stop'
$win = (Resolve-Path 'source/packaging/windows').Path
$py = (Resolve-Path '../../desktop-pack/Scripts/python.exe').Path
$node = (Resolve-Path '../../opencode-usb/m08-r2/runtime/node.exe').Path
$mergedSource = (Resolve-Path 'source').Path
$mergedManifest = (Resolve-Path 'SOURCE-SHA256SUMS.txt').Path
$approvedSHA = (Read-Host 'SOURCE-SHA256SUMS.txt SHA-256').Trim()
if ($approvedSHA -notmatch '^[0-9a-f]{64}$') { throw 'Invalid digest' }
if ((Get-FileHash $mergedManifest -Algorithm SHA256).Hash -ne $approvedSHA) { throw 'Manifest mismatch' }
if ((Get-FileHash "$mergedSource/desktop/serial_camera.py").Hash -ne '276927ef5a08ac3130e04485b0025f4c83f9564412e117ab947d55bd99f18077') { throw 'Transport mismatch' }
$inputs = @('--source',$mergedSource,'--manifest',$mergedManifest,'--manifest-sha',$approvedSHA)
& $py -B "$win/build_trial.py" @inputs --inventory-only
if ($LASTEXITCODE) { throw 'Inventory failed' }
```

### Только после приёмки и отдельного разрешения владельца

Продолжайте в той же сессии с утверждённой суммой. Выберите новое имя каталога. Нужны локальный Playwright-core из `build/web-deps/node_modules` и Edge. Для другого Chromium укажите абсолютный путь к нему в `$env:MYLO_SMOKE_BROWSER`.

```powershell
$run = 'merged-pc-01'
if (Test-Path $run) { throw 'Choose a new run directory' }
& $py -B "$win/build_trial.py" @inputs --run $run
if ($LASTEXITCODE) { throw 'Build failed; see logs/build.log' }
& $py -B "$win/audit_package.py" $run
if ($LASTEXITCODE) { throw 'Archive or runtime check failed' }
& "$win/verify_shortcuts.ps1" -Run $run
& $node "$win/browser_smoke.cjs" $run smoke-01
if ($LASTEXITCODE) { throw 'Browser smoke failed' }
& $node "$win/browser_smoke.cjs" $run library-01 --library-only
if ($LASTEXITCODE) { throw 'Library smoke failed' }
Get-FileHash "$run/portable/US6-MYLO.exe" -Algorithm SHA256
```

Сохраните новый SHA, `$run/inputs.json`, сведения о версиях инструментов и результаты проверок. Рецепт сверяет Node с записью R7 и включает диагностику ПК, mobile-next и виртуальный M08 с открытым тестовым ключом. Не используйте `desktop/package.cmd` с прежним списком ресурсов. `CAM6-HANDOFF.md` описывает исторический опыт 7 cam opencode; переносить прежний EXE нельзя.

Для ручной проверки скопируйте пять файлов из `portable` в пустую папку. `START_LOCAL.cmd` открывает автономный редактор, `START_DEMO.cmd` — четыре тестовых JPEG. Выполните `CREATE_SHORTCUT.cmd` в конечной папке и повторите после переноса. Для выхода нажмите «Выход». Запуск EXE без аргументов выбирает режим камеры и не входит в автономную проверку.
