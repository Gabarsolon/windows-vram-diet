"""Find data/function symbols matching a name substring, list referencing functions,
decompile them to work/decomp/.  python scripts/symxref.py m_fSceneForceNonPrimary ...
DWM_BINARIES default dwmcore.dll."""
import os, pathlib, re, sys
os.environ.setdefault("GHIDRA_INSTALL_DIR", r"C:\ghidra_12.1.3_PUBLIC")
os.environ.setdefault("_JAVA_OPTIONS", "-Xmx8G")
import pyghidra
WORK = pathlib.Path(__file__).resolve().parent.parent / "work"
BINARIES = os.environ.get("DWM_BINARIES", "dwmcore.dll").split()
TARGETS = sys.argv[1:]
pyghidra.start(verbose=False)
from ghidra.app.decompiler import DecompInterface
from ghidra.app.util.pdb import PdbProgramAttributes
from ghidra.app.plugin.core.analysis import PdbAnalyzer, PdbUniversalAnalyzer
from ghidra.util.task import ConsoleTaskMonitor
from java.io import File
monitor = ConsoleTaskMonitor()
def run(name):
    pdb = File(str(WORK / name.replace(".dll", ".pdb").replace(".exe", ".pdb")))
    with pyghidra.open_program(WORK / name, project_location=WORK/"ghidra", project_name=name, analyze=False) as api:
        program = api.getCurrentProgram()
        if not PdbProgramAttributes(program).isPdbLoaded():
            with pyghidra.transaction(program, "pdb"):
                PdbUniversalAnalyzer.setPdbFileOption(program, pdb); PdbAnalyzer.setPdbFileOption(program, pdb)
            api.analyzeAll(program)
        st = program.getSymbolTable(); fm = program.getFunctionManager(); rm = program.getReferenceManager()
        out = WORK/"decomp"; out.mkdir(exist_ok=True)
        dec = DecompInterface(); dec.openProgram(program)
        print(f"\n######## {name}")
        funcs = set()
        for s in st.getAllSymbols(True):
            nm = s.getName()
            if any(t.lower() in nm.lower() for t in TARGETS):
                refs = list(rm.getReferencesTo(s.getAddress()))
                callers = set()
                for r in refs:
                    fn = fm.getFunctionContaining(r.getFromAddress())
                    if fn: callers.add(fn);
                print(f"  symbol {s.getAddress()} {nm}  <- {len(refs)} refs, {len(callers)} funcs")
                funcs |= callers
        for fn in sorted(funcs, key=lambda f: f.getName(True)):
            print(f"  consumer {fn.getEntryPoint()} {fn.getName(True)}")
            r = dec.decompileFunction(fn, 120, monitor)
            if r.decompileCompleted():
                safe = re.sub(r"[^\w.-]+","_",fn.getName(True))[:100]
                (out/f"{name}_XREF_{safe}_{fn.getEntryPoint()}.c").write_text(str(r.getDecompiledFunction().getC()), encoding="utf-8")
for b in BINARIES: run(b)
