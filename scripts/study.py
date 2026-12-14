"""Read-only static study of how DWM picks its GPU.

Imports the binaries from work/ into a Ghidra project with their public PDBs,
then lists adapter-related functions, their callers, and the calls to DXGI / D3D
device creation. Decompiled output goes to work/decomp/ (not committed: it is
derived from Microsoft binaries).

    python scripts/study.py             list functions and callers
    python scripts/study.py NAME ...    also decompile functions matching NAME

Set DWM_BINARIES to study other files from work/ (default: dwmcore.dll).
"""
import os
import pathlib
import re
import sys

os.environ.setdefault("GHIDRA_INSTALL_DIR", r"C:\ghidra_12.1.3_PUBLIC")

import pyghidra  # noqa: E402

WORK = pathlib.Path(__file__).resolve().parent.parent / "work"
BINARIES = os.environ.get("DWM_BINARIES", "dwmcore.dll").split()
INTEREST = re.compile(
    r"adapter|D3D11CreateDevice|CreateDXGIFactory|D3DKMTOpenAdapter|CrossAdapter|DisplayDevice", re.I
)

pyghidra.start(verbose=False)

from ghidra.app.decompiler import DecompInterface  # noqa: E402
from ghidra.app.util.pdb import PdbProgramAttributes  # noqa: E402
from ghidra.app.plugin.core.analysis import PdbAnalyzer, PdbUniversalAnalyzer  # noqa: E402
from ghidra.util.task import ConsoleTaskMonitor  # noqa: E402
from java.io import File  # noqa: E402

monitor = ConsoleTaskMonitor()


def study(name, wanted):
    pdb = File(str(WORK / name.replace(".dll", ".pdb")))
    with pyghidra.open_program(
        WORK / name, project_location=WORK / "ghidra", project_name=name, analyze=False
    ) as api:
        program = api.getCurrentProgram()
        if not PdbProgramAttributes(program).isPdbLoaded():
            with pyghidra.transaction(program, "pdb"):
                PdbUniversalAnalyzer.setPdbFileOption(program, pdb)
                PdbAnalyzer.setPdbFileOption(program, pdb)
            api.analyzeAll(program)

        functions = list(program.getFunctionManager().getFunctions(True))
        hits = sorted(
            (f for f in functions if INTEREST.search(f.getName(True))),
            key=lambda f: f.getName(True),
        )
        print(f"## {name}: {len(functions)} functions, {len(hits)} of interest")
        for f in hits:
            callers = sorted({c.getName(True) for c in f.getCallingFunctions(monitor)})
            print(f"{f.getEntryPoint()} {f.getName(True)} <- {', '.join(callers[:6])}")

        if not wanted:
            return
        out = WORK / "decomp"
        out.mkdir(exist_ok=True)
        decompiler = DecompInterface()
        decompiler.openProgram(program)
        for f in functions:
            full = f.getName(True)
            if any(w.lower() in full.lower() for w in wanted):
                result = decompiler.decompileFunction(f, 120, monitor)
                if result.decompileCompleted():
                    safe = re.sub(r"[^\w.-]+", "_", full)[:120]
                    (out / f"{safe}_{f.getEntryPoint()}.c").write_text(
                        str(result.getDecompiledFunction().getC()), encoding="utf-8"
                    )


for binary in BINARIES:
    study(binary, sys.argv[1:])
