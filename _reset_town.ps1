# _reset_town.ps1 -- put the pristine copy of Nick's town (pulled from MuMu 2026-11-30) back as the server's active
# town and restart the local server, so every test run starts from the same save. The emulator's own save is never
# touched; server\towns\nicktown is the server's working copy and is overwritten from _town-from-mumu-20261130.
$t = 'D:\GAMES\_MODDING\tstorecomp'
Get-CimInstance Win32_Process -Filter "name='python.exe'" | Where-Object { $_.CommandLine -match 'tsto_server' } |
    ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
Start-Sleep -Milliseconds 800
$left = @(Get-CimInstance Win32_Process -Filter "name='python.exe'" | Where-Object { $_.CommandLine -match 'tsto_server' }).Count
if ($left) { throw "server still running ($left processes)" }
Copy-Item "$t\_town-from-mumu-20261130\nicktown" "$t\server\towns\nicktown" -Force
if ((Get-FileHash "$t\server\towns\nicktown").Hash -ne (Get-FileHash "$t\_town-from-mumu-20261130\nicktown").Hash) { throw 'copy mismatch' }
$stamp = Get-Date -Format 'HHmmss'
Start-Process -FilePath "$t\.venv-server\Scripts\python.exe" -ArgumentList '-u', 'tsto_server.py' -WorkingDirectory "$t\server" `
    -WindowStyle Hidden -RedirectStandardOutput "$t\logs\server-$stamp.log" -RedirectStandardError "$t\logs\server-$stamp.err"
Start-Sleep 4
$code = (Invoke-WebRequest -UseBasicParsing http://127.0.0.1:9000/probe -TimeoutSec 5).StatusCode
"town reset, server up ($code), log logs\server-$stamp.err"
