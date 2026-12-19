# windows-vram-diet

A guide and a few tools for laptops with two GPUs (an integrated one plus a dedicated card,
for example a Ryzen iGPU plus an RTX laptop GPU): keep everyday apps off the dedicated card,
so games get its VRAM.

| Step | What | Effort |
|---|---|---|
| 1 | [See what uses VRAM](#1-see-what-uses-vram) | one script |
| 2 | [Move desktop apps to the integrated GPU](#2-move-desktop-apps-to-the-integrated-gpu) | Windows setting |
| 3 | [Windows Terminal: software rendering](#3-windows-terminal-software-rendering) | one setting |
| 4 | [Chrome: smaller GPU memory budget](#4-chrome-smaller-gpu-memory-budget) | one script |
| 5 | [Chrome GPU Auto: dedicated GPU only while a video plays or VRAM is free](#5-chrome-gpu-auto) | extension |
| 6 | [Keep dwm.exe small](#6-keep-dwmexe-small) | one script + settings |
| - | [What does not work: DWM on the iGPU](#what-does-not-work-dwm-on-the-integrated-gpu) | research |

Everything here is per user (HKCU, your own shortcuts): no admin rights, no system files touched.

## 1. See what uses VRAM

[`tools/Show-Vram.ps1`](tools/Show-Vram.ps1) lists every process using video memory, per GPU,
sorted, with bars. It reads the same counters Task Manager uses.

```powershell
powershell -ExecutionPolicy Bypass -File tools\Show-Vram.ps1            # one snapshot
powershell -ExecutionPolicy Bypass -File tools\Show-Vram.ps1 -Watch     # refresh every 2 s
# options: -Gpu NVIDIA  -Top 15  -Interval 1  -MinMB 5  -Shared  -Ascii
```

```
NVIDIA GeForce RTX 5060 Laptop GPU   636 MB of 7.71 GB used (8%)
  ####..............................................
  Process                          PID  Dedicated                               Shared
  dwm                            34212     627 MB  ##......................      57 MB
  chrome                         31248      65 MB  ........................      55 MB
  msedgewebview2                  5508      38 MB  ........................       2 MB
```

In a terminal the bars are coloured block characters; `-Ascii` draws them with `#` and `.`
(as above) for fonts that lack those characters.

*Dedicated* is memory on the card. *Shared* is system RAM the GPU maps; it does not take VRAM.
The GPU's first line is the real total; the per-process rows can add up to more, because they
also count surfaces shared between apps (dwm.exe most of all, see step 6).

## 2. Move desktop apps to the integrated GPU

Windows lets you pick the GPU for each program. A program on the integrated GPU keeps its
memory there, even when the monitor is wired to the dedicated card (Windows copies the
finished picture across).

**Settings > System > Display > Graphics > Add desktop app**, pick the `.exe`, then
**Options > Power saving**. Or the same thing from PowerShell:

```powershell
$key = 'HKCU:\Software\Microsoft\DirectX\UserGpuPreferences'
New-Item $key -Force -ErrorAction SilentlyContinue | Out-Null
Set-ItemProperty $key -Name 'C:\Windows\explorer.exe' -Value 'GpuPreference=1;'   # 1 = iGPU, 2 = dGPU
```

Good candidates:

- **`C:\Windows\explorer.exe`** (taskbar, Start, File Explorer windows). Restart it to apply:
  `Stop-Process -Name explorer` (Windows starts it again by itself). On the test laptop its
  88 MB then sat on the iGPU.
- Vendor tools that draw a window or overlay: Armoury Crate (`asus_framework.exe`,
  `ArmouryCrateKeyControl.exe`), `NVDisplay.Container.exe`, remote-desktop hosts such as Parsec.
- Anything else from step 1 that is not a game or a video player.

Do not move games, video players that use RTX Video, or anything that needs CUDA / NVENC.
`dwm.exe` itself cannot be moved: it draws on the GPU the monitor is wired to (see the
research section).

## 3. Windows Terminal: software rendering

Terminal draws its text with the GPU by default. **Settings > Rendering > Use software
rendering** (or `"rendering.software": true` in `settings.json`) makes it draw on the CPU.
The window still goes through DWM like every window, so a little VRAM stays.

## 4. Chrome: smaller GPU memory budget

[`chrome/Set-ChromeFlags.ps1`](chrome/Set-ChromeFlags.ps1) puts these flags on every way
Chrome starts: all `chrome.exe` shortcuts (Start menu, desktop, taskbar pins, profile pins)
and the link handler other apps use (`ChromeHTML`, per-user copy).

| Flag | Effect |
|---|---|
| `--force-gpu-mem-available-mb=256` | tile memory budget per tab (default about 512 MB) |
| `--force-gpu-mem-discardable-limit-mb=64` | Skia's discardable cache in the GPU process |
| `--disable-gpu-process-crash-limit` | needed by Chrome GPU Auto (step 5) |

```powershell
powershell -ExecutionPolicy Bypass -File chrome\Set-ChromeFlags.ps1           # add
powershell -ExecutionPolicy Bypass -File chrome\Set-ChromeFlags.ps1 -Status   # what each launcher has + the running Chrome
powershell -ExecutionPolicy Bypass -File chrome\Set-ChromeFlags.ps1 -Remove   # take them off
```

Flags only count for the first `chrome.exe` that starts: close Chrome fully (also from the
tray if it keeps running in the background) and start it again. A Chrome update can rewrite the
machine-wide shortcuts; run the script again after one. The saving depends on the pages: it
only bites on heavy tabs.

## 5. Chrome GPU Auto

Chrome runs on one GPU at a time. Chrome GPU Auto moves it between the dedicated and the
integrated GPU by two rules. Each has its own checkbox in the toolbar menu and works alone:

- **Dedicated GPU only while a video plays** (on by default). Useful for video features of the
  dedicated card, such as upscaling and HDR.
  - A real video starts (has sound, at least 360p, drawn at least 320 px wide; muted previews
    do not count): Chrome moves to the dedicated GPU at once.
  - No video visible any more (closed, page left, another tab in front, window minimized or
    fully covered): back to the integrated GPU after 10 s. Only paused: after 30 s.
    Picture-in-picture counts as visible.
- **Integrated GPU while VRAM is almost full** (off by default), with a slider for the limit
  (50-98%, default 90%). Chrome is on the dedicated GPU until all programs together fill its
  VRAM past the limit, for example while a game runs. It moves back once use drops 15 points
  below the limit. VRAM is checked every 15 to 30 s.
- Both on: the dedicated GPU only while a video plays and VRAM is not almost full. Both off: no
  automatic moves.

Each move is about a 1 s black flash and a short video stutter. Tabs stay open. There are at
most 6 automatic moves in 10 minutes. The `Dedicated GPU` / `Integrated GPU` buttons in the menu
switch by hand and untick both boxes. Toolbar badge: `dGPU` = on the dedicated GPU, empty =
integrated GPU, `off` = both rules off.

How: the extension reports videos to a small native helper
([`host.cpp`](chrome/auto/host/host.cpp)). The helper sets Windows' GPU preference for
`chrome.exe` and ends only Chrome's GPU process; Chrome starts a new one on the chosen GPU.
Log: `%TEMP%\chrome-gpu-auto.log`.

**Install** (Google Chrome in its default folder, Windows 10/11, two GPUs):

1. Download `chrome-gpu-auto-vX.Y.Z.zip` from [Releases](../../releases) and unzip it
   somewhere it can stay (the helper is registered from that folder).
2. Run `powershell -ExecutionPolicy Bypass -File install.ps1` in that folder. It registers
   the helper for Chrome and adds `--disable-gpu-process-crash-limit` to Chrome's shortcuts
   (each move counts as a GPU crash; after 3 Chrome would fall back to software drawing).
3. `chrome://extensions` > **Developer mode** > **Load unpacked** > the `extension` folder.
4. Close Chrome fully and start it again from its shortcut.

Uninstall: `install.ps1 -Uninstall`, then remove the extension.

From a source checkout, `chrome\auto\install.ps1` builds the helper with Visual Studio (C++).
[`chrome/Switch-ChromeGpu.ps1`](chrome/Switch-ChromeGpu.ps1) `igpu|dgpu|status [-Apply]` switches by hand.

## 6. Keep dwm.exe small

`dwm.exe` (Desktop Window Manager) draws the desktop on the GPU the monitor is wired to, and
it is usually the biggest VRAM user once the apps above are moved.

### Task Manager's dwm number overstates it

dwm's "Dedicated GPU memory" in Task Manager (and its per-process counter) climbs all the
time, but most of that is bookkeeping, not memory taken from games. The counter also charges
dwm for surfaces shared from other apps (every window it composes), and it keeps charging
dwm for swap chains dwm has already destroyed. The GPU's own total ("GPU Adapter Memory",
the first line of `tools/Show-Vram.ps1`, or `nvidia-smi`) is the real figure.

Measured on the test laptop (one 2560x1440 HDR monitor on an RTX 5060 Laptop GPU, driver
621.47), with `probe/dwm-growth.ps1`:

| Trigger | dwm counter | Real VRAM used (`nvidia-smi`) |
|---|---|---|
| HDR off and on, twice | **+285 MB** | +14 MiB |
| dwm restart after about 40 minutes of tests | 1305 -> 318 MB | **535 -> 401 MiB (-134)** |
| Open/close 20 windows, resize 30 times, flip-model and cross-GPU windows | no change | - |
| Filling VRAM so the driver evicts dwm | no growth (-45 MB) | - |
| Chrome on the iGPU or the dGPU, animated page, 2 x 30 s | +21 MB while open, 0 after | - |

A trace of dwm's own allocations (`probe/dwm-allocs.ps1`, Windows' built-in
`wpr -start GPU`) confirms it: across an HDR switch dwm frees its 3 full-screen FP16 buffers
(90 MB) and creates 3 new ones, and its allocation list stays the same size, while the
counter rises by about 135 MB.

So: a dwm restart does give back real memory (about 130 MB here), far less than Task
Manager suggests. Worth it before a game that needs every MB; otherwise ignore the number.

### Restart it: `tools/Reset-Dwm.ps1`

```powershell
powershell -ExecutionPolicy Bypass -File tools\Reset-Dwm.ps1   # asks for admin, prints real + counter, before -> after
```

Windows starts dwm again by itself: the screen is black for 1-2 s and every app stays open.
Run it before starting a game, not while one is running. Signing out and in does the same.

### Settings

- **Windows Terminal: keep software rendering on** (step 3). With GPU rendering Terminal
  holds about 275 MB of its own.
- **Wallpaper: an SDR picture or a solid colour.** An HDR wallpaper (`.jxr`) is most likely kept as
  a full-screen FP16 texture (the trace shows one 2592x1440 FP16 surface, 29 MB); not measured on its own.

Visual effects barely matter for VRAM. On the test laptop, switching the "Adjust for best
performance" row off took a fresh dwm's counter from 320 MB to 313 MB, close to measurement
noise. Turn them off if you like the snappier feel; do not expect VRAM from them:
| Effect | Where | Test laptop |
|---|---|---|
| Transparency effects | Settings > Personalization > Colors | off |
| Animation effects | Settings > Accessibility > Visual effects | off |
| Peek, window shadows, taskbar animations, smooth scrolling, icon label shadows, window contents while dragging | `SystemPropertiesPerformance.exe` > **Adjust for best performance**, then tick **Smooth edges of screen fonts** and **Animate controls and elements inside windows** back on (Chrome's smooth wheel scrolling depends on the second) | on (-7 MB when off) |
| Saved taskbar thumbnail previews | same dialog | off |

Multiplane overlays (MPO) were also off on the test laptop (`OverlayTestMode=5` under
`HKLM\SOFTWARE\Microsoft\Windows\Dwm`). That is a flicker workaround, not a VRAM setting;
leave it as it is.

## What does not work: DWM on the integrated GPU

`dwm.exe` was the biggest VRAM user on the test laptop (about 320 MB fresh by its own counter). The research here asked
whether it could compose on the integrated GPU for a monitor wired to the dedicated card.
Answer: no. It draws on the adapter the monitor is wired to; a mirror to a virtual iGPU
display saved nothing; system-memory render targets work only in a process you control;
code injection is blocked by dwm.exe's Microsoft-signed-only policy.
Details: [docs/findings.md](docs/findings.md). `inject/`, `mirror/` and `probe/` are the test tools.

### Running the study

Needs Ghidra and `pyghidra`. Set `GHIDRA_INSTALL_DIR` if Ghidra is not in
`C:\ghidra_12.1.3_PUBLIC`.

```sh
mkdir work
cp /c/Windows/System32/{dwm.exe,dwmcore.dll,dwmredir.dll,uDWM.dll} work/
python scripts/symbols.py                      # public PDBs from Microsoft
python scripts/study.py                        # adapter-related functions
python scripts/study.py CreateLegacySwapChain  # decompile by name into work/decomp/
```

`work/` is ignored by git: it holds Microsoft binaries and output derived from them.

## License

MIT
