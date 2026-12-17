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

~~No-go~~ **Corrected by the audit below:** plain D3D11 refuses them, but D3D11On12
accepts them. `probe/probe.cpp` is the longer version of the plain test.

## Audit (2026-12-16, `probe/audit.cpp`)

### Render targets in system memory, 16 x 2560x1440 FP16, RTX 5060 Laptop

| Route | Where the memory went | One full-screen copy | Pixels |
| --- | --- | --- | --- |
| Plain D3D11 | +480 MB VRAM | 0.08 ms | correct |
| D3D12 shared, VRAM, opened in D3D11 | VRAM | 0.07 ms | correct |
| D3D12 shared, system memory, opened in D3D11 | D3D11 open `0x80070057` | - | - |
| D3D12 cross-adapter row-major | create `0x80070057` (`CrossAdapterRowMajorTextureSupported=0`) | - | - |
| **D3D11On12, system-memory D3D12 targets wrapped** | **+483 MB RAM, +1 MB VRAM** | **1.33 ms** | correct |

So D3D11 code *can* draw into system memory on this GPU, through D3D11On12,
at about 17x the cost of VRAM.

A `dwm.exe` patch on that route would have to create DWM's device with
`D3D11On12CreateDevice` and its textures as wrapped D3D12 resources. Unknowns,
each a likely blocker: DWM's private DXGI interfaces (`IDXGISwapChainDWM1`,
`IDXGIOutputDWM`) on a D3D11On12 device; surfaces opened from other processes;
video processing and overlays. Swap chains and scan-out buffers stay in VRAM, so
the most it could free is DWM's own textures (under ~400 MB). Composition at
180 Hz leaves 5.5 ms a frame, and several 1.33 ms passes would eat most of it.

### Does Windows push dwm out of VRAM under pressure?

A background process allocated 7,680 MB of render targets and kept using them.

| | dwm VRAM | Card total |
| --- | --- | --- |
| Before | 398 MB | 916 MB |
| Pressure, 5 s | 324 MB | 7,340 MB |
| Pressure, 17 s | 381 MB | 7,349 MB |
| After | 367 MB | 944 MB |

The test process's budget was 7,131 MB, and Windows demoted the test process,
not dwm. So dwm stays resident and does reduce what other programs get. Not
tested: a foreground fullscreen game, which gets higher priority than this test.

### Corrections to earlier claims

- "D3D11 can't use system-memory render targets": wrong, D3D11On12 can.
- "Windows pushes idle dwm memory to RAM when a game needs it": not supported;
  dwm lost at most ~75 MB under pressure.
- Chrome set to the iGPU still opened a context on the RTX 5060 (seen in
  `nvidia-smi`); the user has since moved Chrome back to the RTX 5060 for VSR.
- Adapter LUIDs change across reboots; `mirror/measure.ps1` reads them fresh.

## Injection prototype blocked by dwm.exe's signature mitigation (2026-12-16)

Built `inject/hook.cpp` (IAT-hooks `dwmcore.dll`'s `D3D11CreateDevice`, swaps in a
D3D11On12 device, redirects render-target textures to a D3D12 L0 heap) and
`inject/inject.cpp` (SeDebugPrivilege + `CreateRemoteThread`/`LoadLibraryA`).

Injecting into `dwm.exe` (pid in session 1, openable with full access, **not** a
protected process): `LoadLibraryA` returned `NULL`, `DllMain` never ran, no log.

Cause: `dwm.exe` runs with the **MicrosoftSignedOnly** image-load mitigation
(`ProcessSignaturePolicy`). All 102 modules loaded in it are Microsoft-signed; an
unsigned DLL is refused by the loader. A user Authenticode certificate does not
satisfy this policy (only Microsoft/WHQL/Store signatures do), so the DLL cannot
be signed to get in. This is why `dwm_eotf_rs` edits `dwmcore.dll` bytes with
`WriteProcessMemory` from outside and never injects code.

**Verdict: no-go, and not pursued further.** The D3D11On12 device swap needs new
code executing inside `dwm.exe`; external byte-patching cannot add it. The only
remaining route is raw-shellcode injection to defeat the signature mitigation on a
core OS process, which is an operating-system-protection bypass and was not built.

The audit's positive result still holds for any process the user controls: a
custom compositor or a game's own renderer can place D3D11 render targets in
system memory via D3D11On12 (about 17x the copy cost of VRAM).

