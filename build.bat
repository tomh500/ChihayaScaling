@echo off
setlocal
cd /d "%~dp0" || exit /b 1
if not "%~2"=="" goto usage
if /i "%~1"=="msvc" goto msvc
if /i "%~1"=="g++" goto linux
if not "%~1"=="" goto usage

echo 1. Windows x64 - Visual Studio / MSVC (default)
echo 2. Linux native - g++ via WSL (requires a Linux distribution)
choice /c 12 /t 5 /d 1 /m "Select a build within 5 seconds"
if errorlevel 3 exit /b 1
if errorlevel 2 goto linux
if not errorlevel 1 exit /b 1

:msvc
echo Building Windows x64 with MSVC...
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "builder="
if exist "%vswhere%" for /f "usebackq delims=" %%i in (`"%vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find MSBuild\Current\Bin\MSBuild.exe`) do set "builder=%%i"
if not defined builder (
    echo Install Visual Studio with MSVC v145 and MSBuild. 1>&2
    exit /b 1
)
set "configuration=Release"
for /f "delims=" %%b in ('git branch --show-current') do if /i "%%b"=="dev" set "configuration=Debug"
"%builder%" ChihayaScaling.slnx /m /p:Configuration=%configuration% /p:Platform=x64 /nologo /verbosity:minimal
exit /b %errorlevel%

:linux
echo Building Linux packages with g++ via WSL...
if not defined CHIHAYA_WSL if exist build\wsl-distro.txt for /f "delims=" %%i in (build\wsl-distro.txt) do set "CHIHAYA_WSL=%%i"
set "WSLENV=NINA_SOURCE/p:JOBS:%WSLENV%"
setlocal EnableDelayedExpansion
if defined CHIHAYA_WSL (
    echo WSL distribution !CHIHAYA_WSL!
    wsl.exe --distribution !CHIHAYA_WSL! --exec bash ./build.sh g++
) else (
    wsl.exe --exec bash ./build.sh g++
)
exit /b %errorlevel%

:usage
echo Usage: build.bat [msvc^|g++] 1>&2
exit /b 2
