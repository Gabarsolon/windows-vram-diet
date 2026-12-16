<#
.SYNOPSIS
  Shows which processes use video memory, per GPU, as a sorted table with bars.
.DESCRIPTION
  Reads the Windows "GPU Process Memory" and "GPU Adapter Memory" performance counters
  (the same numbers Task Manager shows) and names each GPU through DXGI.
  Dedicated = VRAM on the card. Shared = system RAM the GPU maps.
  The GPU's line (from "GPU Adapter Memory") is the real total. Per-process numbers can add up
  to more: they also count surfaces shared from other apps, and dwm.exe's number keeps growing
  with charges for swap chains it already destroyed (each HDR or display-mode change).
.EXAMPLE
  .\Show-Vram.ps1                 # one snapshot
  .\Show-Vram.ps1 -Watch          # refresh every 2 s until Ctrl+C
  .\Show-Vram.ps1 -Watch -Interval 1 -Top 15 -Gpu NVIDIA
#>
param(
    [switch]$Watch,
    [double]$Interval = 2,
    [int]$Top = 25,
    [string]$Gpu = '',          # only GPUs whose name contains this text
    [double]$MinMB = 1,         # hide processes below this much dedicated memory
    [switch]$Shared,            # also list processes that only use shared memory
    [switch]$Ascii              # bars with # and . instead of block characters
)

