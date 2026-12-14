@echo off
rem _run.cmd NAME FRAMES [TAP ...] -- one test run of run-tsto.bat with the TEST build (androidrecomp\build-opt):
rem log in testruns\NAME.log, screenshot of the last frame in testruns\shots\NAME.ppm. Nick's play uses stable\.
rem Each TAP is FRAME (a tap at the centre, 640,360) or FRAME-X-Y (a tap at X,Y in window pixels):
rem press at that frame, release two frames later. run-tsto.bat's own tap at frame 70 comes before the front end
rem once the full DLC set is installed, so later taps are needed to get past it.
rem HERE is taken before any shift: shift moves %0 too, and %~dp0 after it points somewhere else.
setlocal EnableDelayedExpansion
rem Test runs never appear on the desktop (2026-11-30): the window is placed off-screen with no taskbar button
rem and never takes focus. ARC_HIDDEN_WINDOW=0 shows it. Scripted window actions go in ARC_WINDOW_SCRIPT.
if not defined ARC_HIDDEN_WINDOW set ARC_HIDDEN_WINDOW=1
rem Test runs are silent (2026-11-30, Nick: "mute your test runs"): the audio path runs at output volume 0
rem (ARC_AUDIO_SILENT), so sound code is still tested. ARC_AUDIO_SILENT=0 makes them audible; ARC_NO_AUDIO=1
rem leaves audio out altogether.
if not defined ARC_AUDIO_SILENT set ARC_AUDIO_SILENT=1
for %%i in ("%~dp0..") do set "HERE=%%~fi\"
set OUT=%HERE%testruns
if not exist "%OUT%\shots" mkdir "%OUT%\shots"
set NAME=%1
set FRAMES=%2
if "%NAME%"=="" set NAME=run
if "%FRAMES%"=="" set FRAMES=400
set LOG=%OUT%\%NAME%.log
set B=Java_com_bight_android_jni_BGCoreJNIBridge
set TAPS=
shift
shift
:taps
if "%~1"=="" goto run
set TF=
set TX=640
set TY=360
for /f "tokens=1-3 delims=-" %%a in ("%~1") do (
  set TF=%%a
  if not "%%b"=="" set TX=%%b
  if not "%%c"=="" set TY=%%c
)
set /a REL=TF+2
set TAPS=!TAPS! --entry=%B%_pointerPressed --args=!TX!,!TY!,0 --entry-at=frame:!TF! --entry=%B%_pointerReleased --args=!TX!,!TY!,0 --entry-at=frame:!REL!
shift
goto taps
:run
rem Never while Nick is playing (2026-11-30): a test run shares the server and the town file with play-native, and
rem putting the town back at the end would undo whatever he saved meanwhile.
rem ARC_BESIDE_SPRINGFIELD=1 (2026-12-08, Nick asked for test runs while he plays): allowed beside his game only when
rem that game was started on the Project Springfield profile (the last "Server profile" line of _launcher.log names
rem springfield). That game uses the real server and work-springfield, not the local server, its town or work\.
powershell -NoProfile -Command "$s = Get-Process arc_boot -ErrorAction SilentlyContinue | Where-Object { $_.Path -like '*\stable\*' }; if (-not $s) { exit 0 }; if ($env:ARC_BESIDE_SPRINGFIELD -eq '1') { $p = Select-String -Path '%HERE%_launcher.log' -Pattern '^Server profile:' -ErrorAction SilentlyContinue | Select-Object -Last 1; if ($p -and $p.Line -match '\(springfield\)$') { exit 0 } }; exit 1"
if errorlevel 1 (echo Nick's game is running from stable\ -- no test runs until it is closed & exit /b 2)
rem The server must answer before any test run (2026-12-11, Nick): a run with no server fails in ways that look like
rem bugs in the code. Same address logic as run-tsto.bat (ARC_SERVER_REDIRECT, ARC_SERVER, else 127.0.0.1:9000).
rem The refusal goes into the run's log too, so whatever grades the log sees why.
> "%LOG%" echo === %DATE% %TIME% _run.cmd %NAME%
powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%tools\server_up.ps1" -Log "%LOG%"
if errorlevel 1 (echo no test run: the server is not answering & exit /b 3)
rem Test runs never keep changes to Nick's town (2026-11-30): the server's working town (also the one play-native
rem uses) is copied aside first and put back after, verified by comparison. Before this, test taps collected rent.
set TOWN=%HERE%server\towns\nicktown
set KEEP=%OUT%\town-keep
copy /y "%TOWN%" "%KEEP%" > nul || (echo could not copy the town aside; not running & exit /b 1)
copy /y "%TOWN%.prev" "%KEEP%.prev" > nul 2> nul
rem ARC_TEST_TOWN=FILE: the run plays that town instead (put in place of the working town, which is put back after).
if defined ARC_TEST_TOWN (
  copy /y "%ARC_TEST_TOWN%" "%TOWN%" > nul || (echo could not put the test town in place & exit /b 1)
  echo === test town %ARC_TEST_TOWN% > "%OUT%\%NAME%-town.txt"
)
rem The test build, always: set here so an ARC_BUILD left over from elsewhere cannot point a test at stable\.
set ARC_BUILD=build-opt
rem ARC_TEST_BUILD=FOLDER (full path): test another build instead, e.g. the stable folder of a copy the setup built.
if defined ARC_TEST_BUILD set ARC_BUILD=%ARC_TEST_BUILD%
call "%HERE%run-tsto.bat" --frames=%FRAMES% --shot=%OUT%\shots\%NAME%.ppm %TAPS% > "%LOG%" 2>&1
set RC=%ERRORLEVEL%
copy /y "%KEEP%" "%TOWN%" > nul
if exist "%KEEP%.prev" copy /y "%KEEP%.prev" "%TOWN%.prev" > nul
fc /b "%KEEP%" "%TOWN%" > nul && (echo === town restored >> "%LOG%") || (echo === TOWN RESTORE FAILED: copy is in %KEEP% >> "%LOG%")
echo === exit %RC% >> "%LOG%"
