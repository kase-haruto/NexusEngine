@echo off
setlocal
where pwsh.exe >nul 2>nul
if errorlevel 1 (
    powershell.exe -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0Project\Tools\Project\Start-EngineRelease.ps1"
) else (
    pwsh.exe -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0Project\Tools\Project\Start-EngineRelease.ps1"
)
if errorlevel 1 pause
