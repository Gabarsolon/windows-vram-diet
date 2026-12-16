<#
.SYNOPSIS
  Restarts dwm.exe to release the VRAM it has built up, and shows before / after per GPU.
.DESCRIPTION
  Two numbers per GPU:
    used by the GPU  - real total from "GPU Adapter Memory" (what games compete with)
    dwm counter      - dwm's own "GPU Process Memory" number, the one Task Manager shows
  The dwm counter grows much faster than real use: it charges dwm for surfaces shared from
  other apps and keeps charging for swap chains dwm already destroyed (every HDR or
  display-mode change). A restart resets both; the real saving is the first number.
  Windows starts dwm.exe again by itself: the screen is black for 1-2 s, apps stay open.
  Best run before starting a game, not during one. Needs admin; asks for it if needed.
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\Reset-Dwm.ps1
#>
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    Start-Process powershell -Verb RunAs -ArgumentList "-NoProfile -ExecutionPolicy Bypass -NoExit -File `"$PSCommandPath`""
    return
}

# per GPU (LUID): real adapter use and dwm's counter, in bytes
function Get-Snapshot {
    $id = (Get-Process dwm -ErrorAction Stop | Select-Object -First 1).Id
    $c = (Get-Counter '\GPU Adapter Memory(*)\Dedicated Usage', '\GPU Process Memory(*)\Dedicated Usage').CounterSamples
    $snap = @{}
    foreach ($s in $c) {
        if ($s.InstanceName -notmatch '(luid_0x[0-9a-f]+_0x[0-9a-f]+)') { continue }
        $l = $Matches[1]
        if (-not $snap.ContainsKey($l)) { $snap[$l] = @{ Gpu = 0.0; Dwm = 0.0 } }
        if ($s.Path -match 'gpu adapter memory') { $snap[$l].Gpu += $s.CookedValue }
        elseif ($s.InstanceName -match "^pid_${id}_") { $snap[$l].Dwm += $s.CookedValue }
    }
    $snap
}

$before = Get-Snapshot
Write-Host 'Restarting dwm.exe (screen goes black for a moment)...'
Stop-Process -Name dwm -Force
$deadline = (Get-Date).AddSeconds(30)
do { Start-Sleep -Milliseconds 500 } until ((Get-Process dwm -ErrorAction SilentlyContinue) -or (Get-Date) -gt $deadline)
Start-Sleep -Seconds 10   # let it settle
$after = Get-Snapshot

foreach ($luid in ($before.Keys + $after.Keys | Sort-Object -Unique)) {
    $b = $before[$luid]; $a = $after[$luid]
    if (-not $b -or -not $a -or ($b.Gpu -lt 1MB -and $a.Gpu -lt 1MB)) { continue }
    Write-Host ("{0}: used by the GPU {1:N0} -> {2:N0} MB ({3:+#;-#;0} MB real) | dwm counter {4:N0} -> {5:N0} MB" -f
        $luid, ($b.Gpu / 1MB), ($a.Gpu / 1MB), (($a.Gpu - $b.Gpu) / 1MB), ($b.Dwm / 1MB), ($a.Dwm / 1MB))
}
Write-Host 'Done. tools\Show-Vram.ps1 shows which GPU each LUID is.'
