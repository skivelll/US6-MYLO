@echo off
setlocal
cd /d "%~dp0.."
if exist "build\desktop\US6-MYLO.exe" (
    start "" "build\desktop\US6-MYLO.exe" %*
    exit /b
)
python desktop\app.py --demo %*
if errorlevel 1 pause
