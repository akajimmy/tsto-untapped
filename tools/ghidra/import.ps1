# import.ps1 -- import the shipped libscorpio.so into a Ghidra project and analyse it (2026-12-02; BACKLOG
# decompilation pilot, steps 1 and 2). Ghidra 12.2 and Temurin JDK 25 are in _deps (not in git).
#   Project: _deps\ghidra-proj\tsto.gpr (open it with _deps\ghidra\ghidra_12.2_PUBLIC\ghidraRun.bat).
#   Image base 0, so every offset in CODE-MAP.md is the Ghidra address.
#   After analysis tools\ghidra\ImportTstoNames.java names functions from tools\re_names.txt and the game's
#   signature log strings.
#   Log: _deps\ghidra-import.log (Ghidra's own log, written as it goes) and _deps\ghidra-import-script.log.
# A second run re-analyses the existing program (-process) instead of importing again.
param([int]$Cpus = 6)
$T = Split-Path (Split-Path $PSScriptRoot)
$G = "$T\_deps\ghidra\ghidra_12.2_PUBLIC"
$env:JAVA_HOME = (Get-ChildItem "$T\_deps\jdk25" -Directory | Select-Object -First 1).FullName
$proj = "$T\_deps\ghidra-proj"
New-Item -ItemType Directory -Force $proj | Out-Null
$lib = "$T\lib-shipped\arm64-v8a\libscorpio.so"
$common = @('-scriptPath', "$T\tools\ghidra", '-postScript', 'ImportTstoNames.java', "$T\tools\re_names.txt",
  '-log', "$T\_deps\ghidra-import.log", '-scriptlog', "$T\_deps\ghidra-import-script.log",
  '-max-cpu', "$Cpus", '-analysisTimeoutPerFile', '0')
if (Test-Path "$proj\tsto.rep") {
  & "$G\support\analyzeHeadless.bat" $proj tsto -process libscorpio.so @common
} else {
  & "$G\support\analyzeHeadless.bat" $proj tsto -import $lib -loader ElfLoader -loader-imagebase 0 @common
}
"=== analyzeHeadless exit $LASTEXITCODE"
