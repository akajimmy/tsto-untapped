@echo off
rem play-native.cmd -- play Tapped Out natively on Windows (the tstorecomp port), fully offline.
rem Starts the local server (127.0.0.1:9000) if it is not already answering, then the game window at 1920x1080
rem with no frame limit. Mouse clicks and drags are forwarded to the game as touches. Close the window to quit.
rem The town is server\towns\nicktown: a COPY of the MuMu save pulled 2026-11-30. Progress here stays here; it
rem is not written back to the emulator. _reset_town.ps1 puts the original copy back.
rem Logs: _play.log (game), _server-play.err (server).
setlocal
set T=%~dp0
powershell -NoProfile -Command "try { (Invoke-WebRequest -UseBasicParsing http://127.0.0.1:9000/probe -TimeoutSec 3).StatusCode | Out-Null; exit 0 } catch { exit 1 }"
if errorlevel 1 (
  echo starting the local server...
  start "" /b /d "%T%server" "%T%.venv-server\Scripts\python.exe" -u tsto_server.py > "%T%_server-play.log" 2> "%T%_server-play.err"
  powershell -NoProfile -Command "Start-Sleep 4"
)
rem Local, 2026-11-30: light telemetry for play sessions -- a [memstats] line every 10 s (time, frame count, game
rem memory) and a [vmwalk] memory-map summary every 30 s, so frame rate and memory can be checked afterwards.
rem The previous session's log is kept as _play-prev.log. Set ARC_NO_PLAY_STATS=1 to turn the telemetry off.
if not defined ARC_NO_PLAY_STATS set ARC_MEM_STATS=1
rem Audio trace while sound is being fixed (2026-11-30): buffer formats, volumes, voices, play calls.
if not defined ARC_NO_PLAY_STATS set ARC_TRACE_AUDIO=1
if not defined ARC_NO_PLAY_STATS set ARC_AUDIO_PEEK=1
rem Load progress in this window (2026-11-30): each loading stage and any frame that took over 1 s, with the time
rem since launch. ARC_SLOW_FRAME_MS sets the threshold; ARC_STAGE_CONSOLE=0 turns the lines off.
if not defined ARC_STAGE_CONSOLE set ARC_STAGE_CONSOLE=1
if not defined ARC_SLOW_FRAME_MS set ARC_SLOW_FRAME_MS=1000
rem Creating _dump.request beside this file makes the running game write every thread's state to _play.log
rem (what it is in, for how long, host and guest stacks), then delete the file. Nothing on screen changes.
if not defined ARC_DUMP_REQUEST set ARC_DUMP_REQUEST=%T%_dump.request
rem A hang is reported (every thread's state, to _play.log) after 10 s without a frame (2026-11-30): at the default
rem 30 s the window had already been force-closed (17:52, after a maximize), so the report never got written.
if not defined ARC_STALL_SECONDS set ARC_STALL_SECONDS=10
rem The STABLE build (2026-11-30): stable\ holds the build Nick plays; test builds go to androidrecomp\build-opt and
rem reach stable\ only through promote-stable.cmd, on Nick's word. stable\BUILD.txt says which build it is.
if not exist "%T%stable\arc_boot.exe" (echo no stable build in %T%stable -- run promote-stable.cmd first & exit /b 1)
set ARC_BUILD=%T%stable
rem Port UI mods (2026-11-30): mods\overlay holds the modded game scripts package built by tools\mod_scripts.py
rem (zoom buttons on the HUD). The game reads files from it instead of work\assets when they exist there. A build
rem that predates ARC_ASSET_OVERLAY ignores it. Delete or rename mods\overlay to play without the mods.
if not defined ARC_ASSET_OVERLAY if exist "%T%mods\overlay\dlc" set ARC_ASSET_OVERLAY=%T%mods\overlay
if exist "%T%stable\BUILD.txt" type "%T%stable\BUILD.txt"
if exist "%T%_play.log" move /y "%T%_play.log" "%T%_play-prev.log" > nul
echo starting the game (log: _play.log)...
call "%T%run-tsto.bat" > "%T%_play.log" 2>&1
