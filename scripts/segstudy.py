"""Read-only: does DWM choose the memory segment (VRAM vs system RAM) for its
composition surfaces, or does it hand a plain render target to the NVIDIA driver?

Lists allocation/segment/residency-related functions and the external allocation
APIs DWM imports, then decompiles the ones named on the command line.

    python scripts/segstudy.py                 list functions + imports of interest
    python scripts/segstudy.py SurfaceManager  also decompile matching functions

Set DWM_BINARIES to pick files from work/ (default: dwmcore.dll uDWM.dll).
"""
import os
import pathlib
import re
import sys

os.environ.setdefault("GHIDRA_INSTALL_DIR", r"C:\ghidra_12.1.3_PUBLIC")
os.environ.setdefault("_JAVA_OPTIONS", "-Xmx8G")

import pyghidra  # noqa: E402

WORK = pathlib.Path(__file__).resolve().parent.parent / "work"
BINARIES = os.environ.get("DWM_BINARIES", "dwmcore.dll uDWM.dll").split()

# names that touch where an allocation physically lives
INTEREST = re.compile(
    r"Alloc|Segment|Residen|Evict|Surface|Pool|VidMem|VideoMemory|Budget|"
    r"Texture|CreateDevice|Heap|SysMem|SystemMemory|CrossAdapter|Primary|SwapChain",
    re.I,
)
# external APIs that let the caller pick the segment / memory kind
EXTERN = re.compile(
    r"D3DKMTCreateAllocation|D3DKMTSetAllocationPriority|SetResidencyPriority|"
    r"MakeResident|CreateCommittedResource|CreatePlacedResource|CreateHeap|"
    r"CreateAllocation|Reserve|Trim|OfferResources|CreateTexture2D|CreateSurface",
    re.I,
)

pyghidra.start(verbose=False)

from ghidra.app.decompiler import DecompInterface  # noqa: E402
from ghidra.app.util.pdb import PdbProgramAttributes  # noqa: E402
from ghidra.app.plugin.core.analysis import PdbAnalyzer, PdbUniversalAnalyzer  # noqa: E402
from ghidra.util.task import ConsoleTaskMonitor  # noqa: E402
from java.io import File  # noqa: E402

monitor = ConsoleTaskMonitor()


def study(name, wanted):
    pdb = File(str(WORK / name.replace(".dll", ".pdb").replace(".exe", ".pdb")))
    with pyghidra.open_program(
        WORK / name, project_location=WORK / "ghidra", project_name=name, analyze=False
    ) as api:
        program = api.getCurrentProgram()
        if not PdbProgramAttributes(program).isPdbLoaded():
            with pyghidra.transaction(program, "pdb"):
                PdbUniversalAnalyzer.setPdbFileOption(program, pdb)
                PdbAnalyzer.setPdbFileOption(program, pdb)
            api.analyzeAll(program)

        print(f"\n########## {name}")
        # external allocation APIs it imports, with who calls them
        st = program.getSymbolTable()
        ext = []
        for s in st.getExternalSymbols():
            if EXTERN.search(s.getName()):
                refs = program.getReferenceManager().getReferencesTo(s.getAddress())
                callers = set()
                for r in refs:
                    fn = program.getFunctionManager().getFunctionContaining(r.getFromAddress())
                    if fn:
                        callers.add(fn.getName(True))
                ext.append((s.getName(), sorted(callers)))
        print(f"### imported allocation APIs ({len(ext)})")
        for nm, callers in sorted(ext):
            print(f"  {nm}  <- {', '.join(callers[:8])}")

        functions = list(program.getFunctionManager().getFunctions(True))
        hits = sorted(
            (f for f in functions if INTEREST.search(f.getName(True))),
            key=lambda f: f.getName(True),
        )
        print(f"### {len(functions)} functions, {len(hits)} name-of-interest")
        for f in hits:
            print(f"  {f.getEntryPoint()} {f.getName(True)}")

        if not wanted:
            return
        out = WORK / "decomp"
        out.mkdir(exist_ok=True)
        dec = DecompInterface()
        dec.openProgram(program)
        n = 0
        for f in functions:
            full = f.getName(True)
            if any(w.lower() in full.lower() for w in wanted):
                r = dec.decompileFunction(f, 120, monitor)
                if r.decompileCompleted():
                    safe = re.sub(r"[^\w.-]+", "_", full)[:110]
                    (out / f"{name}_{safe}_{f.getEntryPoint()}.c").write_text(
                        str(r.getDecompiledFunction().getC()), encoding="utf-8"
                    )
                    n += 1
        print(f"### decompiled {n} functions to work/decomp/")


for binary in BINARIES:
    study(binary, sys.argv[1:])
