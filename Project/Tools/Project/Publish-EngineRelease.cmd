@echo off
setlocal DisableDelayedExpansion
title NexusEngine Release Publisher
cd /d "%~dp0"
set "NX_RELEASE_SCRIPT=%~dp0Publish-EngineRelease.ps1"
if not exist "%NX_RELEASE_SCRIPT%" set "NX_RELEASE_SCRIPT=%~dp0Publish-EngineRelease(1).ps1"
if not exist "%NX_RELEASE_SCRIPT%" (
    echo [ERROR] Publish-EngineRelease.ps1 was not found.
    goto :failed
)
if not exist "%~dp0Release-Common.ps1" (
    echo [ERROR] Release-Common.ps1 was not found in this folder.
    goto :failed
)
for %%I in ("%~dp0..\..\..") do set "NX_RELEASE_ROOT=%%~fI"
if not exist "%NX_RELEASE_ROOT%\release-policy.json" (
    echo [ERROR] release-policy.json was not found in the repository root.
    echo Place this CMD next to the original release script.
    goto :failed
)
set "NX_PS=powershell.exe"
where pwsh.exe >nul 2>&1 && set "NX_PS=pwsh.exe"

echo ============================================================
echo                  NexusEngine Release Publisher
echo ============================================================
echo Repository: "%NX_RELEASE_ROOT%"
echo.
echo [1] Preflight check only
echo [2] Prepare and verify locally
echo [3] Publish to GitHub Releases and website
echo [0] Exit
echo.
choice /c 1230 /n /m "Select mode: "
if errorlevel 4 exit /b 0
if errorlevel 3 (set "NX_RELEASE_MODE=3") else if errorlevel 2 (set "NX_RELEASE_MODE=2") else if errorlevel 1 (set "NX_RELEASE_MODE=1") else goto :failed

echo.
set "NX_RELEASE_VERSION="
set /p "NX_RELEASE_VERSION=Version (example: 2.0.0): "
if not defined NX_RELEASE_VERSION goto :failed
echo.
echo Enter the release notes file path.
echo Absolute paths and paths relative to the repository root are accepted.
set "NX_RELEASE_NOTES="
set /p "NX_RELEASE_NOTES=Changes file (.md): "
if not defined NX_RELEASE_NOTES goto :failed

set "NX_RELEASE_UPDATE=0"
choice /c YN /n /m "Allow updating existing unpublished draft notes? [Y/N]: "
if errorlevel 2 (set "NX_RELEASE_UPDATE=0") else if errorlevel 1 (set "NX_RELEASE_UPDATE=1") else goto :failed

if "%NX_RELEASE_MODE%"=="3" (
    echo.
    echo WARNING: This mode publishes to GitHub Releases and the website.
    choice /c YN /n /m "Continue with public release? [Y/N]: "
    if errorlevel 2 exit /b 0
    if not errorlevel 1 goto :failed
)
echo.
"%NX_PS%" -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; try { Set-Location -LiteralPath $env:NX_RELEASE_ROOT; $notes=(Resolve-Path -LiteralPath ($env:NX_RELEASE_NOTES.Trim().Trim([char]34))).Path; if (-not (Test-Path -LiteralPath $notes -PathType Leaf)) { throw 'Release notes must be a file.' }; $params=@{Version=$env:NX_RELEASE_VERSION.Trim(); ChangesFile=$notes}; if ($env:NX_RELEASE_MODE -eq '1') { $params.CheckOnly=$true }; if ($env:NX_RELEASE_MODE -eq '2') { $params.PrepareOnly=$true }; if ($env:NX_RELEASE_UPDATE -eq '1') { $params.UpdateDraftNotes=$true }; & $env:NX_RELEASE_SCRIPT @params; if (-not $?) { exit 1 }; exit 0 } catch { [Console]::Error.WriteLine($_.ToString()); exit 1 }"
set "NX_RESULT=%ERRORLEVEL%"
if not "%NX_RESULT%"=="0" goto :failed
echo.
echo [SUCCESS] Selected release operation completed.
pause
exit /b 0

:failed
echo.
echo [ERROR] Release operation failed or required input was missing.
echo Review the messages above before trying again.
pause
exit /b 1
