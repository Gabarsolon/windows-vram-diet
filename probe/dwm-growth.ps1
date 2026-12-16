<#
  Feedback loop for dwm.exe VRAM growth: measures dwm's dedicated memory on the NVIDIA GPU,
  runs a trigger, waits for dwm to settle, measures again. RED when dwm kept more than
  -Threshold MB after the trigger.
    dwm-growth.ps1 -Trigger pressure -Count 3     # VRAM pressure (probe\out\pressure.exe), invisible
    dwm-growth.ps1 -Trigger windows -Count 20     # open/close a test window
    dwm-growth.ps1 -Trigger hdr -Count 1          # HDR off/on (screen flickers)
    dwm-growth.ps1 -Trigger none                  # idle baseline (noise)
#>
param(
    [ValidateSet('pressure', 'windows', 'flip', 'explorer', 'hdr', 'resize', 'chrome', 'none')][string]$Trigger = 'pressure',
    [int]$Count = 3,
    [int]$Settle = 15,
    [double]$Threshold = 20,
    [ValidateSet('igpu', 'dgpu')][string]$ChromeGpu = 'igpu',   # for -Trigger chrome
    [int]$Seconds = 30                                          # for -Trigger chrome: how long the page runs
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

function Get-NvLuid {
    # NVIDIA adapter = the one with the most dedicated memory in the adapter counters
    $s = (Get-Counter '\GPU Adapter Memory(*)\Dedicated Usage').CounterSamples
    $luids = $s | ForEach-Object { if ($_.InstanceName -match '(luid_0x[0-9a-f]+_0x[0-9a-f]+)') { $Matches[1] } } | Sort-Object -Unique
    $best = $null; $max = -1
    foreach ($l in $luids) { $v = ($s | Where-Object InstanceName -like "$l*" | Measure-Object CookedValue -Sum).Sum; if ($v -gt $max) { $max = $v; $best = $l } }
    $best
}
$nv = Get-NvLuid
function Get-DwmMB {
    $vals = foreach ($i in 1..3) {
        $id = (Get-Process dwm).Id
        $c = (Get-Counter '\GPU Process Memory(*)\Dedicated Usage').CounterSamples | Where-Object InstanceName -like "pid_${id}_$nv*"
        ($c | Measure-Object CookedValue -Sum).Sum / 1MB
        Start-Sleep -Milliseconds 700
    }
    ($vals | Measure-Object -Average).Average
}

$before = Get-DwmMB
$pidBefore = (Get-Process dwm).Id
switch ($Trigger) {
    'pressure' { & "$root\out\pressure.exe" $Count 3000 110 }
    'hdr'      { foreach ($i in 1..$Count) { pwsh -NoProfile -File "$root\hdr.ps1" off | Out-Null; Start-Sleep 4; pwsh -NoProfile -File "$root\hdr.ps1" on | Out-Null; Start-Sleep 4 } }
    'windows'  { & "$root\out\winchurn.exe" $Count }
    'resize'   { & "$root\out\winchurn.exe" $Count resize }
    'flip'     { & "$root\out\winchurn.exe" $Count flip }
    'chrome'   {
        # A separate Chrome (throwaway profile) on the chosen GPU shows probe\anim.html, then closes.
        # The real Chrome must be closed: the GPU preference is per chrome.exe path.
        $exe = 'C:\Program Files\Google\Chrome\Application\chrome.exe'
        if (Get-Process chrome -ErrorAction SilentlyContinue) { Write-Host 'Close Chrome first.'; exit 2 }
        $key = 'HKCU:\Software\Microsoft\DirectX\UserGpuPreferences'
        $oldPref = (Get-ItemProperty $key -ErrorAction SilentlyContinue).$exe
        Set-ItemProperty $key -Name $exe -Value $(if ($ChromeGpu -eq 'igpu') { 'GpuPreference=1;' } else { 'GpuPreference=2;' })
        $prof = Join-Path $env:TEMP 'dwm-growth-chrome'
        try {
            foreach ($i in 1..$Count) {
                $p = Start-Process $exe -PassThru -ArgumentList "--user-data-dir=`"$prof`"", '--no-first-run', '--no-default-browser-check',
                    '--window-size=1500,900', '--new-window', "file:///$($root -replace '\\','/')/anim.html"
                Start-Sleep $Seconds
                $during = Get-DwmMB
                Write-Host ("  run {0}: dwm while Chrome ({1}) runs: {2:N0} MB" -f $i, $ChromeGpu, $during)
                Get-CimInstance Win32_Process -Filter "Name='chrome.exe'" | Where-Object { $_.CommandLine -like "*dwm-growth-chrome*" } |
                    ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
                Start-Sleep 3
            }
        } finally {
            if ($oldPref) { Set-ItemProperty $key -Name $exe -Value $oldPref }
        }
    }
    'explorer' { foreach ($i in 1..$Count) { Stop-Process -Name explorer -Force; $t0 = (Get-Date).AddSeconds(20); do { Start-Sleep 1 } until ((Get-Process explorer -EA SilentlyContinue) -or (Get-Date) -gt $t0); Start-Sleep 8 } }
    'none'     { }
}
Start-Sleep $Settle
$after = Get-DwmMB
if ((Get-Process dwm).Id -ne $pidBefore) { Write-Host 'dwm restarted during the run: result invalid'; exit 2 }
$delta = $after - $before
$verdict = if ($delta -gt $Threshold) { 'RED' } else { 'green' }
Write-Host ("{0} x{1}: dwm {2:N0} -> {3:N0} MB ({4:+0;-0} MB) {5}" -f $Trigger, $Count, $before, $after, $delta, $verdict)
if ($verdict -eq 'RED') { exit 1 } else { exit 0 }


