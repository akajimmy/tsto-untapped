# decomp.ps1 -- export Ghidra's decompile of functions from the analysed project (2026-12-02, pilot step 4).
#   decomp.ps1 -Out _deps\decomp\store -Depth 1 0x8f0d28 0xc00400 ...
# Runs ExportDecomp.java read-only on _deps\ghidra-proj (made by import.ps1); see that script for the output.
param([Parameter(Mandatory)][string]$Out, [int]$Depth = 0, [Parameter(Mandatory, ValueFromRemainingArguments)][string[]]$Addr)
$T = Split-Path (Split-Path $PSScriptRoot)
$G = "$T\_deps\ghidra\ghidra_12.2_PUBLIC"
$env:JAVA_HOME = (Get-ChildItem "$T\_deps\jdk25" -Directory | Select-Object -First 1).FullName
# Same settings folders as import.ps1 (AppData is redirected when started from the Claude desktop app).
$env:APPDATA = "$T\_deps\ghidra-user\Roaming"
$env:LOCALAPPDATA = "$T\_deps\ghidra-user\Local"
if (-not [IO.Path]::IsPathRooted($Out)) { $Out = Join-Path $T $Out }
& "$G\support\analyzeHeadless.bat" "$T\_deps\ghidra-proj" tsto -process libscorpio.so -noanalysis -readOnly `
  -scriptPath "$T\tools\ghidra" -postScript ExportDecomp.java $Out $Depth @Addr -log "$T\_deps\ghidra-decomp.log"
"=== analyzeHeadless exit $LASTEXITCODE"
