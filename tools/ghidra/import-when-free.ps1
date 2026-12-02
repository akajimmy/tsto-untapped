# import-when-free.ps1 -- wait until no arc_boot.exe is running (Nick's game closed), then run import.ps1
# (2026-12-02). Status lines go to _deps\ghidra-import-status.log with times, so the wait and the run can be followed.
$T = Split-Path (Split-Path $PSScriptRoot)
$status = "$T\_deps\ghidra-import-status.log"
"waiting for the game to close  $(Get-Date -Format 'HH:mm:ss')" | Set-Content $status
while (Get-Process arc_boot -ErrorAction SilentlyContinue) { Start-Sleep 20 }
"game closed, import started  $(Get-Date -Format 'HH:mm:ss')" | Add-Content $status
& "$PSScriptRoot\import.ps1" *> "$T\_deps\ghidra-import-console.log"
"import finished  $(Get-Date -Format 'HH:mm:ss')" | Add-Content $status
