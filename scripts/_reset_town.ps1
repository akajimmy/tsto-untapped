# _reset_town.ps1 [-Pristine FILE] -- put a pristine copy of a town back as the server's working copy of it
# (server\towns\NAME, the same file name, overwritten) and restart the local server, so every test run starts from
# the same save. The pristine copy itself is only read.
param([string]$Pristine = "$PSScriptRoot\..\_town-from-mumu-20261130\nicktown")
$t = Split-Path $PSScriptRoot -Parent
if (-not (Test-Path $Pristine -PathType Leaf)) { throw "no town file at $Pristine (pass -Pristine FILE)" }
$town = "$t\server\towns\$(Split-Path $Pristine -Leaf)"
Get-CimInstance Win32_Process -Filter "name='python.exe'" | Where-Object { $_.CommandLine -match 'tsto_server' } |
    ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
Start-Sleep -Milliseconds 800
$left = @(Get-CimInstance Win32_Process -Filter "name='python.exe'" | Where-Object { $_.CommandLine -match 'tsto_server' }).Count
if ($left) { throw "server still running ($left processes)" }
Copy-Item $Pristine $town -Force
if ((Get-FileHash $town).Hash -ne (Get-FileHash $Pristine).Hash) { throw 'copy mismatch' }
$stamp = Get-Date -Format 'HHmmss'
Start-Process -FilePath "$t\.venv-server\Scripts\python.exe" -ArgumentList '-u', "`"$t\tools\tsto_server_fetch.py`"" -WorkingDirectory "$t\server" `
    -WindowStyle Hidden -RedirectStandardOutput "$t\logs\server-$stamp.log" -RedirectStandardError "$t\logs\server-$stamp.err"
Start-Sleep 4
$code = (Invoke-WebRequest -UseBasicParsing http://127.0.0.1:9000/probe -TimeoutSec 5).StatusCode
"town reset, server up ($code), log logs\server-$stamp.err"
