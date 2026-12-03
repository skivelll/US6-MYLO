@echo off
cd /d "%~dp0"
"build\mylo_simulator.exe" "build\identity-card" "%~1"
if errorlevel 1 pause
