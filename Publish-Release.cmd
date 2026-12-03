@echo off
setlocal
set "releaseShell=powershell.exe"
where pwsh.exe >nul 2>nul
if not errorlevel 1 set "releaseShell=pwsh.exe"
if not "%~1"=="" goto cli
"%releaseShell%" -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0Project\Tools\Project\Start-EngineRelease.ps1"
if errorlevel 1 pause
exit /b
:cli
"%releaseShell%" -NoProfile -ExecutionPolicy Bypass -File "%~dp0Project\Tools\Project\Publish-EngineRelease.ps1" %*
exit /b %errorlevel%
