# strrefs.ps1 -- functions that reference strings containing each argument (2026-12-02).
#   strrefs.ps1 FrontEndState_TapToContinue "Load Completed"
# Runs FindStringRefs.java read-only on _deps\ghidra-proj; the results are the lines starting "STR".
param([Parameter(Mandatory, ValueFromRemainingArguments)][string[]]$Text)
$T = Split-Path (Split-Path $PSScriptRoot)
$G = "$T\_deps\ghidra\ghidra_12.2_PUBLIC"
$env:JAVA_HOME = (Get-ChildItem "$T\_deps\jdk25" -Directory | Select-Object -First 1).FullName
# Same settings folders as import.ps1 (AppData is redirected when started from the Claude desktop app).
$env:APPDATA = "$T\_deps\ghidra-user\Roaming"
$env:LOCALAPPDATA = "$T\_deps\ghidra-user\Local"
& "$G\support\analyzeHeadless.bat" "$T\_deps\ghidra-proj" tsto -process libscorpio.so -noanalysis -readOnly `
  -scriptPath "$T\tools\ghidra" -postScript FindStringRefs.java @Text -log "$T\_deps\ghidra-strrefs.log" |
  Select-String "STR "
