@echo off
rem _build_opt.cmd [OPT] [JOBS] -- optimised arc_boot.exe in androidrecomp\build-opt (build-lifted, the /Od build, is untouched).
rem OPT defaults to /O2. Log: _build_opt.log, one ninja line per finished step so progress can be read while it runs.
rem (delayed expansion: %ERRORLEVEL% inside the block below was read before the build ran, so a failed link still
rem logged "exit 0", 2026-12-08)
setlocal EnableDelayedExpansion
call "%~dp0_env.cmd"
rem TSTO_ROOT (set by _env.cmd): the project folder, one above this scripts folder.
set OPT=%1
if "%OPT%"=="" set OPT=/O2
set J=%2
if "%J%"=="" set J=6
cd /d "%TSTO_ROOT%androidrecomp"
rem generated-own (2026-12-17): the lifted C with registers and flags the compiler can keep (tools\ctx_local.py), remade
rem from generated at each build; only files that change are written.
(
  python tools\ctx_local.py generated generated-own
  if errorlevel 1 (echo === exit 1 ctx_local & exit /b 1)
  echo === configure %OPT% %DATE% %TIME%
  cmake -S . -B build-opt -G Ninja -DCMAKE_BUILD_TYPE=Release -DARC_LIFTED_DIR=generated-own -DARC_BOOT_OPT=%OPT% "-DCMAKE_TOOLCHAIN_FILE=%VCPKG_TOOLCHAIN%" -DVCPKG_TARGET_TRIPLET=x64-windows
  echo === build %DATE% %TIME%
  cmake --build build-opt --target arc_boot -j %J%
  echo === exit !ERRORLEVEL! !DATE! !TIME!
) > "%TSTO_ROOT%_build_opt.log" 2>&1
