<#
.SYNOPSIS
  Restarts dwm.exe to release the VRAM it has built up, and shows before / after per GPU.
.DESCRIPTION
  dwm.exe keeps memory after display-mode changes (HDR on/off, resolution, monitors) and
  after the driver evicts its surfaces under VRAM pressure (games). Only a restart gives it
  back. Windows starts dwm.exe again by itself: the screen is black for 1-2 s, apps stay open.
  Best run before starting a game, not during one. Needs admin; asks for it if needed.
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\Reset-Dwm.ps1
#>
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    Start-Process powershell -Verb RunAs -ArgumentList "-NoProfile -ExecutionPolicy Bypass -NoExit -File `"$PSCommandPath`""
    return
}

function Get-DwmVram {
    $id = (Get-Process dwm -ErrorAction Stop | Select-Object -First 1).Id
    $samples = (Get-Counter '\GPU Process Memory(*)\Dedicated Usage').CounterSamples | Where-Object InstanceName -match "^pid_${id}_"
    $byGpu = @{}
    foreach ($s in $samples) {
        if ($s.InstanceName -match '(luid_0x[0-9a-f]+_0x[0-9a-f]+)') { $byGpu[$Matches[1]] += $s.CookedValue }
    }
    $byGpu
}

$before = Get-DwmVram
Write-Host 'Restarting dwm.exe (screen goes black for a moment)...'
Stop-Process -Name dwm -Force
$deadline = (Get-Date).AddSeconds(30)
do { Start-Sleep -Milliseconds 500 } until ((Get-Process dwm -ErrorAction SilentlyContinue) -or (Get-Date) -gt $deadline)
Start-Sleep -Seconds 8   # let it settle
$after = Get-DwmVram

foreach ($luid in ($before.Keys + $after.Keys | Sort-Object -Unique)) {
    $b = [math]::Round($before[$luid] / 1MB); $a = [math]::Round($after[$luid] / 1MB)
    if ($b -eq 0 -and $a -eq 0) { continue }
    Write-Host ("{0}: {1} MB -> {2} MB ({3:+#;-#;0} MB)" -f $luid, $b, $a, ($a - $b))
}
Write-Host 'Done. tools\Show-Vram.ps1 shows which GPU each LUID is.'
