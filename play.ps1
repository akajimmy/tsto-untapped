# play.ps1 [PROFILE] [-DryRun] -- play Tapped Out natively (the tstorecomp port) against a server profile
# (2026-12-01). Without PROFILE it plays the current one (profiles\current.txt, set with launcher.ps1); the usual way
# to start it is play.cmd. -DryRun prints the settings and starts nothing.
# What play-native.cmd did is kept: the stable build, the mods overlay, light telemetry, load progress in this
# window, the stall report and the dump request. Per profile: the server, the content address, the network
# allowlist, the state folder and the log. Every profile loads the shipped library (lib-shipped).
param([string]$Profile = "", [switch]$DryRun)
$ErrorActionPreference = "Stop"
$T = $PSScriptRoot
# (Paths are given with -LiteralPath throughout, 2026-12-18: in a folder named with [ or ] every file test took the
# path for a pattern, found nothing, and the game never started.)
. "$T\profiles\profiles.ps1"
# Python: the copy the setup puts in python\ (it also holds what the local server needs), or else the py launcher and
# the server's own environment.
$ownPython = "$T\python\python.exe"
$py = $(if (Test-Path -LiteralPath $ownPython) { $ownPython } else { "py" })
$pyCommand = $(if ($py -eq "py") { "py" } else { '"' + $py + '"' })
$serverPython = $(if (Test-Path -LiteralPath $ownPython) { $ownPython } else { "$T\.venv-server\Scripts\python.exe" })
if (-not $Profile) { $Profile = Get-CurrentServerProfileId }
$p = Read-ServerProfile $Profile

