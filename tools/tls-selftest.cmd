@echo off
rem tls-selftest.cmd [FRAMES] -- prove the https path the Project Springfield profile depends on, on this PC only.
rem The game is pointed at https://127.0.0.1:9443 (tls_proxy.py, a self-signed test certificate, forwarding to the
rem local server on 9000), with the same settings as profiles\springfield.ini except the address: no redirect, strict
rem host allowlist (nothing outside this PC can be looked up or reached), and certificate checking through the
rem ARC_PATH_MAP trust store -- here tlstest\cacerts-test = Android's 145 CAs + the test certificate.
rem Pass: _tlsproxy.log shows "handshake ok" lines and the game reaches town. Log: _tls-selftest.log.
setlocal
for %%i in ("%~dp0..") do set "T=%%~fi\"
set FRAMES=%1
if "%FRAMES%"=="" set FRAMES=1200
powershell -NoProfile -Command "try { (Invoke-WebRequest -UseBasicParsing http://127.0.0.1:9000/probe -TimeoutSec 3).StatusCode | Out-Null; exit 0 } catch { exit 1 }"
if errorlevel 1 ( echo local server on 9000 is not running - start it first ^(scripts\_reset_town.ps1^) & exit /b 1 )
powershell -NoProfile -Command "try { $c = New-Object Net.Sockets.TcpClient('127.0.0.1', 9443); $c.Close(); exit 0 } catch { exit 1 }"
if errorlevel 1 (
  start "" /b "%T%.venv\Scripts\python.exe" -u "%T%tools\tls_proxy.py" > "%T%_tlsproxy.log" 2> "%T%_tlsproxy.err"
  powershell -NoProfile -Command "Start-Sleep 2"
)
set ARC_SERVER=https://127.0.0.1:9443
set ARC_NO_REDIRECT=1
rem Strict mode: only names in this list may be looked up; 127.0.0.1 is loopback and always allowed.
set ARC_TLS_ALLOW=localhost.invalid
set ARC_PATH_MAP=/system/etc/security/cacerts=%T%tlstest\cacerts-test
set ARC_TRACE_NET=1
call "%T%run-tsto.bat" --frames=%FRAMES% --shot=%T%shots\tls-selftest.ppm > "%T%_tls-selftest.log" 2>&1
echo === exit %ERRORLEVEL% >> "%T%_tls-selftest.log"
