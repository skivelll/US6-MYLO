@echo off
setlocal
cd /d "%~dp0"
if not exist US6-MYLO.exe exit /b 1
powershell.exe -NoProfile -NonInteractive -Command "$exe=(Get-Item -LiteralPath '.\US6-MYLO.exe').FullName;$link=(New-Object -ComObject WScript.Shell).CreateShortcut((Join-Path (Get-Location) 'MYLO.lnk'));$link.TargetPath=$exe;$link.WorkingDirectory=Split-Path $exe;$link.Description='US6 MYLO';$link.Save()"
if errorlevel 1 exit /b 1
powershell.exe -NoProfile -NonInteractive -Command "$exe=(Get-Item -LiteralPath '.\US6-MYLO.exe').FullName;$link=(New-Object -ComObject WScript.Shell).CreateShortcut((Join-Path (Get-Location) 'MYLO-Editor.lnk'));$link.TargetPath=$exe;$link.Arguments='--local';$link.WorkingDirectory=Split-Path $exe;$link.Description='MYLO Editor';$link.Save()"
exit /b %errorlevel%
