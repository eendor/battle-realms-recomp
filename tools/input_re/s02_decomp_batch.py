# Snippet: decompile a list of functions given in the environment variable-free list below.
# Usage: edit TARGETS or pass via a sidecar file build/input_re/targets.txt (one hex per line).
import os
from pathlib import Path

targets_file = Path(os.environ.get("IRE_TARGETS", "build/input_re/targets.txt"))
TARGETS = []
for line in targets_file.read_text().splitlines():
    line = line.split("#")[0].strip()
    if line:
        TARGETS.append(int(line, 16))

for ea in TARGETS:
    f = ida_funcs.get_func(ea)
    start = f.start_ea if f else ea
    print("=" * 100)
    print(f"// {start:#x}  {fname(start)}  size={(f.end_ea - f.start_ea) if f else 0:#x}")
    callers = sorted({fname(r.frm) for r in idautils.XrefsTo(start)})
    print(f"// callers({len(callers)}): {', '.join(callers[:30])}")
    print(decompile(start))
