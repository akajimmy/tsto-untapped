# server_up.ps1 [-Log FILE] -- is the server a test run will use answering? (local-only, 2026-12-11)
# Nick, 2026-12-11: "any regression test (any test at all) starts with a check that the test server is UP before the
# test runs". A regression set ran 9 cases against no server (the local server is only up while the local profile
# plays) and graded them as failures of the code. _run.cmd and regress\regress.ps1 call this before anything starts.
#
# The address is the one run-tsto.bat will give the game: ARC_SERVER_REDIRECT (host:port) when set, else ARC_SERVER
# (a URL), else 127.0.0.1:9000. It asks the server's /probe route, up to three times over about 6 seconds.
# Exit 0 = it answered; 1 = it did not, with the reason printed (and added to -Log when given).
param([string]$Log = "")
$addr = $env:ARC_SERVER_REDIRECT
if (-not $addr -and $env:ARC_SERVER) { $addr = ($env:ARC_SERVER -replace '^[a-z]+://', '') -replace '/.*$', '' }
if (-not $addr) { $addr = "127.0.0.1:9000" }
$scheme = if ($env:ARC_SERVER -like 'https://*' -and -not $env:ARC_SERVER_REDIRECT) { "https" } else { "http" }
$url = "${scheme}://$addr/probe"
$why = ""
foreach ($i in 1..3) {
  try {
    $r = Invoke-WebRequest -UseBasicParsing $url -TimeoutSec 2 -ErrorAction Stop
    "server up: $url answered $($r.StatusCode)"
    exit 0
  } catch {
    # Any HTTP answer, even an error status, means a server is listening.
    if ($_.Exception.Response) { "server up: $url answered $([int]$_.Exception.Response.StatusCode)"; exit 0 }
    $why = $_.Exception.Message
  }
  Start-Sleep -Milliseconds 1000
}
$msg = "SERVER DOWN: $url did not answer ($why). Start the test server first (scripts\_restart_server.ps1 for the local one); no test run."
$msg
if ($Log) { Add-Content -Path $Log -Value "=== $msg" }
exit 1
