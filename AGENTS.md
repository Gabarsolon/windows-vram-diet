# AGENTS.md

Tools and a guide for keeping everyday apps off the dedicated GPU on Windows laptops with two
GPUs. `README.md` is the user guide and the map of the folders; read it first.

## Ground rules

- **Per user only.** Everything works through HKCU and the user's own shortcuts, with no admin
  rights. New tools follow the same rule.
- **Public repo.** Code, logs and docs carry generic paths (`%TEMP%`, `$PSScriptRoot`,
  `C:\ProgramData\...`). They never carry a username, home folder, window titles or site names.
- **The user's Chrome is theirs.** Ask before ending its GPU process, restarting it, or
  changing its GPU preference. Run tests in one pass, then hand over.
- **DWM is research only.** Read `docs/findings.md` before any DWM work. `work/` holds
  Microsoft binaries and decompiled output and stays out of git.

## Chrome GPU Auto (`chrome/auto/`)

- **How it switches:** the extension reports videos, and `host/host.cpp` sets
  `HKCU\Software\Microsoft\DirectX\UserGpuPreferences` for `chrome.exe`. Then it ends only the
  `--type=gpu-process` child, and Chrome starts a new one on the preferred GPU. Chrome counts
  every switch as a GPU crash, so `--disable-gpu-process-crash-limit` stays on the launchers.
- **Finding the browser process:** Chrome starts the native host through `cmd.exe`, so the
  host walks up its ancestors to the first `chrome.exe`.
- **Fixed extension ID:** the `key` in `extension/manifest.json` fixes the ID
  (`mglmahnhjohcbhkfjjgeodhngpgpeadd`). Keep that key; the host registration's
  `allowed_origins` depends on it.
- **Installer:**
  - `install.ps1` runs in Windows PowerShell 5.1 as well as 7. Use 5.1-safe .NET calls, for
    example `SHA256::Create().ComputeHash`.
  - Write JSON as UTF-8 without a BOM, with `[IO.File]::WriteAllText` and `UTF8Encoding($false)`.
  - It uses a prebuilt `host/chrome-gpu-auto-host.exe` when present (release zip), else
    builds `host/out/` (source checkout, ignored by git). `-Rebuild` forces a build.
- **Checking it works:** syntax-check with `node --check` on both scripts, test the host's
  message framing from a shell (it answers "browser process not found" outside Chrome), then
  read `%TEMP%\chrome-gpu-auto.log` after the user plays a video.

## Chrome launch flags (`chrome/Set-ChromeFlags.ps1`)

- **Where flags go:** Chrome on Windows has no flags file, so flags go on every `chrome.exe`
  shortcut and on the per-user `ChromeHTML\shell\open\command`.
- **Taskbar pins:** they live in the hidden `Quick Launch\User Pinned\TaskBar` and
  `...\ImplicitAppShortcuts` folders, so search with `Get-ChildItem -Force`.
- **Order in the link handler:** flags go before `--single-argument`; everything after it is
  the URL.
- **PowerShell gotcha:** `$a[0..($i-1)]` with `$i = 0` counts backwards (`0..-1`), so handle
  the empty prefix explicitly.
- **Applying them:** flags only reach the first `chrome.exe` that starts. Check with
  `-Status`, which reads the running browser's command line.

## Measuring VRAM

- **Source:** per-process numbers come from the `GPU Process Memory` / `GPU Adapter Memory`
  counters (`tools/Show-Vram.ps1`). On WDDM, `nvidia-smi` lists no per-process memory.
- **Snapshots:** Chrome's usage swings with what is on screen, so compare peaks over a
  `-Watch` session rather than single snapshots.
- **Real vs counted:** the real figure is the adapter total (`GPU Adapter Memory`, Show-Vram's
  first line, `nvidia-smi`). Per-process counters double-count shared surfaces, and dwm's
  keeps charging for destroyed swap chains (+135 MB per HDR switch, +7 MB real). Judge every
  dwm change on the adapter total; `probe/dwm-growth.ps1` is the loop (triggers: hdr,
  pressure, windows, flip, resize, explorer, chrome, none).
- **Inside dwm:** `probe/dwm-allocs.ps1` (admin, `wpr -start GPU`, DxgKrnl event 35 =
  allocation with creator PID, 38 = a process's reference to one) and
  `probe/dwm-allocs-diff.py a.json b.json`. On NVIDIA, VRAM is the segment whose group is 0.
- **In docs:** use `-Ascii` output. GitHub's code font overlaps the block-character bars.

## Building C++

MSVC through `vswhere`. From PowerShell, put
`${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer` on `PATH` before calling
`vcvarsall.bat` (it calls `vswhere` itself). Define `NOMINMAX` before `<windows.h>`.

## Commits and releases

- **Commits:** Conventional Commits, local identity
  `Gabarsolon <Gabarsolon@users.noreply.github.com>`.
- **Tags and titles:** one tag per component, `chrome-gpu-auto-vX.Y.Z`, with the title
  `chrome-gpu-auto vX.Y.Z - <tagline>`.
- **Notes:** emoji headings (`### 🚀`, `#### ✨ Features`, `#### 📦 Download Assets`). Say
  which parts the user has confirmed and which are new and unseen.
- **Zip:** `chrome-gpu-auto-vX.Y.Z.zip` with one top folder holding `install.ps1`,
  `Set-ChromeFlags.ps1`, `Switch-ChromeGpu.ps1`, `README.md`, `LICENSE`, `extension/` and
  `host/` (exe + `host.cpp`). Build it with Python `zipfile`; `Compress-Archive` does not load
  on the dev machine. Test `install.ps1` from the staged folder under `powershell.exe` (5.1),
  then run the repo's `install.ps1` again so the registration points back at the checkout.
