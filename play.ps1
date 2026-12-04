# play.ps1 [PROFILE] [-DryRun] -- play Tapped Out natively (the tstorecomp port) against a server profile
# (2026-12-01). Without PROFILE it plays the current one (profiles\current.txt, set with launcher.ps1); the usual way
# to start it is play.cmd. -DryRun prints the settings and starts nothing.
# What play-native.cmd did is kept: the stable build, the mods overlay, light telemetry, load progress in this
# window, the stall report and the dump request. Per profile: the server, the content address, the network
# allowlist, the state folder and the log. Every profile loads the shipped library (lib-shipped).
param([string]$Profile = "", [switch]$DryRun)
$ErrorActionPreference = "Stop"
$T = $PSScriptRoot
. "$T\profiles\profiles.ps1"
if (-not $Profile) { $Profile = Get-CurrentServerProfileId }
$p = Read-ServerProfile $Profile

$lib = "$T\lib-shipped\arm64-v8a\libscorpio.so"
if (-not (Test-Path $lib)) { $lib = "$T\$($p.Work)\lib\arm64-v8a\libscorpio.so" }
$work = Join-Path $T $p.Work
$log = Join-Path $T $p.Log

$envs = [ordered]@{
    WORK                 = $work
    ARC_LIBRARY          = $lib
    ARC_SERVER           = $p.Server
    ARC_CONTENT_URL      = $p.Content
    ARC_BUILD            = "$T\stable"
    ARC_STAGE_CONSOLE    = "1"
    ARC_SLOW_FRAME_MS    = "1000"
    ARC_DUMP_REQUEST     = "$T\_dump.request"
    ARC_STALL_SECONDS    = "10"
}
if ($p.Redirect) { $envs.ARC_SERVER_REDIRECT = $p.Redirect } else { $envs.ARC_NO_REDIRECT = "1" }
if ($p.Allow) { $envs.ARC_TLS_ALLOW = $p.Allow }
if ($p.TraceNet -eq "yes") { $envs.ARC_TRACE_NET = "1" }
if ($p.Contains("AutoContinue") -and $p.AutoContinue -eq "no") { $envs.ARC_NO_AUTO_CONTINUE = "1" }
if ($p.Contains("GameLogFull") -and $p.GameLogFull -eq "yes") { $envs.ARC_GAME_LOG_FULL = "1" }
if ($p.Contains("StackOn") -and $p.StackOn) { $envs.ARC_STACK_ON = $p.StackOn }
if ($p.Contains("TlsTrace") -and $p.TlsTrace -eq "yes") { $envs.ARC_TLS_TRACE = "1" }
if ($p.Contains("AppVersion") -and $p.AppVersion) { $envs.ARC_APP_VERSION = $p.AppVersion }
# Any key spelled ARC_... is passed to the game as that environment variable (2026-12-01).
foreach ($k in @($p.Keys)) { if ($k -like 'ARC_*') { $envs[$k] = $p[$k] } }
# A relative ARC_INIT_META is beside this script, so a copied folder works anywhere (2026-12-01).
if ($envs.Contains("ARC_INIT_META") -and -not [IO.Path]::IsPathRooted($envs.ARC_INIT_META)) {
    $envs.ARC_INIT_META = Join-Path $T $envs.ARC_INIT_META
}
if ($p.Contains("NexusProbe") -and $p.NexusProbe -eq "yes") { $envs.ARC_NEXUS_PROBE = "1"; $envs.ARC_TRACE_PLAYERID = "1" }
# Port settings (2026-12-01): settings.ini beside this script, "Key = yes / no" lines, the same for every server
# profile. A missing file or key leaves the port's own default.
$settings = @{}
if (Test-Path "$T\settings.ini") {
    foreach ($line in Get-Content "$T\settings.ini") {
        # Not $t: PowerShell names ignore case, so $t would overwrite $T, the game folder (2026-12-01 launch failure).
        $entry = $line.Trim()
        if (-not $entry -or $entry.StartsWith("#")) { continue }
        $i = $entry.IndexOf("=")
        if ($i -gt 0) { $settings[$entry.Substring(0, $i).Trim()] = $entry.Substring($i + 1).Trim() }
    }
}
# ShrinkIndicatorsWithZoom: the icons over buildings and characters shrink as you zoom out (ARC_INDICATOR_SCALE).
# Font: helvetica or game (the cartoon font). Without the key the server decides (ARC_FONT).
if ($settings.ContainsKey("Font") -and $settings.Font -in @("helvetica", "game")) { $envs.ARC_FONT = $settings.Font }
# MouseStraightToUI: yes = the mouse presses the game's buttons and indicators directly, left clicks elsewhere do
# nothing, a right drag pans (ARC_MOUSE_UI). no or no line = every click is a touch, as before.
if ($settings.ContainsKey("MouseStraightToUI")) {
    $envs.ARC_MOUSE_UI = $(if ($settings.MouseStraightToUI -eq "yes") { "1" } else { "0" })
}
# The F1 settings panel (2026-12-03) reads and writes settings.ini itself, so it is told where the file is.
$envs.ARC_SETTINGS_INI = "$T\settings.ini"
# The panel's other yes / no keys: each is on unless its line says no.
$toggles = [ordered]@{ RightClickMove = "ARC_RIGHT_CLICK_MOVE"; WasdPan = "ARC_PAN"; JobListTop = "ARC_JOBLIST_TOP"
    StoreOpenLeft = "ARC_STORE_OPEN_LEFT"; ZoomMemory = "ARC_ZOOM_MEMORY" }
