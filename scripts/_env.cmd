@echo off
rem _env.cmd -- the build environment: Visual Studio 2022 or its Build Tools (Windows SDK, C runtime), clang-cl, cmake
rem and ninja from the PATH, the Python environment in .venv (capstone, pyelftools) and vcpkg under _deps (SDL2, zlib).
rem Tools kept somewhere else: put them on the PATH in _env-local.cmd in the project folder (not in git).
for %%i in ("%~dp0..") do set "TSTO_ROOT=%%~fi\"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSDIR="
if exist "%VSWHERE%" for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR echo _env.cmd: no Visual Studio C++ tools found 1>&2
if defined VSDIR call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
if exist "%TSTO_ROOT%_env-local.cmd" call "%TSTO_ROOT%_env-local.cmd"
set "PATH=%TSTO_ROOT%.venv\Scripts;%PATH%"
set "VCPKG_TOOLCHAIN=%TSTO_ROOT%_deps/vcpkg/scripts/buildsystems/vcpkg.cmake"
set "VCPKG_TOOLCHAIN=%VCPKG_TOOLCHAIN:\=/%"
set CC=clang-cl
set CXX=clang-cl
