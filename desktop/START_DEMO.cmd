@echo off
setlocal
cd /d "%~dp0.."
python desktop\app.py --demo %*
if errorlevel 1 pause
