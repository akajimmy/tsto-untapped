@echo off
rem _build_lifted.cmd [JOBS] -- configure build-lifted and build arc_boot.exe from the generated C. Log: _build_lifted.log.
setlocal
call "%~dp0_env.cmd"
rem TSTO_ROOT (set by _env.cmd): the project folder, one above this scripts folder.
set J=%1
if "%J%"=="" set J=6
cd /d "%TSTO_ROOT%androidrecomp"
(
  echo === configure
  cmake -S . -B build-lifted -G Ninja -DCMAKE_BUILD_TYPE=Release -DARC_LIFTED_DIR=generated "-DCMAKE_TOOLCHAIN_FILE=%VCPKG_TOOLCHAIN%" -DVCPKG_TARGET_TRIPLET=x64-windows
  echo === build
  cmake --build build-lifted --target arc_boot -j %J%
  echo === exit %ERRORLEVEL%
) > "%TSTO_ROOT%_build_lifted.log" 2>&1
