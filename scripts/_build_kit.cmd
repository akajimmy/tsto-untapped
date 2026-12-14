@echo off
rem _build_kit.cmd -- configure and build the androidrecomp kit (loader, shim, host) and run its self-test.
rem Output goes to _build_kit.log.
setlocal
call "%~dp0_env.cmd"
rem TSTO_ROOT (set by _env.cmd): the project folder, one above this scripts folder.
cd /d "%TSTO_ROOT%androidrecomp"
(
  echo === configure
  cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=%VCPKG_TOOLCHAIN%" -DVCPKG_TARGET_TRIPLET=x64-windows
  echo === build
  cmake --build build
  echo === selftest
  python tools\selftest.py
  echo === exit %ERRORLEVEL%
) > "%TSTO_ROOT%_build_kit.log" 2>&1
