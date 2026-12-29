@echo off
setlocal
cd /d "%~dp0.."
if not exist "build\desktop-pack\Scripts\python.exe" (
    python -m venv build\desktop-pack || exit /b 1
)
set "PY=build\desktop-pack\Scripts\python.exe"
if not exist "build\opencode-usb\m08-r2\runtime\node.exe" (
    echo Missing verified Node.js runtime: build\opencode-usb\m08-r2\runtime\node.exe
    exit /b 1
)
"%PY%" -c "import PyInstaller, PIL, serial" 2>nul || (
    "%PY%" -m pip install PyInstaller==6.22.3 Pillow==13.0.0 pyserial==3.5 || exit /b 1
)
"%PY%" -m PyInstaller --paths "%CD%" --noconfirm --windowed --onefile --name US6-MYLO --specpath build --distpath build\desktop --workpath build\freeze --add-data "%CD%\web\index.html:web" --add-data "%CD%\web\app.js:web" --add-data "%CD%\web\style.css:web" --add-data "%CD%\web\splash.js:web" --add-data "%CD%\web\sounds.js:web" --add-data "%CD%\desktop\m08_host.cjs:desktop" --add-data "%CD%\desktop\m08_runner.cjs:desktop" --add-data "%CD%\tools\m08_package.cjs:tools" --add-data "%CD%\docs\contracts\M08-manifest.schema.json:docs/contracts" --add-data "%CD%\simulator\m08_ota.cjs:simulator" --add-data "%CD%\build\codex\m083\vectors\vectors.json:build/codex/m083/vectors" --add-data "%CD%\build\codex\m083\vectors\test-only.pem:build/codex/m083/vectors" --add-data "%CD%\build\codex\m083\vectors\valid.mylo-fw:build/codex/m083/vectors" --add-binary "%CD%\build\opencode-usb\m08-r2\runtime\node.exe:node.exe" desktop\app.py
if errorlevel 1 exit /b 1
copy /y "build\opencode-usb\m08-r2\runtime\node.exe" "build\desktop\node.exe" >nul || exit /b 1
copy /y desktop\CREATE_SHORTCUT.cmd build\desktop\CREATE_SHORTCUT.cmd >nul || exit /b 1
exit /b 0
