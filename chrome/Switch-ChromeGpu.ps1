<#
    Switch Chrome between the integrated GPU and the RTX 5060.

    Chrome's browser process picks its GPU adapter at startup and hands it to the
    GPU child process, so the only way to actually move Chrome's rendering is to
    restart the browser. Restarting just the GPU child does NOT move it (tested:
    it respawns on the same adapter) and counts as a GPU crash. So this script
    sets the per-app preference and, with -Apply, restarts Chrome. Chrome's
    session restore reopens the tabs; unsaved in-page state (scroll, forms, video
    position) is lost.

    Usage:
        .\Switch-ChromeGpu.ps1 igpu          # set preference to AMD Radeon 610M
        .\Switch-ChromeGpu.ps1 dgpu          # set preference to RTX 5060 (VSR/HDR)
        .\Switch-ChromeGpu.ps1 igpu -Apply   # set it and restart Chrome to apply now
        .\Switch-ChromeGpu.ps1 status        # show preference and where the GPU process runs

    GpuPreference: 1 = power-saving GPU (iGPU), 2 = high-performance GPU (dGPU).
#>
param(
    [Parameter(Mandatory)]
    [ValidateSet('igpu', 'dgpu', 'status')]
    [string]$Target,
    [switch]$Apply
)

$ErrorActionPreference = 'Stop'
$exe = 'C:\Program Files\Google\Chrome\Application\chrome.exe'
$key = 'HKCU:\Software\Microsoft\DirectX\UserGpuPreferences'

function Get-Preference {
    if (Test-Path $key) {
        $v = (Get-ItemProperty $key).$exe
        if ($v -match 'GpuPreference=(\d)') { return [int]$Matches[1] }
    }
    return 0
}

# Where each Chrome GPU process runs, from its dedicated VRAM on the NVIDIA adapter.
function Show-Status {
    $pref = Get-Preference
    $name = switch ($pref) { 1 { 'iGPU (power saving)' } 2 { 'dGPU (high performance)' } default { 'not set' } }
    Write-Host "Preference for chrome.exe: GpuPreference=$pref  -> $name"

    $gpu = @(Get-CimInstance Win32_Process -Filter "Name='chrome.exe'" |
            Where-Object { $_.CommandLine -match '--type=gpu-process' })
    if (-not $gpu) { Write-Host 'No Chrome GPU process running.'; return }
    $samples = Get-Counter '\GPU Process Memory(*)\Dedicated Usage' -ErrorAction SilentlyContinue |
        Select-Object -ExpandProperty CounterSamples
    foreach ($p in $gpu) {
        $mb = [int]((($samples | Where-Object InstanceName -match "pid_$($p.ProcessId)_" |
                    Measure-Object CookedValue -Sum).Sum) / 1MB)
        $where = if ($mb -gt 5) { "RTX 5060 ($mb MB dedicated VRAM)" } else { 'iGPU (no dedicated VRAM)' }
        Write-Host "GPU process pid $($p.ProcessId): $where"
    }
}

function Set-Pref([int]$value, [string]$label) {
    if (-not (Test-Path $key)) { New-Item $key -Force | Out-Null }
    New-ItemProperty $key -Name $exe -Value "GpuPreference=$value;" -PropertyType String -Force | Out-Null
    Write-Host "Set chrome.exe -> GpuPreference=$value ($label)."
    if (-not $Apply) {
        Write-Host 'Not applied yet. Restart Chrome, or re-run with -Apply, to move the GPU.'
        return
    }
    $chrome = @(Get-Process chrome -ErrorAction SilentlyContinue)
    if (-not $chrome) { Write-Host 'Chrome not running; preference applies next launch.'; return }
    Write-Host 'Restarting Chrome (session restore reopens tabs)...'
    # Graceful close so Chrome records the session for restore, then relaunch.
    $chrome | ForEach-Object { $_.CloseMainWindow() | Out-Null }
    Start-Sleep -Seconds 2
    @(Get-Process chrome -ErrorAction SilentlyContinue) | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Seconds 1
    # Relaunch through the taskbar shortcut so the flags Set-ChromeFlags.ps1 put on it apply.
    $lnk = "$env:APPDATA\Microsoft\Internet Explorer\Quick Launch\Google Chrome.lnk"
    if (Test-Path $lnk) { Start-Process $lnk } else { Start-Process $exe }
    Start-Sleep -Seconds 4
    Show-Status
}

switch ($Target) {
    'igpu'   { Set-Pref 1 'iGPU, power saving' }
    'dgpu'   { Set-Pref 2 'dGPU, high performance' }
    'status' { Show-Status }
}
