# Findings: how DWM picks the GPU for a monitor

Static analysis of `dwmcore.dll` and `uDWM.dll` with public symbols, from one
Windows 11 machine (build 26200). Nothing below was tested at run time.

## Path from monitor to GPU

1. `uDWM.dll` enumerates outputs per DXGI adapter
   (`CDWMDXGIAdapter::EnumerateDWMOutputs`), so each display object carries the
   LUID of the adapter that owns the output.
2. `CDesktopManager::CreateMonitorRenderTargets` sends that LUID and the output
   number when it creates the monitor's render target.
3. `dwmcore.dll`, `CLegacyRenderTarget::ProcessCreate`, stores the LUID at
   offset `0x8158` and the output number at `0x8150`.
4. `CLegacyRenderTarget::EnsureSwapChain` calls
   `CDeviceManager::GetDevice(luid)` and then
   `CD3DDevice::CreateLegacySwapChain(output, ...)` on that device.

So the device that composes and the adapter that scans out are the same by
construction. There is no separate "render adapter" setting to override.

## Other points

- `CDeviceManager::CreateNewDevice` creates one D3D device per adapter LUID.
- `CDisplayManager::GetPrimaryAdapter` is adapter 0 from DXGI; it feeds the
  default device.
- `CSecondaryCrossAdapterDirectBitmap` / `IndirectBitmap` exist. They are created
  by `CD3DDevice::CreateSecondaryD2DBitmap` to bring a bitmap owned by another
  adapter into the composing device. They do not present to another adapter.

## Verdict

- **Swapping the LUID is not enough (expected, untested).** It would pair an AMD
  device with an output owned by NVIDIA, which DXGI is unlikely to accept for a
  swap chain.
- **What would be needed:** compose into an off-screen target on the integrated
  GPU, then copy every frame into a swap chain on the discrete GPU. That means a
  second presentation path inside `dwm.exe`, and `dwm.exe` still holds a device
  and scan-out buffers on the discrete GPU.
- **Gain:** under 326 MB, the resident VRAM `dwm.exe` held on the test machine
  at one moment. Task Manager's "dedicated" figure (2,624 MB) is mostly not
  resident.
- **Recommendation: no-go.** Wiring the monitor to a port driven by the
  integrated GPU gets the same result without code.

## Open questions

- Does `CreateLegacySwapChain` fail for a cross-adapter output, or does Windows
  redirect it?
- The DirectDisplay path (`CDDisplayManager`) was not studied.

## Run-time test: virtual display on the iGPU, mirrored to the monitor

A route that does not touch `dwm.exe`: make a virtual monitor rendered by the
integrated GPU (Virtual Display Driver 11.30.4.434, `<gpu><friendlyname>`) the
primary display, move the windows there, and let `mirror/mirror.cpp` copy each
frame into a fullscreen swap chain on the discrete GPU.

Resident VRAM on the RTX 5060, one run, mostly static desktop, MB:

| State | dwm | mirror | whole GPU |
| --- | --- | --- | --- |
| Original setup | 356 | - | 1,057 |
| Virtual primary, mirror off | 425 | - | 1,051 |
| Virtual primary, mirror on | 485 | 41 | 1,092 |

**No saving.** `dwm.exe` keeps its memory on the discrete GPU while that GPU has a
monitor, and the mirror adds its own. `dwm` moved between 356 and 567 MB over the
session without any mirror, so single differences below about 100 MB are noise.

Not tested: a restart of `dwm.exe` with the virtual monitor already primary, and
whether the mirror window got independent flip.

## Feasibility of a patch that keeps dwm on the RTX 5060 but puts surfaces in RAM

D3D11, which `dwmcore.dll` composes with, has no way to ask for a render target in
system memory. D3D12 does (custom heap, `D3D12_MEMORY_POOL_L0`), so the only
user-mode route would be to create the surfaces in D3D12 and open them in D3D11.
`probe/matrix.cpp` tries this in its own process (2560x1440 FP16):

| Placement | Shared | D3D12 create | D3D11 open |
| --- | --- | --- | --- |
| VRAM | yes | ok | ok |
| system memory | no | ok | - |
| system memory | yes | ok | `0x80070057` |

Same result with and without `ALLOW_SIMULTANEOUS_ACCESS`.

**No-go.** D3D11 on this driver refuses system-memory render targets, so there is
nothing a patch inside `dwm.exe` could redirect them to. `dwm.exe` was not patched.
`probe/probe.cpp` is the longer version of the test; it stops at the same call.