$lib = "$T\lib-shipped\arm64-v8a\libscorpio.so"
if (-not (Test-Path -LiteralPath $lib)) { $lib = "$T\$($p.Work)\lib\arm64-v8a\libscorpio.so" }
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
# profile. A missing key leaves the port's own default. settings.ini is the player's own and not in git: the first
# start makes it from settings-default.ini.
if (-not (Test-Path -LiteralPath "$T\settings.ini") -and (Test-Path -LiteralPath "$T\settings-default.ini")) {
    [IO.File]::Copy("$T\settings-default.ini", "$T\settings.ini")
}
$settings = @{}
if (Test-Path -LiteralPath "$T\settings.ini") {
    foreach ($line in Get-Content -LiteralPath "$T\settings.ini") {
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
    StoreOpenLeft = "ARC_STORE_OPEN_LEFT"; ZoomMemory = "ARC_ZOOM_MEMORY"; ConsolidateDrops = "ARC_CONSOLIDATE_DROPS"
    AutoCollectDrops = "ARC_AUTO_COLLECT_DROPS"; MuteMerrymakers = "ARC_MUTE_MERRYMAKERS"
    CensusButton = "ARC_CENSUS_BUTTON" }
foreach ($k in $toggles.Keys) {
    if ($settings.ContainsKey($k)) { $envs[$toggles[$k]] = $(if ($settings[$k] -eq "no") { "0" } else { "1" }) }
}
# SkipLoginScreen (2026-12-20): yes = straight into town (mods\title.cpp). Anything else keeps the title screen and
# taps nothing, so a new online player can log in there. A value already in the environment is left alone.
if (-not $env:ARC_SKIP_TITLE) {
    if ($settings.ContainsKey("SkipLoginScreen") -and $settings.SkipLoginScreen -eq "yes") { $envs.ARC_SKIP_TITLE = "1" }
    else { $envs.ARC_SKIP_TITLE = "0"; $envs.ARC_NO_AUTO_CONTINUE = "1" }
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
    # yes = every icon, no = none, custom = by group (the F1 panel's Customize; each group on unless its line says no).
    $envs.ARC_INDICATOR_SCALE = $(switch ($settings.ShrinkIndicatorsWithZoom) { "no" { "0" } "custom" { "custom" } default { "1" } })
}
$iconGroups = [ordered]@{ IconsQuest = "ARC_INDICATOR_SCALE_QUEST"; IconsJob = "ARC_INDICATOR_SCALE_JOB"
    IconsBuilding = "ARC_INDICATOR_SCALE_BUILDING"; IconsGround = "ARC_INDICATOR_SCALE_GROUND"
    IconsLand = "ARC_INDICATOR_SCALE_LAND" }
foreach ($k in $iconGroups.Keys) {
    if ($settings.ContainsKey($k)) { $envs[$iconGroups[$k]] = $(if ($settings[$k] -eq "no") { "0" } else { "1" }) }
}
# SmoothEdges: off, 1.5 or 2 = the town drawn at that many times the window's size and scaled down (ARC_RENDER_SCALE).
if ($settings.ContainsKey("SmoothEdges")) {
    $envs.ARC_RENDER_SCALE = $(switch ($settings.SmoothEdges) { "1.5" { "1.5" } "2" { "2" } default { "1" } })
}
# WheelZoomSpeed: slow, normal or fast = one notch of the mouse wheel multiplies the zoom by 1.05, 1.1 or 1.2
# (ARC_ZOOM_SPEED). A number between 1.01 and 2 is passed on as it is.
if ($settings.ContainsKey("WheelZoomSpeed")) {
    $envs.ARC_ZOOM_SPEED = $(switch -Regex ($settings.WheelZoomSpeed) {
        '^slow$' { "1.05" } '^fast$' { "1.2" } '^[12](\.\d+)?$' { $settings.WheelZoomSpeed } default { "1.1" } })
}
# StoreLayout (2026-12-07): enhanced = the new store (layout C: category column, card grid, detail pane, Featured
# as the front page; ARC_STORE_GRID), vanilla or no line = the game's own store. StoreCardsPerRow: 3 to 8 (default 4).
if ($settings.ContainsKey("StoreLayout") -and $settings.StoreLayout -eq "enhanced") {
    $perRow = 4
    if ($settings.ContainsKey("StoreCardsPerRow") -and $settings.StoreCardsPerRow -match '^[3-8]$') { $perRow = [int]$settings.StoreCardsPerRow }
    $envs.ARC_STORE_GRID = "${perRow}x3"
}
# StoreUISize (2026-12-08): the new store's whole screen as a percent of full size, 50 to 100 (ARC_STORE_UI_SIZE;
# the F1 panel offers 100, 90, 80 and 70).
if ($settings.ContainsKey("StoreUISize") -and $settings.StoreUISize -match '^(5\d|[6-9]\d|100)$') {
    $envs.ARC_STORE_UI_SIZE = $settings.StoreUISize
}
# HudSizeBar, HudSizeRound, HudSizeBottom, HudSizeTasks (2026-12-17): the sizes of the town screen's level bar, top
# buttons, bottom buttons and task list, in percent, 50 to 200 (ARC_HUD_SIZE_...; F1 panel: Sizes).
foreach ($k in "Bar", "Round", "Bottom", "Tasks") {
    if ($settings.ContainsKey("HudSize$k") -and $settings["HudSize$k"] -match '^([5-9]\d|1\d\d|200)$') { $envs["ARC_HUD_SIZE_$($k.ToUpper())"] = $settings["HudSize$k"] }
}
# StoreSort and StoreFilters (2026-12-08): the new store's sort and filter bar, written by the game when they change
# (mods\store_src.cpp). StoreSort: store, low, high, newest, name, cashhour or xphour. StoreFilters: a comma list of
# locked, afford, new, limited, cash, donuts, currency:NAME (or none).
if ($settings.ContainsKey("StoreSort") -and $settings.StoreSort -match '^(store|low|high|newest|name|cashhour|xphour)$') {
    $envs.ARC_STORE_SORT_BY = $settings.StoreSort
}
if ($settings.ContainsKey("StoreFilters") -and $settings.StoreFilters -match '^[A-Za-z0-9_,:]+$') {
    $envs.ARC_STORE_FILTERS = $settings.StoreFilters
}
# JobList (2026-12-16): enhanced = the new lists for jobs, buildings and the census (ARC_JOB_LIST), vanilla or no line = the game's own.
# CensusSort: idle, idle-last, name or time, the Town Census's order, written by its sort button (ARC_CENSUS_SORT).
# JobListSort: game, time or hour, written by the game when its sort button is pressed (ARC_JOB_LIST_SORT).
# JobListAtIdle: yes = a job list, either one, opens beside the idle citizens button (ARC_JOB_LIST_CORNER); button = only
# when that button opened it.
if ($settings.ContainsKey("JobList") -and $settings.JobList -eq "enhanced") { $envs.ARC_JOB_LIST = "1" }
# JobListCannot: show or hide, the jobs that cannot be started now, written by the eye button (ARC_JOB_LIST_CANNOT).
if ($settings.ContainsKey("JobListCannot") -and $settings.JobListCannot -match '^(show|hide)$') { $envs.ARC_JOB_LIST_CANNOT = $settings.JobListCannot }
if ($settings.ContainsKey("CensusSort") -and $settings.CensusSort -match '^(idle|idle-last|name|time)$') { $envs.ARC_CENSUS_SORT = $settings.CensusSort }
if ($settings.ContainsKey("JobListSort") -and $settings.JobListSort -match '^(game|time|hour)$') { $envs.ARC_JOB_LIST_SORT = $settings.JobListSort }
if ($settings.ContainsKey("JobListAtIdle")) {
    if ($settings.JobListAtIdle -eq "yes") { $envs.ARC_JOB_LIST_CORNER = "1" }
    if ($settings.JobListAtIdle -eq "button") { $envs.ARC_JOB_LIST_CORNER = "button" }
}
# For the development copy only (2026-12-18: every player's game ran these four reports all session and wrote
# them to its log). ARC_PLAY_STATS=1 turns them on anywhere, ARC_NO_PLAY_STATS=1 off.
if (-not $env:ARC_NO_PLAY_STATS -and ($env:ARC_PLAY_STATS -or (Test-Path -LiteralPath "$T\.git"))) {
    $envs.ARC_MEM_STATS = "1"; $envs.ARC_TRACE_AUDIO = "1"; $envs.ARC_AUDIO_PEEK = "1"
    $envs.ARC_ATLAS_TRACE = "2"  # which pictures come back to the graphics card, every 600 frames (2026-12-17)
}
# New game scripts from the server (2026-12-04, Nick: "can we accomodate that automatically going forward and/or
# can we throw up a warning when it does"). The server sometimes sends a new gamescripts revision; the game uses it
# in the session that downloads it (seen 2026-12-05; the game does the same step itself then, through
# ARC_OVERLAY_REFRESH_CMD below). The overlays only carried the revisions there were when they were built, so
# the game read the plain scripts again: winter back, no zoom bar art, no store sort button. Before each start the
# overlays get a modded copy of any revision they lack (tools\mod_scripts.py --new-scripts-only adds, never
# removes). If that fails, a message box says so before the game starts.
$scriptRevs = @(Get-ChildItem -LiteralPath "$work\assets\dlc\Main" -Directory -Filter "gamescripts-r*" -ErrorAction SilentlyContinue |
    ForEach-Object Name)
# Only the revision the game uses is kept modded, the one downloaded last (2026-12-21: Nick's install had kept 17, and
# a change to the script mods made all of them again for each overlay, a minute and a half with nothing on screen).
# The game asks for any other one itself (ARC_OVERLAY_REFRESH_CMD below). mod_scripts.py --current-only picks the
# same revision, by its archive's time.
$currentRev = @(Get-ChildItem -LiteralPath "$work\assets\dlc\Main" -Directory -Filter "gamescripts-r*" -ErrorAction SilentlyContinue |
    Sort-Object { $f = Join-Path $_.FullName "1"; if (Test-Path -LiteralPath $f) { (Get-Item -LiteralPath $f).LastWriteTimeUtc } else { $_.LastWriteTimeUtc } } |
    Select-Object -Last 1 | ForEach-Object Name)

# A step that can take a while before the game's window is there (making an overlay) runs with a small window saying
# so, shown once the step has lasted a second (2026-12-21, Nick: the wait looked like a start that had failed, and a
# second start then failed on the first one's log file). Returns the step's output lines and exit code.
function New-PrepareNotice([string]$Text) {
    Add-Type -AssemblyName System.Windows.Forms
    Add-Type -AssemblyName System.Drawing
    $form = New-Object System.Windows.Forms.Form
    $form.Text = "The Simpsons: Tapped Out: Untapped"
    $form.FormBorderStyle = "FixedDialog"; $form.ControlBox = $false; $form.ShowInTaskbar = $true
    $form.StartPosition = "CenterScreen"; $form.TopMost = $true
    $form.ClientSize = New-Object System.Drawing.Size(440, 120)
    $form.BackColor = [System.Drawing.Color]::FromArgb(28, 31, 38)
    if (Test-Path -LiteralPath "$T\tsto.ico") { try { $form.Icon = New-Object System.Drawing.Icon("$T\tsto.ico") } catch {} }
    $head = New-Object System.Windows.Forms.Label
    $head.Text = "Preparing the game..."; $head.ForeColor = [System.Drawing.Color]::White
    $head.Font = New-Object System.Drawing.Font("Segoe UI", 14); $head.AutoSize = $false
    $head.SetBounds(24, 22, 392, 32)
    $body = New-Object System.Windows.Forms.Label
    $body.Text = $Text; $body.ForeColor = [System.Drawing.Color]::FromArgb(170, 176, 188)
    $body.Font = New-Object System.Drawing.Font("Segoe UI", 9.5); $body.AutoSize = $false
    $body.SetBounds(24, 58, 392, 44)
    $form.Controls.Add($head); $form.Controls.Add($body)
    return $form
}
function Invoke-Prepared([string]$File, [string[]]$Arguments, [string]$Text) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $File
    $psi.Arguments = (@($Arguments | ForEach-Object { if ($_ -match '[\s"]') { '"' + $_ + '"' } else { $_ } }) -join " ")
    $psi.UseShellExecute = $false; $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true; $psi.RedirectStandardError = $true
    $form = $null
    try {
        $p = [System.Diagnostics.Process]::Start($psi)
        $out = $p.StandardOutput.ReadToEndAsync(); $err = $p.StandardError.ReadToEndAsync()
        $clock = [System.Diagnostics.Stopwatch]::StartNew()
        while (-not $p.WaitForExit(50)) {
            if (-not $form -and $clock.ElapsedMilliseconds -ge 1000) {
                try { $form = New-PrepareNotice $Text; $form.Show() } catch { $form = $null }
            }
            if ($form) { [System.Windows.Forms.Application]::DoEvents() }
        }
        $p.WaitForExit()
        $lines = @(($out.Result + "`n" + $err.Result) -split "`r?`n" | Where-Object { $_ -ne "" })
        return [pscustomobject]@{ Lines = $lines; ExitCode = $p.ExitCode }
    } catch {
        return [pscustomobject]@{ Lines = @("could not run $File`: $_"); ExitCode = -1 }
    } finally {
        if ($form) { $form.Close(); $form.Dispose() }
    }
}
# An overlay made by an older version of the script mods is made again, once (2026-12-17; MODS_VERSION in mod_scripts.py).
$modsVersion = [regex]::Match([IO.File]::ReadAllText("$T\tools\mod_scripts.py"), '(?m)^MODS_VERSION = (\d+)').Groups[1].Value
# The census button (2026-12-21) goes into the game scripts only for a build that answers its press: a build without
# the handler would show a button that does nothing. The overlay's version text says which it was made for.
$censusFlag = @()
# A build that shows the button only while the Town Hall stands (the same day) moves the idle button itself, so it
# gets a layout of its own (--census-hall).
& findstr.exe /m /c:"shown (the Town Hall stands in the town)" "$($envs.ARC_BUILD)\arc_boot.exe" > $null 2> $null
if ($LASTEXITCODE -eq 0) { $censusFlag = @("--census-hall"); $modsVersion += "+census2" }
else {
    & findstr.exe /m /c:"census button: opened" "$($envs.ARC_BUILD)\arc_boot.exe" > $null 2> $null
    if ($LASTEXITCODE -eq 0) { $censusFlag = @("--census-button"); $modsVersion += "+census" }
}
# NoWinter = yes with no snow-free overlay yet (2026-12-11: an installed copy never had one, so the setting did
# nothing there): it is built once, in full, from the game's content (the scripts and the winter art packs), about
# 30 seconds. Not before the content is there: a new player's first session downloads it, and the next start builds
# the overlay. Built beside it and renamed when finished, so a stop or a failure never leaves half an overlay.
$wantNoWinter = $settings.ContainsKey("NoWinter") -and $settings.NoWinter -eq "yes"
if (-not $DryRun -and $wantNoWinter -and -not (Test-Path -LiteralPath "$T\mods\overlay-nowinter\dlc") -and $scriptRevs) {
    $nwDir = "$T\mods\overlay-nowinter"
    $nwTmp = "$T\mods\overlay-nowinter-build"
    Write-Host "NoWinter: building the snow-free overlay (once, about 30 seconds)..."
    if (Test-Path -LiteralPath $nwTmp) { Remove-Item -Recurse -Force -LiteralPath $nwTmp }
    $r = Invoke-Prepared $py (@("-I", "$T\tools\mod_scripts.py", $nwTmp, "--store-settings", "--no-winter") + $censusFlag +
        @("--current-only", "--assets=$work\assets")) "Making the snow-free town. This happens once and takes about half a minute."
    $out = $r.Lines; $nwOk = ($r.ExitCode -eq 0)
    $out | Out-File -Encoding utf8 -LiteralPath "$T\_nowinter_build.log"
    if ($nwOk -and (Test-Path -LiteralPath "$nwTmp\dlc")) {
        if (Test-Path -LiteralPath $nwDir) { Remove-Item -Recurse -Force -LiteralPath $nwDir }  # (only ever an overlay with no dlc folder)
        Rename-Item -LiteralPath $nwTmp -NewName "overlay-nowinter"
    } else {
        Add-Type -AssemblyName System.Windows.Forms
        [void][System.Windows.Forms.MessageBox]::Show(
            "NoWinter is on, but the snow-free town could not be built, so this start keeps the winter look. " +
            "Details: _nowinter_build.log in the game folder.", "Tapped Out: Untapped - NoWinter", "OK", "Warning")
    }
}
$modsUncovered = @()
$modsSkipped = @()
if (-not $DryRun) {
    foreach ($ov in @(@("overlay", "--store-settings"), @("overlay-nowinter", "--store-settings --no-winter"))) {
        $dir = "$T\mods\$($ov[0])"
        if (-not (Test-Path -LiteralPath "$dir\dlc")) { continue }
        # Wanted in the overlay: the revision downloaded last and the one the game read last (the port writes its
        # name to scripts_used.txt; the local server lists an older one than the newest on disk).
        $wantRevs = @($currentRev)
        if (Test-Path -LiteralPath "$dir\scripts_used.txt") {
            foreach ($used in @(Get-Content -LiteralPath "$dir\scripts_used.txt" | ForEach-Object { "$_".Trim() })) {
                if ($used -and ($scriptRevs -contains $used) -and ($wantRevs -notcontains $used)) { $wantRevs += $used }
            }
        }
        $missing = @($wantRevs | Where-Object { -not (Test-Path -LiteralPath "$dir\dlc\Main\$_") })
        $hasVersion = if (Test-Path -LiteralPath "$dir\mods_version.txt") { "$(Get-Content -LiteralPath "$dir\mods_version.txt" -TotalCount 1)".Trim() } else { "1" }
        $older = $scriptRevs -and $hasVersion -ne $modsVersion
        if (-not $missing -and -not $older) { continue }
        if ($older) { Write-Host "mods\$($ov[0]) is from an older version: making its game scripts again (once, a few seconds)..." }
        else { Write-Host "new game scripts from the server ($($missing -join ', ')): adding them to mods\$($ov[0])..." }
        $flags = $ov[1] -split ' '
        # Never stops the launch: a missing Python is reported by the box below like any other failure.
        $r = Invoke-Prepared $py (@("-I", "$T\tools\mod_scripts.py", $dir) + $flags + $censusFlag +
            @("--new-scripts-only", "--current-only", "--assets=$work\assets")) "Updating the game's scripts for this version. This happens once after an update."
        $out = $r.Lines
        $out | Out-File -Encoding utf8 -LiteralPath "$T\_mod_update.log"
        $still = @($wantRevs | Where-Object { -not (Test-Path -LiteralPath "$dir\dlc\Main\$_") })
        if ($still) { $modsUncovered += "mods\$($ov[0]): $($still -join ', ')" }
        # One mod that does not fit the new scripts is left out, the others are in (said once per revision).
        $modsSkipped += @($out | Where-Object { "$_" -match '^MOD SKIPPED: ([^(]+)' } | ForEach-Object { "$_" -replace '^MOD SKIPPED: ([^(]+?) ?\(.*$', '$1' })
    }
}
if ($modsUncovered) {
    Add-Type -AssemblyName System.Windows.Forms
    [void][System.Windows.Forms.MessageBox]::Show(
        "The game server sent new game scripts and the mods could not be added to them:`n`n" +
        ($modsUncovered -join "`n") + "`n`nThe game will start without the script mods (snow may be back, the zoom " +
        "bar and the store sort button may be missing). Details: _mod_update.log in the game folder.",
        "Tapped Out: Untapped - mods not updated", "OK", "Warning")
}
if ($modsSkipped) {
    Add-Type -AssemblyName System.Windows.Forms
    [void][System.Windows.Forms.MessageBox]::Show(
        "The game server sent new game scripts. These mods do not fit them and are left out, everything else works:`n`n" +
        (($modsSkipped | Select-Object -Unique) -join "`n") + "`n`nDetails: _mod_update.log in the game folder.",
        "Tapped Out: Untapped - mods left out", "OK", "Information")
}
# A loading screen the server sent again with smaller pictures (2026-12-16, the Christmas one: 1422 x 800 in place of
# 2731 x 1536) keeps the larger ones the game already downloaded: tools\sharp_splash.py writes such a package into the
# overlays, once per revision. It never stops the launch; without it the game shows the smaller pictures.
$splashes = @(Get-ChildItem ([WildcardPattern]::Escape("$work\assets\dlc") + "\*\core-splashes-*-r*") -Directory -ErrorAction SilentlyContinue |
    Group-Object { $_.Parent.Name + "\" + ($_.Name -replace '-r\d+$', '') } | Where-Object { $_.Count -gt 1 } |
    ForEach-Object { $_.Group } | ForEach-Object { $_.Parent.Name + "\" + $_.Name })
if (-not $DryRun -and $splashes -and (Test-Path -LiteralPath "$T\tools\sharp_splash.py")) {
    foreach ($ov in @("overlay", "overlay-nowinter")) {
        $dir = "$T\mods\$ov"
        if (-not (Test-Path -LiteralPath "$dir\dlc")) { continue }
        if (-not ($splashes | Where-Object { -not (Test-Path -LiteralPath "$dir\dlc\$_") })) { continue }
        $eap = $ErrorActionPreference; $ErrorActionPreference = "Continue"
        try { $out = & $py -I "$T\tools\sharp_splash.py" $dir "--assets=$work\assets" 2>&1 }
        catch { $out = "could not run Python: $_" }
        $ErrorActionPreference = $eap
        $out | Out-File -Encoding utf8 -LiteralPath "$T\_splash_update.log"
    }
}
if (Test-Path -LiteralPath "$T\mods\overlay\dlc") { $envs.ARC_ASSET_OVERLAY = "$T\mods\overlay" }
# NoWinter = yes: the same mods plus the green, snow-free town (tools\mod_scripts.py --no-winter), when built.
if ($wantNoWinter -and (Test-Path -LiteralPath "$T\mods\overlay-nowinter\dlc")) {
    $envs.ARC_ASSET_OVERLAY = "$T\mods\overlay-nowinter"
}
# New game scripts that arrive while the game runs (2026-12-05, Nick: "it reverted to winter again"): the game
# runs this same step itself, before it reads a scripts revision the overlay lacks, and waits for it (about 10
# seconds on the loading screen, once per revision). Output: _mod_update_live.log.
if ($envs.ARC_ASSET_OVERLAY) {
    $liveFlags = if ($envs.ARC_ASSET_OVERLAY -like "*overlay-nowinter") { "--store-settings --no-winter" } else { "--store-settings" }
    if ($censusFlag) { $liveFlags += " " + $censusFlag[0] }
    $liveFlags += " --current-only"
    $envs.ARC_OVERLAY_REFRESH_CMD = "$pyCommand -I `"$T\tools\mod_scripts.py`" `"$($envs.ARC_ASSET_OVERLAY)`" $liveFlags --new-scripts-only `"--assets=$work\assets`""
    $envs.ARC_OVERLAY_REFRESH_LOG = "$T\_mod_update_live.log"
}

Write-Host "Server profile: $($p.Name) ($Profile)"
$dashboard = "$("$($p.Server)".TrimEnd('/'))/dashboard"
if ($DryRun) {
    Write-Host "DRY RUN - nothing started. Settings:"
    $envs.GetEnumerator() | ForEach-Object { Write-Host ("  {0} = {1}" -f $_.Key, $_.Value) }
    Write-Host "  start the local server: $($p.LocalServer)"
    if ($p.LocalServer -eq "yes") { Write-Host "  local server dashboard: $dashboard" }
    Write-Host "  log: $log"
    exit 0
}
if (-not (Test-Path -LiteralPath "$T\stable\arc_boot.exe")) { throw "the game is not built yet: there is no arc_boot.exe in $T\stable (run the setup)" }
if (-not (Test-Path -LiteralPath $work)) { throw "the profile's state folder $work does not exist" }

# The local server: started here when it is not answering on the profile's address, and stopped again when the game
# ends (it writes the town on every save, before it answers, so nothing is lost). One that was already running is left
# alone (2026-12-10: the setup's offline version picks its own port, so the address comes from the profile).
$startedServer = $null
if ($p.LocalServer -eq "yes") {
    $up = $false
    try { Invoke-WebRequest -UseBasicParsing "$($p.Server.TrimEnd('/'))/probe" -TimeoutSec 3 | Out-Null; $up = $true } catch {}
    if (-not $up) {
        Write-Host "starting the local server..."
        # tools\tsto_server_fetch.py is the same server with one addition: a package it does not have (another
        # language's, say) is fetched from EA when the game asks for it.
        $serverScript = $(if (Test-Path -LiteralPath "$T\tools\tsto_server_fetch.py") { "`"$T\tools\tsto_server_fetch.py`"" } else { "tsto_server.py" })
        # Through cmd, which takes the paths as written (2026-12-18): Start-Process reads its folder and its two log
        # paths as patterns, so in a folder named with [ or ] the server did not start.
        $si = New-Object System.Diagnostics.ProcessStartInfo
        $si.FileName = "$env:SystemRoot\System32\cmd.exe"
        $si.Arguments = "/c `"`"$serverPython`" -u $serverScript > `"$T\_server-play.log`" 2> `"$T\_server-play.err`"`""
        $si.WorkingDirectory = "$T\server"
        $si.UseShellExecute = $false
        $si.CreateNoWindow = $true
        $startedServer = [System.Diagnostics.Process]::Start($si)
        foreach ($i in 1..30) {
            Start-Sleep -Milliseconds 500
            try { Invoke-WebRequest -UseBasicParsing "$($p.Server.TrimEnd('/'))/probe" -TimeoutSec 2 | Out-Null; break } catch {}
            if ($startedServer.HasExited) { throw "the local server stopped at once; see $T\_server-play.err" }
        }
    }
}

foreach ($kv in $envs.GetEnumerator()) { Set-Item -Path "Env:$($kv.Key)" -Value $kv.Value }
if (Test-Path -LiteralPath "$T\stable\BUILD.txt") { Get-Content -LiteralPath "$T\stable\BUILD.txt" }
$prev = [IO.Path]::ChangeExtension($log, $null).TrimEnd(".") + "-prev.log"
if (Test-Path -LiteralPath $log) { Move-Item -Force -LiteralPath $log -Destination $prev }
Write-Host "starting the game (log: $($p.Log))..."
# The game's log opens with the address of the local server's own page for picking a past event (the port is the
# setup's choice). Here and not only on screen: this log is written while the game runs, _launcher.log after it ends.
if ($p.LocalServer -eq "yes") { "local server dashboard (answers while the game runs): $dashboard" | Set-Content -Encoding Ascii -LiteralPath $log }
else { Set-Content -Encoding Ascii -LiteralPath $log -Value $null }
& cmd /c "`"$T\run-tsto.bat`" >> `"$log`" 2>&1"
# The game's own exit code (0 closed normally, 2 a fault), for Tapped Out.exe to report (2026-12-01).
$code = $LASTEXITCODE
Write-Host "the game ended (exit $code)"
if ($startedServer -and -not $startedServer.HasExited) {
    # The server's Python can start a second one (a virtual environment's does); both go.
    # It and everything it started: cmd, the Python under it, and that one's own Python when it is a virtual environment's.
    & "$env:SystemRoot\System32\taskkill.exe" /T /F /PID $startedServer.Id 2>&1 | Out-Null
    Write-Host "the local server was stopped"
}
exit $code
