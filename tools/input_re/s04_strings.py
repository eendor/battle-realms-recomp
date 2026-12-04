# Snippet: find strings matching patterns (env IRE_STR = ';'-separated, case-insensitive
# substrings) and list referencing functions. Set IRE_STR_ALL=1 to dump every string
# with its first referencing function (for offline grep).
import os

pats = [p.lower() for p in os.environ.get("IRE_STR", "").split(";") if p]
dump_all = os.environ.get("IRE_STR_ALL") == "1"

sc = idautils.Strings()
sc.setup(strtypes=[0, 1], minlen=3)  # C + UTF-16
for s in sc:
    try:
        text = str(s)
    except Exception:
        continue
    low = text.lower()
    if not dump_all and not any(p in low for p in pats):
        continue
    refs = [fname(r.frm) for r in idautils.XrefsTo(s.ea)]
    # one level of indirection: pointer tables referencing the string
    if not refs:
        for r in idautils.XrefsTo(s.ea):
            pass
    shown = ", ".join(sorted(set(refs))[:8])
    print(f"{s.ea:08x} [{len(refs)}] {text[:160]!r} :: {shown}")
