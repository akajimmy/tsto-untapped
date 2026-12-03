# callers.ps1 -- every reference to each address (calls and data, e.g. vtable slots), with the function it is in
# (2026-12-02).
#   callers.ps1 0x13fb398 0x13ff4c8
#   callers.ps1 ptr:0x1a518e0      (the pointer stored there, e.g. a vtable slot)
# Runs FindCallers.java read-only on _deps\ghidra-proj; the results are the lines starting "REF".
param([Parameter(Mandatory, ValueFromRemainingArguments)][string[]]$Address)
$T = Split-Path (Split-Path $PSScriptRoot)
$G = "$T\_deps\ghidra\ghidra_12.2_PUBLIC"
$env:JAVA_HOME = (Get-ChildItem "$T\_deps\jdk25" -Directory | Select-Object -First 1).FullName
# Same settings folders as import.ps1 (AppData is redirected when started from the Claude desktop app).
$env:APPDATA = "$T\_deps\ghidra-user\Roaming"
$env:LOCALAPPDATA = "$T\_deps\ghidra-user\Local"
& "$G\support\analyzeHeadless.bat" "$T\_deps\ghidra-proj" tsto -process libscorpio.so -noanalysis -readOnly `
  -scriptPath "$T\tools\ghidra" -postScript FindCallers.java @Address -log "$T\_deps\ghidra-callers.log" |
  Select-String "REF "
