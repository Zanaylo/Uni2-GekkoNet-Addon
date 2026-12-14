@echo off
setlocal enabledelayedexpansion

set "CONFIG=%~1"
if "%CONFIG%"=="" set "CONFIG=Release"
set "ACTION=%~2"

set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"

if /I "%CONFIG%"=="Debug" (
    set "BUILD_DIR=%ROOT%\build-debug"
) else (
    set "BUILD_DIR=%ROOT%\build"
)

if /I "%ACTION%"=="clean" (
    if exist "%BUILD_DIR%" rmdir /s /q "%BUILD_DIR%"
    if exist "%ROOT%\bin\%CONFIG%\GekkoNet.dll" del /f /q "%ROOT%\bin\%CONFIG%\GekkoNet.dll"
    exit /b 0
)

if /I "%ACTION%"=="rebuild" (
    if exist "%BUILD_DIR%" rmdir /s /q "%BUILD_DIR%"
)

if not defined VSCMD_VER (
    set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
    if exist "!VSWHERE!" (
        for /f "usebackq tokens=*" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
            set "VSDIR=%%i"
        )
    )
    if defined VSDIR (
        call "!VSDIR!\VC\Auxiliary\Build\vcvars32.bat" >nul
    ) else if exist "C:\Program Files\Microsoft Visual Studio\18\Enterprise\VC\Auxiliary\Build\vcvars32.bat" (
        call "C:\Program Files\Microsoft Visual Studio\18\Enterprise\VC\Auxiliary\Build\vcvars32.bat" >nul
    ) else if exist "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars32.bat" (
        call "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars32.bat" >nul
    )
)

set "CMAKE_EXE=cmake"
where cmake >nul 2>&1
if errorlevel 1 (
    if exist "C:\Program Files\CMake\bin\cmake.exe" (
        set "CMAKE_EXE=C:\Program Files\CMake\bin\cmake.exe"
    )
)

if not exist "%BUILD_DIR%\CMakeCache.txt" (
    "%CMAKE_EXE%" -S "%ROOT%" -B "%BUILD_DIR%" -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=%CONFIG%
    if errorlevel 1 exit /b 1
)

if /I "%ACTION%"=="test" (
    "%CMAKE_EXE%" --build "%BUILD_DIR%" --target GekkoNetTests
    if errorlevel 1 exit /b 1
    "%ROOT%\bin\%CONFIG%\GekkoNetTests.exe"
    exit /b !errorlevel!
)

if /I "%ACTION%"=="sim" (
    "%CMAKE_EXE%" --build "%BUILD_DIR%" --target GekkoNetSimTests
    if errorlevel 1 exit /b 1
    "%ROOT%\bin\%CONFIG%\GekkoNetSimTests.exe"
    exit /b !errorlevel!
)

"%CMAKE_EXE%" --build "%BUILD_DIR%" --target GekkoNet
exit /b %errorlevel%
