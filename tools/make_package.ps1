# make_package.ps1 [-Out FOLDER] [-NoZip] [-BuildDir DIR] -- a copy of the port to give to someone else (2026-12-01).
#
# Builds FOLDER\TappedOut (default: the folder beside this repository, named after it plus -package) and zips it with 7-Zip. The top level holds
# only what a player touches:
#   Tapped Out.exe            plays (no console window)
#   Tapped Out Settings.exe   server and settings
#   README.txt
#   app\                      everything else: the stable build with the Visual C++ runtime DLLs beside it, the
#                             shipped game library, the content (core, dlc, audio, dexopt) in an empty state folder,
#                             the init text, the Android certificate store, the mods overlay, play.ps1,
#                             run-tsto.bat, profiles (Project Springfield only), settings-default.ini, the icon. Logs go here.
# NOT copied, on purpose: anything personal or local. No login records, tokens, prefs, saves or logs from
# work-springfield, no local server. The player signs in with their own email.
# -BuildDir takes the game exe from another folder than stable (a test of a build not yet promoted).
# Progress goes to the console and to FOLDER\make_package.log, one line per step, with robocopy's own log per copy.
param([string]$Out = "", [switch]$NoZip, [string]$BuildDir = "")
$ErrorActionPreference = "Stop"
$T = Split-Path -Parent $PSScriptRoot
if (-not $Out) { $Out = "$T-package" }
if (-not $BuildDir) { $BuildDir = "$T\stable" }
$P = Join-Path $Out "TappedOut"
$A = Join-Path $P "app"
$log = Join-Path $Out "make_package.log"

if (Test-Path $P) { throw "$P already exists; move or delete it first (nothing is overwritten)" }
New-Item -ItemType Directory -Force $Out | Out-Null
New-Item -ItemType Directory $P, $A | Out-Null

function Note([string]$m) {
    $line = "{0:HH:mm:ss} {1}" -f (Get-Date), $m
    Write-Host $line
    Add-Content -Path $log -Value $line -Encoding utf8
}
function Copy-Tree([string]$from, [string]$to) {
    $rel = $to.Substring($P.Length + 1)
    $rlog = Join-Path $Out ("robocopy-" + ($rel -replace '[\\/]', '_') + ".log")
    & robocopy $from $to /E /NP /NJH /R:1 /W:1 /MT:8 "/LOG:$rlog" | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "robocopy $from failed ($LASTEXITCODE), see $rlog" }
    $n = (Get-ChildItem $to -Recurse -File | Measure-Object Length -Sum)
    Note ("  {0}: {1} files, {2:N0} MB" -f $rel, $n.Count, ($n.Sum / 1MB))
}
function Need([string]$path) { if (-not (Test-Path $path)) { throw "missing: $path" } }

Note "package: $P (from $T, game exe from $BuildDir)"
Need "$BuildDir\arc_boot.exe"; Need "$T\lib-shipped"; Need "$T\work-springfield\init-meta.txt"; Need "$T\tsto.ico"
Need "$T\Tapped Out.exe"; Need "$T\Tapped Out Settings.exe"
foreach ($c in "core", "dlc", "audio", "dexopt") { Need "$T\work\assets\$c" }

Note "1/6 programs and build"
Copy-Item "$T\Tapped Out.exe", "$T\Tapped Out Settings.exe" "$P\"
Copy-Item "$T\tools\package-README.txt" "$P\README.txt"
New-Item -ItemType Directory "$A\stable" | Out-Null
foreach ($f in "arc_boot.exe", "arc_boot.map", "SDL2.dll", "libz.dll") { Copy-Item "$BuildDir\$f" "$A\stable\" }
if (Test-Path "$BuildDir\BUILD.txt") { Copy-Item "$BuildDir\BUILD.txt" "$A\stable\" }
else { Set-Content "$A\stable\BUILD.txt" "test build from $BuildDir, $(Get-Date -Format 'yyyy-MM-dd HH:mm')" -Encoding ascii }
# The Visual C++ runtime, app-local, so the PC needs no redistributable installed.
foreach ($f in "msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll") { Copy-Item "$env:WINDIR\System32\$f" "$A\stable\" }
if ((Get-FileHash "$BuildDir\arc_boot.exe").Hash -ne (Get-FileHash "$A\stable\arc_boot.exe").Hash) { throw "arc_boot.exe copy differs" }
Note ("  build: {0}" -f (Get-Content "$A\stable\BUILD.txt"))

Note "2/6 scripts and settings"
foreach ($f in "play.ps1", "run-tsto.bat", "settings-default.ini", "tsto.ico") { Copy-Item "$T\$f" "$A\" }
New-Item -ItemType Directory "$A\profiles" | Out-Null
Copy-Item "$T\profiles\profiles.ps1", "$T\profiles\springfield.ini" "$A\profiles\"
Set-Content -Path "$A\profiles\current.txt" -Value "springfield" -Encoding ascii

Note "3/6 game library, certificates, mods"
Copy-Tree "$T\lib-shipped" "$A\lib-shipped"
Copy-Tree "$T\cacerts-android" "$A\cacerts-android"
if (Test-Path "$T\mods\overlay") { Copy-Tree "$T\mods\overlay" "$A\mods\overlay" }

Note "4/6 content (about 4 GB)"
New-Item -ItemType Directory "$A\work-springfield\assets" -Force | Out-Null
Copy-Item "$T\work-springfield\init-meta.txt" "$A\work-springfield\"
foreach ($c in "core", "audio", "dexopt", "dlc") { Copy-Tree "$T\work\assets\$c" "$A\work-springfield\assets\$c" }

Note "5/6 checks"
# Nothing personal may have come along: the state folder holds only the four content folders and the init text.
$stray = Get-ChildItem "$A\work-springfield\assets" | Where-Object { $_.Name -notin "core", "audio", "dexopt", "dlc" }
if ($stray) { throw "unexpected files in the state folder: $($stray.Name -join ', ')" }
$bad = Get-ChildItem $P -Recurse -File | Where-Object { $_.Name -match '^(token-|cached|Cached|prefs\.txt|usertoken|_.*\.log$)' }
if ($bad) { throw "personal files in the package: $($bad.FullName -join ', ')" }
$top = (Get-ChildItem $P | ForEach-Object Name) -join ", "
Note "  top level: $top"
$sum = Get-ChildItem $P -Recurse -File | Measure-Object Length -Sum
Note ("  package: {0} files, {1:N0} MB" -f $sum.Count, ($sum.Sum / 1MB))

if ($NoZip) { Note "6/6 zip skipped (-NoZip)"; exit 0 }
Note "6/6 zip"
$zip = Join-Path $Out ("TappedOut-{0:yyyyMMdd}.zip" -f (Get-Date))
if (Test-Path $zip) { throw "$zip already exists" }
$sz = "$env:ProgramFiles\7-Zip\7z.exe"
if (-not (Test-Path $sz)) { throw "7-Zip not found at $sz" }
# -mx1: the DLC packs are already compressed, so harder settings take far longer for almost nothing.
& $sz a -tzip -mx1 -bsp1 -bb0 $zip $P | ForEach-Object { if ($_ -match '\d+%') { Write-Host -NoNewline "`r$_" } }
Write-Host ""
if ($LASTEXITCODE -ne 0) { throw "7-Zip failed ($LASTEXITCODE)" }
& $sz t $zip | Select-String "Everything is Ok|Errors" | ForEach-Object { Note "  test: $_" }
Note ("  zip: {0} ({1:N0} MB)" -f $zip, ((Get-Item $zip).Length / 1MB))
