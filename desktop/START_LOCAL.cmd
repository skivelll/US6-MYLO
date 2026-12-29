@echo off
setlocal
cd /d "%~dp0.."
python desktop\app.py --local %*
if errorlevel 1 pause
