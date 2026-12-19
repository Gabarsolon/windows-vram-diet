# Chrome GPU Auto installer: registers the native host for Chrome (HKCU, no admin) and adds
# --disable-gpu-process-crash-limit to Chrome's shortcuts. Works in Windows PowerShell 5.1 and 7.
#   powershell -ExecutionPolicy Bypass -File install.ps1              install / update
#   powershell -ExecutionPolicy Bypass -File install.ps1 -Uninstall   unregister, Chrome back on the dGPU
#   install.ps1 -Rebuild    (source checkout) rebuild the host with Visual Studio first
# Run it again if you move this folder.
param([switch]$Uninstall, [switch]$Rebuild)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$hostName = 'com.gabarsolon.chrome_gpu_auto'
$regKey = "HKCU:\Software\Google\Chrome\NativeMessagingHosts\$hostName"
$chrome = 'C:\Program Files\Google\Chrome\Application\chrome.exe'
$flagsScript = @("$root\Set-ChromeFlags.ps1", "$root\..\Set-ChromeFlags.ps1") | Where-Object { Test-Path $_ } | Select-Object -First 1
$crashFlag = '--disable-gpu-process-crash-limit'

if ($Uninstall) {
    Remove-Item $regKey -ErrorAction SilentlyContinue
    $prefKey = 'HKCU:\Software\Microsoft\DirectX\UserGpuPreferences'
    if (Test-Path $prefKey) { Set-ItemProperty $prefKey -Name $chrome -Value 'GpuPreference=2;' }
    if ($flagsScript) { & $flagsScript -Flags $crashFlag -Remove | Out-Null }
    'Host unregistered, Chrome set back to the dGPU (applies at the next Chrome start).'
    'Remove the extension in chrome://extensions.'
    return
}

# Files from a downloaded zip carry the "from the internet" mark.
Get-ChildItem $root -Recurse -File | Unblock-File -ErrorAction SilentlyContinue

# 1. native host: prebuilt in a release, built from host.cpp in a source checkout
$exe = @("$root\host\chrome-gpu-auto-host.exe", "$root\host\out\chrome-gpu-auto-host.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if ($Rebuild -or -not $exe) {
    $out = Join-Path $root 'host\out'
    New-Item -ItemType Directory -Force $out | Out-Null
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw 'No prebuilt host and no Visual Studio to build it. Use the release zip.' }
    $vs = & $vswhere -latest -products * -property installationPath
    $env:PATH += ";$(Split-Path $vswhere)"
    Push-Location $out
    try {
        cmd /c "`"$vs\VC\Auxiliary\Build\vcvarsall.bat`" x64 >nul && cl /nologo /W3 /O2 /MT /EHsc /std:c++17 `"$root\host\host.cpp`" /Fe:chrome-gpu-auto-host.exe /link advapi32.lib dxgi.lib pdh.lib >nul"
        if ($LASTEXITCODE) { throw 'host build failed' }
    } finally { Pop-Location }
    $exe = Join-Path $out 'chrome-gpu-auto-host.exe'
}

# 2. extension ID from the public key in manifest.json (fixed, so it is the same everywhere)
$manifest = Get-Content "$root\extension\manifest.json" -Raw | ConvertFrom-Json
$hash = [Security.Cryptography.SHA256]::Create().ComputeHash([Convert]::FromBase64String($manifest.key))
$id = -join ($hash[0..15] | ForEach-Object { [char](97 + ($_ -shr 4)); [char](97 + ($_ -band 15)) })

# 3. host manifest (UTF-8 without BOM) + registration
$hostJson = Join-Path (Split-Path $exe) "$hostName.json"
$json = [ordered]@{
    name            = $hostName
    description     = 'Chrome GPU Auto switcher'
    path            = $exe
    type            = 'stdio'
    allowed_origins = @("chrome-extension://$id/")
} | ConvertTo-Json
[IO.File]::WriteAllText($hostJson, $json, (New-Object Text.UTF8Encoding $false))
New-Item $regKey -Force | Out-Null
Set-ItemProperty $regKey -Name '(default)' -Value $hostJson

# 4. each switch counts as a GPU crash for Chrome; after 3 it would fall back to software drawing
if ($flagsScript) { & $flagsScript -Flags $crashFlag | Out-Null; "Added $crashFlag to Chrome's shortcuts." }
else { "Set-ChromeFlags.ps1 not found: add $crashFlag to Chrome's shortcut yourself." }

"Host registered. Extension ID: $id"
''
'Next:'
"  1. chrome://extensions > Developer mode > Load unpacked > $(Join-Path $root 'extension')"
'  2. Close Chrome fully and start it again from its shortcut.'
