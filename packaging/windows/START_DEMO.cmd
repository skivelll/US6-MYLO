@echo off
setlocal
"%~dp0US6-MYLO.exe" --demo %*
exit /b %errorlevel%
