"""Find who reads given config strings and decompile those functions.

For each target substring, locate the defined string(s) in the binary, find every
function that references them, and decompile each to work/decomp/. Shows the registry
value name, the key, and the gate around it.

    python scripts/strrefs.py ForceUDwmSoftwareDevice SystemMemoryLockingThreshold ...

Set DWM_BINARIES (default: dwmcore.dll uDWM.dll).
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
TARGETS = sys.argv[1:]

pyghidra.start(verbose=False)

from ghidra.app.decompiler import DecompInterface  # noqa: E402
from ghidra.app.util.pdb import PdbProgramAttributes  # noqa: E402
from ghidra.app.plugin.core.analysis import PdbAnalyzer, PdbUniversalAnalyzer  # noqa: E402
from ghidra.util.task import ConsoleTaskMonitor  # noqa: E402
from java.io import File  # noqa: E402

monitor = ConsoleTaskMonitor()


def run(name):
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

        listing = program.getListing()
        fm = program.getFunctionManager()
        rm = program.getReferenceManager()
        out = WORK / "decomp"
        out.mkdir(exist_ok=True)
        dec = DecompInterface()
        dec.openProgram(program)

        print(f"\n######## {name}")
        funcs = set()
        # scan defined data for strings containing a target
        data = program.getListing().getDefinedData(True)
        for d in data:
            v = d.getValue()
            if not isinstance(v, (str,)) and not (v and hasattr(v, "toString")):
                pass
            s = None
            try:
                s = d.getDefaultValueRepresentation()
            except Exception:
                continue
            if not s:
                continue
            for t in TARGETS:
                if t.lower() in s.lower():
                    addr = d.getAddress()
                    refs = rm.getReferencesTo(addr)
                    for r in refs:
                        fn = fm.getFunctionContaining(r.getFromAddress())
                        if fn:
                            funcs.add((t, fn.getName(True), fn))
                    print(f"  string {addr} {s[:60]!r}  <- {sum(1 for _ in rm.getReferencesTo(addr))} refs")
                    break

        for t, fullname, fn in sorted(funcs, key=lambda x: x[1]):
            print(f"  [{t}] {fn.getEntryPoint()} {fullname}")
            r = dec.decompileFunction(fn, 120, monitor)
            if r.decompileCompleted():
                safe = re.sub(r"[^\w.-]+", "_", fullname)[:100]
                (out / f"{name}_REF_{safe}_{fn.getEntryPoint()}.c").write_text(
                    str(r.getDecompiledFunction().getC()), encoding="utf-8"
                )


for b in BINARIES:
    run(b)