foreach ($k in $toggles.Keys) {
    if ($settings.ContainsKey($k)) { $envs[$toggles[$k]] = $(if ($settings[$k] -eq "no") { "0" } else { "1" }) }
}
# ZoomLimits: vanilla (the stock 0.6 to 1.4), recommended (0.3 to 1.5) or custom (ZoomMin and ZoomMax).
if ($settings.ContainsKey("ZoomLimits")) {
    switch ($settings.ZoomLimits) {
        "vanilla" { $envs.ARC_ZOOM_MIN = "0.6"; $envs.ARC_ZOOM_MAX = "1.4" }
        "recommended" { $envs.ARC_ZOOM_MIN = "0.3"; $envs.ARC_ZOOM_MAX = "1.5" }
        "custom" {
            if ($settings.ContainsKey("ZoomMin")) { $envs.ARC_ZOOM_MIN = $settings.ZoomMin }
            if ($settings.ContainsKey("ZoomMax")) { $envs.ARC_ZOOM_MAX = $settings.ZoomMax }
        }
    }
}
# IndicatorClickMargins: "left top right bottom" percents around a floating icon for the mouse (ARC_INDICATOR_HIT_MARGINS).
if ($settings.ContainsKey("IndicatorClickMargins")) { $envs.ARC_INDICATOR_HIT_MARGINS = $settings.IndicatorClickMargins }
if ($settings.ContainsKey("ShrinkIndicatorsWithZoom")) {
    $envs.ARC_INDICATOR_SCALE = $(if ($settings.ShrinkIndicatorsWithZoom -eq "no") { "0" } else { "1" })
}
if (-not $env:ARC_NO_PLAY_STATS) {
    $envs.ARC_MEM_STATS = "1"; $envs.ARC_TRACE_AUDIO = "1"; $envs.ARC_AUDIO_PEEK = "1"
}
if (Test-Path "$T\mods\overlay\dlc") { $envs.ARC_ASSET_OVERLAY = "$T\mods\overlay" }
# NoWinter = yes: the same mods plus the green, snow-free town (tools\mod_scripts.py --no-winter), when built.
if ($settings.ContainsKey("NoWinter") -and $settings.NoWinter -eq "yes" -and (Test-Path "$T\mods\overlay-nowinter\dlc")) {
    $envs.ARC_ASSET_OVERLAY = "$T\mods\overlay-nowinter"
}

Write-Host "Server profile: $($p.Name) ($Profile)"
if ($DryRun) {
    Write-Host "DRY RUN - nothing started. Settings:"
    $envs.GetEnumerator() | ForEach-Object { Write-Host ("  {0} = {1}" -f $_.Key, $_.Value) }
    Write-Host "  start the local server: $($p.LocalServer)"
    Write-Host "  log: $log"
    exit 0
}
if (-not (Test-Path "$T\stable\arc_boot.exe")) { throw "no stable build in $T\stable -- run promote-stable.cmd first" }
if (-not (Test-Path $work)) { throw "the profile's state folder $work does not exist" }

if ($p.LocalServer -eq "yes") {
    $up = $false
    try { Invoke-WebRequest -UseBasicParsing http://127.0.0.1:9000/probe -TimeoutSec 3 | Out-Null; $up = $true } catch {}
    if (-not $up) {
        Write-Host "starting the local server..."
        Start-Process -FilePath "$T\.venv-server\Scripts\python.exe" -ArgumentList "-u", "tsto_server.py" `
            -WorkingDirectory "$T\server" -WindowStyle Hidden `
            -RedirectStandardOutput "$T\_server-play.log" -RedirectStandardError "$T\_server-play.err"
        Start-Sleep -Seconds 4
    }
}

foreach ($kv in $envs.GetEnumerator()) { Set-Item -Path "Env:$($kv.Key)" -Value $kv.Value }
if (Test-Path "$T\stable\BUILD.txt") { Get-Content "$T\stable\BUILD.txt" }
$prev = [IO.Path]::ChangeExtension($log, $null).TrimEnd(".") + "-prev.log"
if (Test-Path $log) { Move-Item -Force $log $prev }
Write-Host "starting the game (log: $($p.Log))..."
& cmd /c "`"$T\run-tsto.bat`" > `"$log`" 2>&1"
# The game's own exit code (0 closed normally, 2 a fault), for Tapped Out.exe to report (2026-12-01).
$code = $LASTEXITCODE
Write-Host "the game ended (exit $code)"
exit $code
