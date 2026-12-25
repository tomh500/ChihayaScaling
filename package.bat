@echo off
setlocal
cd /d "%~dp0" || exit /b 1
where pwsh.exe >nul 2>nul
if errorlevel 1 (
    echo PowerShell 7.4 or newer is required.
    pause
    exit /b 1
)
pwsh.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0PackageRelease.ps1" %*
set "result=%errorlevel%"
if not "%result%"=="0" echo Packaging failed. Read the error above.
pause
exit /b %result%
