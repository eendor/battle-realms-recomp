# Snippet: disassemble functions/ranges listed in build/input_re/disasm.txt
# Line format: "<hex start>" (whole function) or "<hex start> <count>" (count insns)
import os
from pathlib import Path

spec = Path(os.environ.get("IRE_DISASM", "build/input_re/disasm.txt"))
for line in spec.read_text().splitlines():
    line = line.split("#")[0].strip()
    if not line:
        continue
    parts = line.split()
    ea = int(parts[0], 16)
    print("=" * 100)
    print(f"// {ea:#x} {fname(ea)}")
    if len(parts) > 1:
        print(disasm(ea, count=int(parts[1])))
    else:
        print(disasm(ea))