if (-not ('VramTop.Dxgi' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
namespace VramTop {
  [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
  public struct AdapterDesc1 {
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Description;
    public uint VendorId, DeviceId, SubSysId, Revision;
    public UIntPtr DedicatedVideoMemory, DedicatedSystemMemory, SharedSystemMemory;
    public uint LuidLow; public int LuidHigh; public uint Flags;
  }
  [ComImport, Guid("29038f61-3839-4626-91fd-086879011a05"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
  interface IDXGIAdapter1 {
    void SetPrivateData(); void SetPrivateDataInterface(); void GetPrivateData(); void GetParent();
    void EnumOutputs(); void GetDesc(); void CheckInterfaceSupport();
    [PreserveSig] int GetDesc1(out AdapterDesc1 desc);
  }
  [ComImport, Guid("770aae78-f26f-4dba-a829-253c83d1b387"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
  interface IDXGIFactory1 {
    void SetPrivateData(); void SetPrivateDataInterface(); void GetPrivateData(); void GetParent();
    void EnumAdapters(); void MakeWindowAssociation(); void GetWindowAssociation(); void CreateSwapChain(); void CreateSoftwareAdapter();
    [PreserveSig] int EnumAdapters1(uint index, out IDXGIAdapter1 adapter);
  }
  public class Adapter { public string Name; public string Luid; public ulong Dedicated; public bool Software; }
  public static class Dxgi {
    [DllImport("dxgi.dll")] static extern int CreateDXGIFactory1(ref Guid riid, [MarshalAs(UnmanagedType.IUnknown)] out object f);
    public static List<Adapter> List() {
      var r = new List<Adapter>();
      Guid g = typeof(IDXGIFactory1).GUID; object o;
      if (CreateDXGIFactory1(ref g, out o) != 0) return r;
      var f = (IDXGIFactory1)o;
      for (uint i = 0; ; i++) {
        IDXGIAdapter1 a;
        if (f.EnumAdapters1(i, out a) != 0) break;
        AdapterDesc1 d;
        if (a.GetDesc1(out d) == 0)
          r.Add(new Adapter { Name = d.Description,
                              Luid = string.Format("luid_0x{0:x8}_0x{1:x8}", (uint)d.LuidHigh, d.LuidLow),
                              Dedicated = d.DedicatedVideoMemory.ToUInt64(), Software = (d.Flags & 2) != 0 });
        Marshal.ReleaseComObject(a);
      }
      Marshal.ReleaseComObject(f);
      return r;
    }
  }
}
'@
}

$esc = [char]27
$useColor = $Host.UI.SupportsVirtualTerminal -or $env:WT_SESSION
function C([string]$code, [string]$s) { if ($useColor) { "$esc[${code}m$s$esc[0m" } else { $s } }
function MB([double]$b) { [math]::Round($b / 1MB) }
function Fmt([double]$b) {
    if ($b -ge 1GB) { '{0,6:N2} GB' -f ($b / 1GB) } else { '{0,6:N0} MB' -f ($b / 1MB) }
}
function Bar([double]$part, [double]$whole, [int]$width = 24) {
    if ($whole -le 0) { return ' ' * $width }
    $n = [math]::Min($width, [math]::Round($width * $part / $whole))
    $col = if ($part / $whole -ge 0.25) { '91' } elseif ($part / $whole -ge 0.10) { '93' } else { '92' }
    $full, $empty = if ($Ascii) { '#', '.' } else { [string][char]0x2588, [string][char]0x2591 }
    (C $col ($full * $n)) + (C '90' ($empty * ($width - $n)))
}

$adapters = @{}
foreach ($a in [VramTop.Dxgi]::List()) {
    if ($a.Software -or $adapters.ContainsKey($a.Luid)) { continue }
    $adapters[$a.Luid] = $a
}

function Show-Once {
    $paths = '\GPU Process Memory(*)\Dedicated Usage', '\GPU Process Memory(*)\Shared Usage', '\GPU Adapter Memory(*)\Dedicated Usage'
    try { $samples = (Get-Counter -Counter $paths -ErrorAction Stop).CounterSamples }
    catch { $samples = (Get-Counter -Counter $paths -ErrorAction SilentlyContinue).CounterSamples }
    if (-not $samples) { Write-Host 'No GPU memory counters (needs Windows 10 1709+ and a WDDM 2 driver).'; return }

    $procs = @{}       # "luid|pid" -> @{Ded; Sh}
    $adapterUsed = @{} # luid -> dedicated bytes in use (all of it, kernel included)
    foreach ($s in $samples) {
        $inst = $s.InstanceName
        if ($s.Path -match '\\gpu adapter memory\(') {
            if ($inst -match '^(luid_0x[0-9a-f]+_0x[0-9a-f]+)') { $adapterUsed[$Matches[1]] += $s.CookedValue }
            continue
        }
        if ($inst -notmatch '^pid_(\d+)_(luid_0x[0-9a-f]+_0x[0-9a-f]+)') { continue }
        $key = "$($Matches[2])|$($Matches[1])"
        if (-not $procs.ContainsKey($key)) { $procs[$key] = @{ Ded = 0.0; Sh = 0.0 } }
        if ($s.Path -match 'dedicated usage$') { $procs[$key].Ded += $s.CookedValue } else { $procs[$key].Sh += $s.CookedValue }
    }

    $names = @{}
    Get-Process | ForEach-Object { $names[$_.Id] = $_.ProcessName }

    Write-Host ''
    Write-Host (C '1' ("VRAM by process  -  {0:HH:mm:ss}" -f (Get-Date)))
    $luids = @($adapterUsed.Keys) + @($procs.Keys | ForEach-Object { $_.Split('|')[0] }) | Sort-Object -Unique
    foreach ($luid in $luids) {
        $a = $adapters[$luid]
        $name = if ($a) { $a.Name } else { $luid }
        if ($Gpu -and $name -notlike "*$Gpu*") { continue }
        $total = if ($a) { [double]$a.Dedicated } else { 0 }
        $used = [double]$adapterUsed[$luid]

        $rows = foreach ($k in $procs.Keys) {
            $l, $procId = $k.Split('|')
            if ($l -ne $luid) { continue }
            $v = $procs[$k]
            if ($v.Ded / 1MB -lt $MinMB -and -not ($Shared -and $v.Sh / 1MB -ge $MinMB)) { continue }
            $pn = $names[[int]$procId]
            [pscustomobject]@{ Pid = [int]$procId; Name = $(if ($pn) { $pn } else { '<exited>' }); Ded = $v.Ded; Sh = $v.Sh }
        }
        $rows = @($rows | Sort-Object Ded, Sh -Descending)
        if (-not $a -and -not $rows -and $used -lt 1MB) { continue }   # idle helper adapter DXGI does not list
        $sumDed = ($rows | Measure-Object Ded -Sum).Sum

        Write-Host ''
        $head = if ($total -gt 0) { "{0}   {1} of {2} used ({3:P0})" -f $name, (Fmt $used).Trim(), (Fmt $total).Trim(), ($used / $total) }
                else { "{0}   {1} used" -f $name, (Fmt $used).Trim() }
        Write-Host (C '96;1' $head)
        if ($total -gt 0) { Write-Host ('  ' + (Bar $used $total 50)) }
        if (-not $rows) { Write-Host (C '90' '  (no process above the threshold)'); continue }

        Write-Host (C '90' ('  {0,-28} {1,7}  {2,9}  {3,-24}  {4,9}' -f 'Process', 'PID', 'Dedicated', '', 'Shared'))
        foreach ($r in $rows | Select-Object -First $Top) {
            $nm = if ($r.Name.Length -gt 28) { $r.Name.Substring(0, 27) + [char]0x2026 } else { $r.Name }
            Write-Host ('  {0,-28} {1,7}  {2}  {3}  {4}' -f $nm, $r.Pid, (Fmt $r.Ded), (Bar $r.Ded $(if ($total) { $total } else { $used })), (C '90' (Fmt $r.Sh)))
        }
        if ($rows.Count -gt $Top) { Write-Host (C '90' "  ... $($rows.Count - $Top) more") }
        $other = $used - $sumDed
        if ($other -gt 1MB) {
            Write-Host (C '90' ('  {0,-28} {1,7}  {2}' -f 'not owned by a process', '', (Fmt $other)))
        } elseif ($sumDed - $used -gt 32MB) {
            # Per-process counters also charge surfaces shared from other apps (dwm shows every
            # window it composes) and keep charging dwm for swap chains it already destroyed.
            Write-Host (C '93' ("  processes add up to {0} more than the GPU holds: per-process numbers count shared surfaces," -f (Fmt ($sumDed - $used)).Trim()))
            Write-Host (C '93' '  dwm most of all. The first line is the real total.')
        }
    }
}

if ($Watch) {
    try {
        [Console]::CursorVisible = $false
        while ($true) {
            $out = Show-Once 6>&1 | Out-String
            Clear-Host
            Write-Host $out -NoNewline
            Write-Host (C '90' "`nRefresh every $Interval s - Ctrl+C to stop")
            Start-Sleep -Milliseconds ([int]($Interval * 1000))
        }
    } finally { [Console]::CursorVisible = $true }
} else {
    Show-Once
}
