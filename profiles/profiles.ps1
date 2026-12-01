# profiles.ps1 -- server profiles for play.ps1 and launcher.ps1 (2026-12-01). Dot-source it: . "$PSScriptRoot\profiles\profiles.ps1"
# A profile is profiles\NAME.ini ("Key = value" lines, # comments). The current one is named in profiles\current.txt.

$ProfileDir = Split-Path -Parent $MyInvocation.MyCommand.Path

function Read-ServerProfile([string]$Id) {
    $path = Join-Path $ProfileDir "$Id.ini"
    if (-not (Test-Path $path)) { throw "no server profile '$Id' ($path)" }
    $p = [ordered]@{ Id = $Id }
    foreach ($line in Get-Content $path) {
        $t = $line.Trim()
        if ($t -eq "" -or $t.StartsWith("#")) { continue }
        $i = $t.IndexOf("=")
        if ($i -lt 1) { continue }
        $p[$t.Substring(0, $i).Trim()] = $t.Substring($i + 1).Trim()
    }
    foreach ($k in "Name", "Description", "Server", "Content", "LocalServer", "Redirect", "Allow", "Work", "Log", "TraceNet") {
        if (-not $p.Contains($k)) { $p[$k] = "" }
    }
    if (-not $p.Name) { $p.Name = $Id }
    if (-not $p.Work) { $p.Work = "work" }
    if (-not $p.Log) { $p.Log = "_play.log" }
    return $p
}

function Get-ServerProfiles {
    Get-ChildItem (Join-Path $ProfileDir "*.ini") | Sort-Object Name | ForEach-Object { Read-ServerProfile $_.BaseName }
}

function Get-CurrentServerProfileId {
    $f = Join-Path $ProfileDir "current.txt"
    $id = if (Test-Path $f) { (Get-Content $f -TotalCount 1).Trim() } else { "" }
    if (-not $id -or -not (Test-Path (Join-Path $ProfileDir "$id.ini"))) { $id = "local" }
    return $id
}

function Set-CurrentServerProfileId([string]$Id) {
    if (-not (Test-Path (Join-Path $ProfileDir "$Id.ini"))) { throw "no server profile '$Id'" }
    Set-Content -Path (Join-Path $ProfileDir "current.txt") -Value $Id -Encoding ascii
}
