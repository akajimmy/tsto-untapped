@echo off
rem _build_kit.cmd -- configure and build the androidrecomp kit (loader, shim, host) and run its self-test.
rem Output goes to _build_kit.log.
setlocal
call "%~dp0_env.cmd"
cd /d "%~dp0androidrecomp"
(
  echo === configure
  cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=%VCPKG_TOOLCHAIN%" -DVCPKG_TARGET_TRIPLET=x64-windows
  echo === build
  cmake --build build
  echo === selftest
  python tools\selftest.py
  echo === exit %ERRORLEVEL%
) > "%~dp0_build_kit.log" 2>&1
