@echo off
setlocal
if not defined MYLO_RECIPES if exist "%LOCALAPPDATA%\US6-MYLO\demo-recipes.bin" set "MYLO_RECIPES=%LOCALAPPDATA%\US6-MYLO\demo-recipes.bin"
cd /d "%~dp0"
if /i "%~x1"==".mys" (
    set "MYLO_SPLASH=%~f1"
    "build\mylo_simulator.exe" "build\identity-card" ""
    goto :done
)
if /i "%~x1"==".mya" (
    set "MYLO_SOUND=%~f1"
    "build\mylo_simulator.exe" "build\identity-card" ""
    goto :done
)
"build\mylo_simulator.exe" "build\identity-card" "%~1"
:done
if errorlevel 1 pause
