@echo off
setlocal
cd /d "%~dp0.."
if not exist "build\desktop-pack\Scripts\python.exe" (
    python -m venv build\desktop-pack || exit /b 1
)
set "PY=build\desktop-pack\Scripts\python.exe"
"%PY%" -c "import PyInstaller, PIL, serial" 2>nul || (
    "%PY%" -m pip install PyInstaller==6.22.3 Pillow==13.0.0 pyserial==3.5 || exit /b 1
)
"%PY%" -m PyInstaller --paths "%CD%" --noconfirm --windowed --onefile --name US6-MYLO --specpath build --distpath build\desktop --workpath build\freeze --add-data "%CD%\web\index.html:web" --add-data "%CD%\web\app.js:web" --add-data "%CD%\web\style.css:web" --add-data "%CD%\web\splash.js:web" --add-data "%CD%\web\sounds.js:web" desktop\app.py
if errorlevel 1 exit /b 1
copy /y desktop\CREATE_SHORTCUT.cmd build\desktop\CREATE_SHORTCUT.cmd >nul || exit /b 1
call build\desktop\CREATE_SHORTCUT.cmd
exit /b %errorlevel%
