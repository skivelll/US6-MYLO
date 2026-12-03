@echo off
cd /d "%~dp0"
"build\mylo_simulator.exe" --identity-preview
if errorlevel 1 pause
