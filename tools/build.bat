@echo off
rem Usage: tools\build.bat [Release|RelWithDebInfo|Debug]   (default Release)
setlocal
set CFG=%1
if "%CFG%"=="" set CFG=Release
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set VSPATH=%%i
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set PATH=C:\Program Files\LLVM\bin;%PATH%
cd /d "%~dp0.."
set CMAKE_PREFIX_PATH=%CD%\tools\rexglue\win-amd64
if not exist out\build\win-amd64\build-%CFG%.ninja cmake --preset win-amd64 || exit /b 1
cmake --build out\build\win-amd64 --config %CFG% || exit /b 1
