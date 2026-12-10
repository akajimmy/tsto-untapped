@echo off
rem _build_lifted.cmd [JOBS] -- configure build-lifted and build arc_boot.exe from the generated C. Log: _build_lifted.log.
setlocal
call "%~dp0_env.cmd"
set J=%1
if "%J%"=="" set J=6
cd /d "%~dp0androidrecomp"
(
  echo === configure
  cmake -S . -B build-lifted -G Ninja -DCMAKE_BUILD_TYPE=Release -DARC_LIFTED_DIR=generated "-DCMAKE_TOOLCHAIN_FILE=%VCPKG_TOOLCHAIN%" -DVCPKG_TARGET_TRIPLET=x64-windows
  echo === build
  cmake --build build-lifted --target arc_boot -j %J%
  echo === exit %ERRORLEVEL%
) > "%~dp0_build_lifted.log" 2>&1
