<#
.SYNOPSIS
  Makes Chrome always start with extra command-line flags (default: smaller GPU memory budget).
.DESCRIPTION
  Chrome on Windows has no flags file, so the flags go on every way Chrome is started:
    - every chrome.exe shortcut (Start menu, desktop, taskbar pins)
    - the link handler HKCU\Software\Classes\ChromeHTML\shell\open\command
      (a per-user copy that wins over the machine one; used when another app opens a link)
  Flags only count for the first chrome.exe that starts. Close Chrome fully (also from the
  tray if "continue running background apps" is on) and start it again.
  Shortcuts in ProgramData / Public need an elevated prompt; the script says which it skipped.
  A Chrome update can rewrite the machine shortcuts: run it again after one.
.EXAMPLE
  .\Set-ChromeFlags.ps1              # add the flags
  .\Set-ChromeFlags.ps1 -Remove      # take them off again
  .\Set-ChromeFlags.ps1 -Status      # show what each launcher has, and the running Chrome's flags
#>
param(
    # crash limit off: Chrome GPU Auto ends the GPU process to switch GPUs; after 3 "crashes"
    # Chrome would otherwise fall back to software drawing
    [string[]]$Flags = @('--force-gpu-mem-available-mb=256', '--force-gpu-mem-discardable-limit-mb=64', '--disable-gpu-process-crash-limit'),
    [switch]$Remove,
    [switch]$Status
)
$ErrorActionPreference = 'Stop'

# flag names without values, to replace an older value of the same flag
$names = $Flags | ForEach-Object { ($_ -split '=')[0] }

function Update-Args([string]$argLine) {
    $parts = @([regex]::Matches($argLine, '"[^"]*"|\S+') | ForEach-Object Value)
    # drop our flags (any value) wherever they are
    $parts = @($parts | Where-Object { $p = $_; -not ($names | Where-Object { $p -eq $_ -or $p -like "$_=*" }) })
    if (-not $Remove) {
        # flags go before --single-argument / %1 (everything after --single-argument is the URL)
        $i = [array]::IndexOf($parts, '--single-argument')
        if ($i -lt 0) { $parts = $parts + $Flags }
        else {
            $before = if ($i -gt 0) { @($parts[0..($i - 1)]) } else { @() }   # 0..-1 would count backwards
            $parts = $before + $Flags + @($parts[$i..($parts.Count - 1)])
        }
    }
    ($parts | Where-Object { $_ }) -join ' '
}

$shell = New-Object -ComObject WScript.Shell
$dirs = "$env:APPDATA\Microsoft\Internet Explorer\Quick Launch", "$env:APPDATA\Microsoft\Windows\Start Menu",
        "$env:ProgramData\Microsoft\Windows\Start Menu", "$env:USERPROFILE\Desktop", "$env:PUBLIC\Desktop"
if ($env:OneDrive) { $dirs += "$env:OneDrive\Desktop" }
$links = Get-ChildItem $dirs -Recurse -Force -Filter *.lnk -ErrorAction SilentlyContinue |   # -Force: "User Pinned" (taskbar) is hidden
    Where-Object { $shell.CreateShortcut($_.FullName).TargetPath -like '*\chrome.exe' }

foreach ($f in $links) {
    $l = $shell.CreateShortcut($f.FullName)
    if ($Status) { "{0}`n    {1}" -f $f.FullName, $l.Arguments; continue }
    $new = Update-Args $l.Arguments
    if ($new -eq $l.Arguments) { "same     $($f.FullName)"; continue }
    try { $l.Arguments = $new; $l.Save(); "updated  $($f.FullName)" }
    catch { "SKIPPED  $($f.FullName)  (needs an elevated prompt)" }
}

# link handler: per-user copy of the machine command
$hkcu = 'HKCU:\Software\Classes\ChromeHTML\shell\open\command'
$hklm = 'HKLM:\Software\Classes\ChromeHTML\shell\open\command'
$cur = (Get-ItemProperty $hkcu -ErrorAction SilentlyContinue).'(default)'
$base = if ($cur) { $cur } else { (Get-ItemProperty $hklm -ErrorAction SilentlyContinue).'(default)' }
if ($Status) {
    "ChromeHTML open command (HKCU): $(if ($cur) { $cur } else { '<none, machine one used>' })"
} elseif ($base) {
    $m = [regex]::Match($base, '^("[^"]+"|\S+)\s*(.*)$')
    $cmd = ($m.Groups[1].Value + ' ' + (Update-Args $m.Groups[2].Value)).Trim()
    if ($Remove -and $cur) {
        Remove-Item 'HKCU:\Software\Classes\ChromeHTML\shell' -Recurse   # back to the machine command
        "removed  $hkcu"
    } elseif (-not $Remove) {
        New-Item $hkcu -Force | Out-Null
        Set-ItemProperty $hkcu -Name '(default)' -Value $cmd
        "updated  $hkcu`n    $cmd"
    }
}

if ($Status) {
    $b = Get-CimInstance Win32_Process -Filter "Name='chrome.exe'" | Where-Object { $_.CommandLine -notmatch '--type=' } | Select-Object -First 1
    if ($b) {
        $on = $names | Where-Object { $b.CommandLine -match [regex]::Escape($_) }
        "Running Chrome has: $(if ($on) { $on -join ', ' } else { 'none of the flags (restart Chrome)' })"
    } else { 'Chrome is not running.' }
} else {
    'Restart Chrome fully for the flags to take effect.'
}
