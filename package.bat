@echo off
rem Keep this batch file in UTF-8 with CRLF line endings for cmd.exe.
chcp 65001 >nul
setlocal
cd /d "%~dp0" || exit /b 1
where pwsh.exe >nul 2>nul
if errorlevel 1 (
    echo 需要安装 PowerShell 7.4 或更新版本，才能运行打包脚本。
    pause
    exit /b 1
)
pwsh.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0PackageRelease.ps1" %*
set "result=%errorlevel%"
if not "%result%"=="0" echo 打包失败，请查看上方的错误说明。
echo 按任意键关闭窗口。
pause >nul
exit /b %result%
