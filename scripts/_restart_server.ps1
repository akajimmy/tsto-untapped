# _restart_server.ps1 -- restart the local server WITHOUT touching the town (unlike _reset_town.ps1), so a test can
# check that what the game saved in one run is what it loads in the next.
$t = Split-Path $PSScriptRoot -Parent
Get-CimInstance Win32_Process -Filter "name='python.exe'" | Where-Object { $_.CommandLine -match 'tsto_server' } |
    ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
Start-Sleep -Milliseconds 800
$left = @(Get-CimInstance Win32_Process -Filter "name='python.exe'" | Where-Object { $_.CommandLine -match 'tsto_server' }).Count
if ($left) { throw "server still running ($left processes)" }
$stamp = Get-Date -Format 'HHmmss'
Start-Process -FilePath "$t\.venv-server\Scripts\python.exe" -ArgumentList '-u', "`"$t\tools\tsto_server_fetch.py`"" -WorkingDirectory "$t\server" `
    -WindowStyle Hidden -RedirectStandardOutput "$t\logs\server-$stamp.log" -RedirectStandardError "$t\logs\server-$stamp.err"
Start-Sleep 4
$code = (Invoke-WebRequest -UseBasicParsing http://127.0.0.1:9000/probe -TimeoutSec 5).StatusCode
"server restarted, town kept ($code), log logs\server-$stamp.err"
