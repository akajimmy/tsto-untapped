# launcher.ps1 [-List] [-Set PROFILE] [-Test] -- choose which server Tapped Out plays on (2026-12-01).
# Opened only to switch: it sets the current server profile (profiles\current.txt), which play.cmd then plays every
# time. "Use and play" also starts the game. -List prints the profiles, -Set changes the current one without a
# window, -Test builds the window and closes it at once (a check that it loads).
param([switch]$List, [string]$Set = "", [switch]$Test)
$ErrorActionPreference = "Stop"
$T = Split-Path $PSScriptRoot -Parent
. "$T\profiles\profiles.ps1"

if ($List) {
    $cur = Get-CurrentServerProfileId
    Get-ServerProfiles | ForEach-Object {
        "{0} {1,-12} {2} -- {3}" -f $(if ($_.Id -eq $cur) { "*" } else { " " }), $_.Id, $_.Name, $_.Description
    }
    exit 0
}
if ($Set) { Set-CurrentServerProfileId $Set; "current server profile: $Set"; exit 0 }

Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
[System.Windows.Forms.Application]::EnableVisualStyles()

$profiles = @(Get-ServerProfiles)
$form = New-Object System.Windows.Forms.Form
$form.Text = "Tapped Out - choose server"
$form.ClientSize = New-Object System.Drawing.Size(460, 300)
$form.StartPosition = "CenterScreen"
$form.FormBorderStyle = "FixedDialog"
$form.MaximizeBox = $false
$form.Font = New-Object System.Drawing.Font("Segoe UI", 10)

$label = New-Object System.Windows.Forms.Label
$label.Text = "Server for the game (play.cmd always uses this one):"
$label.SetBounds(12, 10, 436, 22)
$form.Controls.Add($label)

$listBox = New-Object System.Windows.Forms.ListBox
$listBox.SetBounds(12, 36, 436, 110)
$listBox.Font = New-Object System.Drawing.Font("Segoe UI", 11)
$form.Controls.Add($listBox)

$desc = New-Object System.Windows.Forms.Label
$desc.SetBounds(12, 152, 436, 66)
$form.Controls.Add($desc)

$status = New-Object System.Windows.Forms.Label
$status.SetBounds(12, 220, 436, 22)
$status.ForeColor = [System.Drawing.Color]::DimGray
$form.Controls.Add($status)

function Update-List {
    $cur = Get-CurrentServerProfileId
    $listBox.Items.Clear()
    $sel = 0
    for ($i = 0; $i -lt $profiles.Count; $i++) {
        $mark = if ($profiles[$i].Id -eq $cur) { "  (current)" } else { "" }
        [void]$listBox.Items.Add($profiles[$i].Name + $mark)
        if ($profiles[$i].Id -eq $cur) { $sel = $i }
    }
    if ($profiles.Count) { $listBox.SelectedIndex = $sel }
    $status.Text = "Current: " + ($profiles | Where-Object { $_.Id -eq $cur } | Select-Object -First 1).Name
}
$listBox.Add_SelectedIndexChanged({
    if ($listBox.SelectedIndex -ge 0) {
        $p = $profiles[$listBox.SelectedIndex]
        $desc.Text = $p.Description + "`r`nServer: " + $p.Server
    }
})

$use = New-Object System.Windows.Forms.Button
$use.Text = "Use this server"
$use.SetBounds(12, 252, 140, 34)
$use.Add_Click({
    if ($listBox.SelectedIndex -lt 0) { return }
    Set-CurrentServerProfileId $profiles[$listBox.SelectedIndex].Id
    Update-List
})
$form.Controls.Add($use)

$play = New-Object System.Windows.Forms.Button
$play.Text = "Use and play"
$play.SetBounds(160, 252, 140, 34)
$play.Add_Click({
    if ($listBox.SelectedIndex -lt 0) { return }
    Set-CurrentServerProfileId $profiles[$listBox.SelectedIndex].Id
    Start-Process -FilePath "cmd.exe" -ArgumentList "/c", "`"$T\launcher\play.cmd`"" -WorkingDirectory $T
    $form.Close()
})
$form.Controls.Add($play)

$close = New-Object System.Windows.Forms.Button
$close.Text = "Close"
$close.SetBounds(348, 252, 100, 34)
$close.Add_Click({ $form.Close() })
$form.Controls.Add($close)
$form.CancelButton = $close

Update-List
if ($Test) { "window built: $($profiles.Count) profiles, current '$(Get-CurrentServerProfileId)'"; $form.Dispose(); exit 0 }
[void]$form.ShowDialog()
