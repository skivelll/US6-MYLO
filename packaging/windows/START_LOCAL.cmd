@echo off
setlocal
"%~dp0US6-MYLO.exe" --local %*
exit /b %errorlevel%
