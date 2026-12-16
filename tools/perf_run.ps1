# perf_run.ps1 NAME -Town FILE [-Sample MS] -- one hidden timing run of a standing town (2026-12-16).
#
# Every frame's time goes into testruns\NAME.log (ARC_SLOW_FRAME_MS=1); with -Sample the time profile goes into
# testruns\NAME-samples.txt as well. Take the times from a run without -Sample: the sampler stops the game's thread
# for each sample. The run zooms out, stands still for -Hold frames, zooms in, stands still again; the two spans are
# printed as "spans A-B C-D" for tools\perf_frames.py.
#
# Quiet-PC check: the CPU that other programs use is measured before the run and during it. Over -MaxOther percent of
# the whole processor before the run: it is refused (-Force runs it anyway). During it: the run is marked NOT QUIET.
param([Parameter(Mandatory = $true)][string]$Name, [string]$Town = "springfield-20261213", [int]$Sample = 0,
      [int]$Settle = 1600, [int]$Hold = 200, [string]$Window = "2560x1440", [int]$MaxOther = 8, [string]$Extra = "",
      [int]$LimitSeconds = 480, [switch]$Force)
$T = Split-Path -Parent $PSScriptRoot
if (Get-Process arc_boot, 'Tapped Out' -ErrorAction SilentlyContinue) { "a game is running - no timing run"; exit 2 }

# Percent of the whole processor used by everything but the given process names, over some seconds.
function Get-OtherCpu([int]$Seconds, [string[]]$Not) {
  $cores = [Environment]::ProcessorCount
  function Sum { $h = @{}; foreach ($p in Get-Process) { if ($Not -notcontains $p.ProcessName -and $p.ProcessName -ne 'Idle') { try { $h["$($p.Id)"] = @($p.ProcessName, $p.TotalProcessorTime.TotalSeconds) } catch {} } }; $h }
  $a = Sum; $t0 = Get-Date; Start-Sleep -Seconds $Seconds; $b = Sum; $dt = ((Get-Date) - $t0).TotalSeconds
  $by = @{}
  foreach ($k in $b.Keys) { if ($a.ContainsKey($k) -and $a[$k][1] -ne $null -and $b[$k][1] -ne $null) { $by[$b[$k][0]] += $b[$k][1] - $a[$k][1] } }
  $all = ($by.Values | Measure-Object -Sum).Sum
  $top = $by.GetEnumerator() | Sort-Object Value -Descending | Select-Object -First 3 | ForEach-Object { "$($_.Key) $([math]::Round(100 * $_.Value / $dt / $cores, 1))%" }
  [pscustomobject]@{ Percent = [math]::Round(100 * $all / $dt / $cores, 1); Top = $top -join ', ' }
}
$before = Get-OtherCpu 6 @()
"before: other programs use $($before.Percent)% ($($before.Top))"
if ($before.Percent -gt $MaxOther -and -not $Force) { "PC not quiet (limit $MaxOther%) - no timing run"; exit 4 }

Get-ChildItem Env: | Where-Object { $_.Name -like 'ARC_*' } | ForEach-Object { Remove-Item "Env:$($_.Name)" }
$env:ARC_ASSET_OVERLAY = "$T\mods\overlay"
Copy-Item "$T\testruns\panel-settings.ini" "$T\testruns\$Name-settings.ini" -Force
$env:ARC_SETTINGS_INI = "$T\testruns\$Name-settings.ini"
$env:ARC_MOUSE_UI = "1"
$env:ARC_TEST_TOWN = "$T\testruns\towns\$Town"
$env:ARC_WINDOW = $Window
$env:ARC_TEST_BUILD = "build-opt"
$env:ARC_SLOW_FRAME_MS = "1"
"zoom = 0.4" | Set-Content "$T\testruns\$Name-view.ini"; $env:ARC_VIEW_STATE = "$T\testruns\$Name-view.ini"; $env:ARC_ZOOM_MEMORY = "1"
if ($Sample) { $env:ARC_SAMPLE_MS = "$Sample"; $env:ARC_SAMPLE_OUT = "$T\testruns\$Name-samples.txt" }
foreach ($e in ($Extra -split ';' | Where-Object { $_ })) { $k, $v = $e -split '=', 2; Set-Item "Env:$k" $v }
$steps = @(); for ($f = 1150; $f -lt $Settle - 60; $f += 50) { $steps += "${f}:backifmenu" }
$a1 = $Settle; $a2 = $a1 + $Hold; $b1 = $a2 + 120; $b2 = $b1 + $Hold
$steps += "$($a2 + 2):shot=$T\testruns\shots\$Name-out.ppm", "$($a2 + 10):wheel=8@1280x720", "$($b2 + 2):shot=$T\testruns\shots\$Name-in.ppm"
$env:ARC_WINDOW_SCRIPT = $steps -join ","
$t0 = Get-Date
$run = Start-Process cmd -ArgumentList "/c", "`"`"$T\scripts\_run.cmd`" $Name $($b2 + 10)`"" -WindowStyle Hidden -PassThru
$worst = 0; $worstTop = ""
while (-not $run.HasExited) {
  $o = Get-OtherCpu 10 @('arc_boot')
  if ($o.Percent -gt $worst) { $worst = $o.Percent; $worstTop = $o.Top }
  if (((Get-Date) - $t0).TotalSeconds -gt $LimitSeconds) {
    # Only the test build's own process, started by the run above.
    Get-Process arc_boot -ErrorAction SilentlyContinue | Where-Object { $_.Path -like '*\build-opt\*' } | Stop-Process -Force
    "STOPPED after $LimitSeconds s"; $run.WaitForExit(30000) | Out-Null; break
  }
}
"run took $([int]((Get-Date) - $t0).TotalSeconds) s; during it other programs used at most $worst% ($worstTop)$(if ($worst -gt $MaxOther) { ' -- NOT QUIET' })"
Get-Content "$T\testruns\$Name.log" -Tail 2
"spans $a1-$a2 $b1-$b2"
"still running: $(@(Get-Process arc_boot -ErrorAction SilentlyContinue).Count)"