## Why dwm.exe "grows" over time (2026-12-16)

Setup: one 2560x1440 HDR monitor on the RTX 5060 Laptop GPU, driver 621.47. Loop:
`probe/dwm-growth.ps1 -Trigger <name>` (measures dwm before / trigger / 15 s settle / after,
RED above +20 MB). Allocation snapshots: `probe/dwm-allocs.ps1` (wpr GPU trace, DxgKrnl
event 35 = allocation with creator PID, 38 = a process's reference) and
`probe/dwm-allocs-diff.py`.

**Most of the growth is in the per-process counter, not in VRAM.** `GPU Process Memory\Dedicated
Usage` for dwm.exe (Task Manager's number) and the real figures (`GPU Adapter Memory\Dedicated
Usage`, `nvidia-smi`) part ways:

| Trigger | dwm counter | Adapter total / nvidia-smi |
|---|---|---|
| HDR off + on, x2 | +285 MB | +14 MB / +14 MiB |
| dwm restart (after ~40 min of tests) | 1305 -> 318 MB | 544 -> 410 MB / 535 -> 401 MiB |

- Across one HDR switch dwm's own allocation list does not grow: it frees its 3 full-screen
  FP16 swap-chain buffers (90 MB) and creates 3 new ones (892 allocations, 347 MB before and
  after), yet the counter rises ~135 MB. The counter keeps charging dwm for destroyed swap
  chains.
- The counter also charges dwm for allocations it opened from other processes (event 38
  references: ~360 MB, mostly Windows Terminal's software-rendered frames). At one point dwm's
  counter (884 MB) exceeded the whole adapter's usage (529 MB).
- A D3D12 app's `QueryVideoMemoryInfo` budget stayed at 7131 MB throughout: not a usage signal.

**No growth** (counter and real): 20 plain windows opened/closed, 30 resizes, 20 flip-model
windows (dGPU and iGPU), explorer restart, Chrome (throwaway profile, animated page) on either
GPU (+21 MB while open, 0 after), and filling VRAM past the budget so the driver evicts dwm
(-45 MB). The NVIDIA forum's "leak on every eviction" did not reproduce here.

**Real build-up** was 134 MiB over ~40 minutes of tests, about 7 MB per HDR switch; what makes
the rest of it during normal use is not isolated. A restart (`tools/Reset-Dwm.ps1`) returns it.

Open: a long-run logger of the adapter total next to what is on screen, to find the real
build-up's triggers in everyday use.

## Can DWM's surfaces be moved to RAM, or shrunk? (2026-12-16, dwmcore.dll/uDWM.dll decompile)

Static analysis with `scripts/segstudy.py` (pyghidra + public PDBs). Three routes, all
dead-end for "dwm on the dGPU but its VRAM in system RAM":

**1. Relocate via a DWM patch - no.**
- dwmcore imports no low-level allocation API: no `D3DKMTCreateAllocation`,
  `CreateCommittedResource`, `CreateHeap`, or `SetResidencyPriority`. The only allocation-ish
  import is `DCompositionCreateSurfaceHandle` (from `CD3DDevice::CreateCompositionSwapChain`).
  So DWM never sets an allocation's memory segment; it creates surfaces through D3D11 and the
  driver places them.
- `CD3DDevice::CreateTexture(DWM_TEXTURE2D_DESC&, ...)` passes the desc straight to the D3D11
  device (vtable). The composition render targets are built with `Usage=DEFAULT`,
  `BindFlags=0x28` (`RENDER_TARGET|SHADER_RESOURCE`), `CPUAccess=0` (seen in
  `CreateDeviceTextureTarget`, `CreateScratchRenderTargetBitmap`). A DEFAULT render target the
  GPU writes every frame and scans out must live in local VRAM on a discrete GPU - driver and
  hardware rule, no desc field changes it.
- `CD3DVidMemOnlyTexture` just wraps an `ID3D11Texture2D` created the normal way; it is not a
  switch. The `CSystemMemoryBitmap` family (`HrInit` -> `HrMalloc`) are plain CPU heap buffers
  for cross-adapter copies and caching - already in RAM, not render targets, not the VRAM
  users.
- Forcing the render targets to STAGING/sysmem would stop DWM rendering into them (breaks
  compositing) or require patching the NVIDIA UMD's placement policy (global, breaks games,
  per-driver-version). Not done.

**2. Software (WARP) rendering for DWM, like Windows Terminal - no.**
- No `WARP` / `Basic Render` / software-adapter string in dwmcore, uDWM or dwm.exe; no
  software-render registry knob under `HKLM\SOFTWARE\Microsoft\Windows\Dwm`.
- DWM binds its render device to the monitor's scan-out adapter. The only way to make it use
  WARP is to force the Microsoft Basic Render Driver for the whole display, which composites
  the entire desktop on the CPU (unusable at 1440p/165) and removes GPU acceleration for games
  on that display too. Terminal can pick WARP for its own small surface because DWM still
  composites on the GPU; DWM is the compositor, so it has no cheap path to do the same.

**3. Shrink the caches via a byte-patch - not worthwhile.**
- No single "max VRAM cache bytes" immediate. DWM's VRAM is the framebuffer (3x 2560x1440
  FP16, fixed), one device bitmap per live visual (`CD2DBitmapCache`, lifetime-managed per
  window), and short-lived retained surfaces.
- The caps that exist govern CPU heap pools: `CObjectCache::Free` keeps a free list up to
  `*(uint*)this` entries then `HeapFree`s (system RAM, not VRAM); `CObjectCache::Alloc` pops
  the free list or `HeapAlloc`s.
- Shrinking the per-visual bitmap cache would make DWM re-render windows every frame: heavy
  stutter and more GPU time, for little VRAM. Net negative.

**Conclusion:** no software patch moves DWM's VRAM to system RAM or meaningfully shrinks it
without hurting the desktop or games. Working levers stay: restart DWM before a game
(`tools/Reset-Dwm.ps1`, ~130 MB real), keep apps on the iGPU, drive the monitor from an
iGPU-wired port (real relocation, at the Optimus gaming cost), and close Chrome before gaming.

## DWM config-knob dig: no setting moves the main composition to RAM (2026-12-17)

Hunted every registry value and feature flag DWM reads (`scripts/strrefs.py`,
`scripts/symxref.py` over dwmcore.dll/uDWM.dll/dwm.exe, public PDBs). Knobs found and what
they actually do:

| Registry value (key) | Field / effect | Moves main VRAM? |
|---|---|---|
| `ForceUDwmSoftwareDevice` (HKLM\SOFTWARE\Microsoft\Windows\Dwm, DWORD) | `uDWM!CGraphicsDeviceManager` builds its driver-type list `[WARP(5), HARDWARE(1)]`; nonzero drops HARDWARE so `InitializeGraphicsDeviceType` creates a `D3D_DRIVER_TYPE_WARP` device. Forces **uDWM's** device to software (CPU, system memory). | No - tested: nvidia-smi 549 -> 500 -> 512 MiB (noise). It is uDWM's device only; the main compositor is `dwmcore`, which stays on the hardware GPU. |
| `DisableLockingMemory` (DWORD) | `dwm.exe!CSettingsManager::RefreshPreferencesAndPolicies` sets preference bit 0x40, grouped with `UseDPIScaling`/`DisallowAnimations`. VirtualLock-style anti-paging of session memory. | No - not a VRAM control. |
| `SystemMemoryLockingThreshold` | string present in dwm.exe, **0 references**. | No - unused. |
| `ForceNonPrimaryDisplayAdapter` (HKLM\...\Dwm\Scene, gated by `DWMSceneSwitches`) | sets `CCommonRegistryData::m_fSceneForceNonPrimaryDisplayAdapter`; consumed only by `CSceneResourceManager::EnsureSceneCompositor`, which then enumerates DXGI adapters and skips the primary LUID - **for the Scene compositor only** (thumbnails / Alt+Tab / Task View previews), not the desktop composition. | No - secondary context only. |

`InitializeDWMKeysFromRegistry` reads the full dwmcore knob set (OverlayTestMode,
DisableIndependentFlip, DisableAdvancedDirectFlip, ForceEffectMode,
ForceNonPrimaryDisplayAdapter, ParallelModePolicy, ResampleModeOverride,
SDRBoostPercentOverride, ...): none place composition surfaces in system memory.

**Conclusion (final):** the main desktop compositor (`dwmcore!CComposition` /
`CGlobalSurfaceManager`) has no setting that redirects its device or surfaces to system RAM.
It creates `DEFAULT` render targets (`Usage=DEFAULT`, `BindFlags=0x28`); the driver places
them in VRAM and the display engine scans them out from VRAM. Software settings cannot move
that. The only real relocation is driving the monitor from an iGPU-wired port.
