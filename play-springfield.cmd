@echo off
rem play-springfield.cmd [connect] -- the native port against the real Project Springfield server.
rem
rem Without "connect" this is a DRY RUN: it prints the settings and exits without starting anything.
rem Nothing in this folder contacts Project Springfield unless this script is run with "connect".
rem
rem What "connect" does:
rem   * game state lives in work-springfield (its own prefs, tokens and save; the local-server town and tokens in
rem     work are not touched or sent). Content (core, audio, dexopt, dlc) is shared with work through junctions.
rem   * the library is the unpatched one (work-springfield\lib), so DLC comes from cdn.projectspringfield.com
rem     over https, as on the phone.
rem   * ARC_SERVER=https://game.pjtsto.com -- the director URL the Project Springfield APK's Java side carries in
rem     place of EA's; the port answers every server-URL question with it.
rem   * no local redirect; strict allowlist: only the names in ARC_TLS_ALLOW can be looked up or connected to,
rem     on any port. Everything else (EA avatar/tracking hosts etc.) is refused and logged as BLOCKED.
rem   * certificates are checked against Android's CA store (cacerts-android, pulled from MuMu).
rem Log: _springfield.log. Untested against the real server; tls-selftest.cmd proves the same path locally.
setlocal
set T=%~dp0
set WORK=%T%work-springfield
set ARC_SERVER=https://game.pjtsto.com
set ARC_NO_REDIRECT=1
set ARC_TLS_ALLOW=game.pjtsto.com,cdn.projectspringfield.com,www.google.com
set ARC_PATH_MAP=/system/etc/security/cacerts=%T%cacerts-android
set ARC_TRACE_NET=1
if /i not "%~1"=="connect" (
  echo DRY RUN - nothing started. Settings that "play-springfield.cmd connect" would use:
  echo   WORK=%WORK%
  echo   ARC_SERVER=%ARC_SERVER%
  echo   ARC_TLS_ALLOW=%ARC_TLS_ALLOW%
  echo   ARC_PATH_MAP=%ARC_PATH_MAP%
  echo   library: %WORK%\lib\arm64-v8a\libscorpio.so ^(unpatched^)
  exit /b 0
)
echo connecting to Project Springfield (log: _springfield.log)...
call "%T%run-tsto.bat" > "%T%_springfield.log" 2>&1
