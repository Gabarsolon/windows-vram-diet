# dwm-igpu

Research: can Windows' Desktop Window Manager compose on the integrated GPU for a
monitor that is wired to the discrete GPU, to save VRAM?

**Status: research. Nothing here touches `dwm.exe`; `mirror/` and `probe/` are test tools.**
Results are in [docs/findings.md](docs/findings.md).

## Running the study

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
