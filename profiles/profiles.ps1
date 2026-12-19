# profiles.ps1 -- server profiles for play.ps1 and launcher.ps1 (2026-12-01). Dot-source it: . "$PSScriptRoot\profiles\profiles.ps1"
# A profile is profiles\NAME.ini ("Key = value" lines, # comments). The current one is named in profiles\current.txt.

$ProfileDir = Split-Path -Parent $MyInvocation.MyCommand.Path

function Read-ServerProfile([string]$Id) {
    $path = Join-Path $ProfileDir "$Id.ini"
    if (-not (Test-Path -LiteralPath $path)) { throw "no server profile '$Id' ($path)" }
    $p = [ordered]@{ Id = $Id }
    foreach ($line in Get-Content -LiteralPath $path) {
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
    Get-ChildItem -LiteralPath $ProfileDir -Filter "*.ini" | Sort-Object Name | ForEach-Object { Read-ServerProfile $_.BaseName }
}

function Get-CurrentServerProfileId {
    $f = Join-Path $ProfileDir "current.txt"
    $id = if (Test-Path -LiteralPath $f) { (Get-Content -LiteralPath $f -TotalCount 1).Trim() } else { "" }
    if (-not $id -or -not (Test-Path -LiteralPath (Join-Path $ProfileDir "$id.ini"))) { $id = "local" }
    return $id
}

function Set-CurrentServerProfileId([string]$Id) {
    if (-not (Test-Path -LiteralPath (Join-Path $ProfileDir "$Id.ini"))) { throw "no server profile '$Id'" }
    Set-Content -LiteralPath (Join-Path $ProfileDir "current.txt") -Value $Id -Encoding ascii
}
