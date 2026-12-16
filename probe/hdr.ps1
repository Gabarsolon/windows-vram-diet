param([ValidateSet('get','on','off')][string]$Mode = 'get')
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Collections.Generic;
public static class Hdr {
  [StructLayout(LayoutKind.Sequential)] public struct LUID { public uint Low; public int High; }
  [StructLayout(LayoutKind.Sequential)] public struct PathSource { public LUID adapterId; public uint id, modeInfoIdx, statusFlags; }
  [StructLayout(LayoutKind.Sequential)] public struct PathTarget { public LUID adapterId; public uint id, modeInfoIdx, outputTechnology, rotation, scaling; public uint rrNum, rrDen; public uint scanLineOrdering; public int targetAvailable; public uint statusFlags; }
  [StructLayout(LayoutKind.Sequential)] public struct PathInfo { public PathSource src; public PathTarget tgt; public uint flags; }
  [StructLayout(LayoutKind.Sequential)] public struct ModeInfo { public uint infoType, id; public LUID adapterId; [MarshalAs(UnmanagedType.ByValArray, SizeConst = 48)] public byte[] data; }
  [StructLayout(LayoutKind.Sequential)] public struct Header { public uint type, size; public LUID adapterId; public uint id; }
  [StructLayout(LayoutKind.Sequential)] public struct ColorInfo { public Header h; public uint value, colorEncoding, bitsPerColorChannel; }
  [StructLayout(LayoutKind.Sequential)] public struct SetColor { public Header h; public uint value; }
  [DllImport("user32.dll")] static extern int GetDisplayConfigBufferSizes(uint f, out uint np, out uint nm);
  [DllImport("user32.dll")] static extern int QueryDisplayConfig(uint f, ref uint np, [Out] PathInfo[] p, ref uint nm, [Out] ModeInfo[] m, IntPtr t);
  [DllImport("user32.dll")] static extern int DisplayConfigGetDeviceInfo(ref ColorInfo i);
  [DllImport("user32.dll")] static extern int DisplayConfigSetDeviceInfo(ref SetColor i);
  public static List<string> Run(int set) {
    var r = new List<string>(); uint np, nm;
    GetDisplayConfigBufferSizes(2, out np, out nm);
    var p = new PathInfo[np]; var m = new ModeInfo[nm];
    QueryDisplayConfig(2, ref np, p, ref nm, m, IntPtr.Zero);
    for (int i = 0; i < np; i++) {
      var ci = new ColorInfo(); ci.h.type = 9; ci.h.size = (uint)Marshal.SizeOf(typeof(ColorInfo)); ci.h.adapterId = p[i].tgt.adapterId; ci.h.id = p[i].tgt.id;
      int e = DisplayConfigGetDeviceInfo(ref ci);
      bool sup = (ci.value & 1) != 0, on = (ci.value & 2) != 0;
      string s = string.Format("target {0:x}/{1}: supported={2} hdr={3} bpc={4} err={5}", ci.h.adapterId.Low, ci.h.id, sup, on, ci.bitsPerColorChannel, e);
      if (set >= 0 && sup) {
        var sc = new SetColor(); sc.h.type = 10; sc.h.size = (uint)Marshal.SizeOf(typeof(SetColor)); sc.h.adapterId = ci.h.adapterId; sc.h.id = ci.h.id; sc.value = (uint)set;
        s += " -> set " + set + " err=" + DisplayConfigSetDeviceInfo(ref sc);
      }
      r.Add(s);
    }
    return r;
  }
}
'@
[Hdr]::Run($(switch ($Mode) { 'get' { -1 } 'on' { 1 } 'off' { 0 } }))
