@echo off
chcp 936 >nul
setlocal enabledelayedexpansion

echo ============================================
echo   build algo.cpp -^> algorithm.dll
echo ============================================
echo.

if not exist algo.cpp (
    echo [ERROR] algo.cpp not found
    pause
    exit /b 1
)

set "VCVARS="
for %%P in (
    "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
) do (
    if exist %%P if not defined VCVARS set "VCVARS=%%~P"
)

if defined VCVARS (
    echo [1/2] using MSVC ...
    call "!VCVARS!" >nul 2>&1
    cl /LD /nologo /utf-8 /O2 /EHsc /std:c++17 algo.cpp /Fe:algorithm.dll
    if exist algorithm.dll goto :ok
    echo [FAIL] MSVC failed, trying MinGW ...
)

set "GPP="
for %%P in (
    "C:\msys64\mingw64\bin\g++.exe"
    "C:\mingw64\bin\g++.exe"
    "C:\w64devkit\bin\g++.exe"
    ".\tools\w64devkit\bin\g++.exe"
) do (
    if exist %%P if not defined GPP set "GPP=%%~P"
)

if defined GPP (
    echo [2/2] using MinGW ...
    "!GPP!" -shared -O2 -std=c++17 -o algorithm.dll algo.cpp
    if exist algorithm.dll goto :ok
)

echo.
echo [ERROR] no C++ compiler found
echo.
echo Option 1: install Visual Studio Build Tools with "Desktop development with C++"
echo Option 2: download w64devkit and extract to .\tools\
echo           https://github.com/skeeto/w64devkit/releases
echo.
pause
exit /b 1

:ok
echo.
echo [OK] algorithm.dll generated
echo.
echo ============================================
echo   running local referee (6 modes x 20 games)
echo ============================================
echo.
referee.exe algorithm.dll --games 20
echo.
echo tips: --games 100  /  --mode 8ball  /  --verbose
pause