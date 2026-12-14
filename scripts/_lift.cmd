@echo off
rem _lift.cmd -- lift the engine and the APK libraries it loads to C (androidrecomp\generated). Log: _lift.log.
rem libscorpio-neon.so is left out: it is the other variant of the engine and nothing loads it.
setlocal
call "%~dp0_env.cmd"
rem TSTO_ROOT (set by _env.cmd): the project folder, one above this scripts folder.
cd /d "%TSTO_ROOT%androidrecomp"
set L=..\work\lib\arm64-v8a
python -u tools\lifter.py %L%\libscorpio.so %L%\libc++_shared.so %L%\openal\libopenal.so %L%\libNimble.so --out generated --shards 64 > "%TSTO_ROOT%_lift.log" 2>&1
echo === exit %ERRORLEVEL% >> "%TSTO_ROOT%_lift.log"
