@echo off
setlocal
cd /d "%~dp0.."
if not exist "build\desktop-pack\Scripts\python.exe" (
    python -m venv build\desktop-pack || exit /b 1
)
set "PY=build\desktop-pack\Scripts\python.exe"
"%PY%" -c "import PyInstaller, PIL" 2>nul || (
    "%PY%" -m pip install PyInstaller==6.22.3 Pillow==13.0.0 || exit /b 1
)
"%PY%" -m PyInstaller --paths "%CD%" --noconfirm --windowed --onefile --name US6-MYLO --specpath build --distpath build\desktop --workpath build\freeze --add-data "%CD%\web\index.html:web" --add-data "%CD%\web\app.js:web" --add-data "%CD%\web\style.css:web" desktop\app.py
exit /b %errorlevel%
