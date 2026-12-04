"""Run ad-hoc IDAPython analysis snippets against the scratch input_re database.

The snippet file is exec'd with a small helper namespace (decompile, disasm,
xrefs, name lookups). Output goes to stdout and optionally to a file so long
decompilations can be read in pieces.

Usage:
    python -I tools/input_re/ida_query.py build/input_re/game.i64 snippet.py [--out out.txt]

Only ever point this at the scratch copy under build/input_re/: the database is
opened read-only in spirit (close_database(False) discards changes) but IDA
still unpacks working files beside it.
"""
import argparse
import io
import sys
import traceback
from contextlib import redirect_stdout
from pathlib import Path

import idapro  # Initialize the IDA kernel before importing IDAPython.

import ida_bytes
import ida_funcs
import ida_hexrays
import ida_name
import ida_ua
import ida_xref
import idautils
import idc


def fname(ea):
    f = ida_funcs.get_func(ea)
    if f is None:
        return f"<nofunc {ea:#x}>"
    n = ida_funcs.get_func_name(f.start_ea)
    if f.start_ea != ea:
        return f"{n}+{ea - f.start_ea:#x}"
    return n


def func_start(ea):
    f = ida_funcs.get_func(ea)
    return f.start_ea if f else None


def decompile(ea):
    try:
        cf = ida_hexrays.decompile(ea)
        return str(cf)
    except Exception as exc:
        return f"<decompilation failed at {ea:#x}: {exc}>"


def disasm(ea, count=None, end=None):
    """Disassemble a whole function (default) or count insns from ea."""
    lines = []
    if count is None and end is None:
        f = ida_funcs.get_func(ea)
        if f is None:
            count = 40
        else:
            for start, stop in idautils.Chunks(f.start_ea):
                for head in idautils.Heads(start, stop):
                    lines.append(f"{head:08x}  {idc.generate_disasm_line(head, 0)}")
            return "\n".join(lines)
    head = ea
    n = 0
    while True:
        if count is not None and n >= count:
            break
        if end is not None and head >= end:
            break
        lines.append(f"{head:08x}  {idc.generate_disasm_line(head, 0)}")
        nxt = idc.next_head(head, idc.BADADDR)
        if nxt == idc.BADADDR:
            break
        head = nxt
        n += 1
    return "\n".join(lines)


def xrefs_to(ea):
    return [(r.frm, r.type) for r in idautils.XrefsTo(ea)]


def code_callers(ea):
    out = []
    for r in idautils.XrefsTo(ea):
        out.append((r.frm, fname(r.frm), r.type))
    return out


def callees(ea):
    f = ida_funcs.get_func(ea)
    out = []
    if f is None:
        return out
    for start, stop in idautils.Chunks(f.start_ea):
        for head in idautils.Heads(start, stop):
            if idc.print_insn_mnem(head) == "call":
                out.append((head, idc.print_operand(head, 0), idc.get_operand_value(head, 0)))
    return out


def name_ea(name):
    return idc.get_name_ea_simple(name)


def dword(ea):
    return ida_bytes.get_dword(ea)


def cstr(ea, maxlen=256):
    b = ida_bytes.get_bytes(ea, maxlen) or b""
    z = b.find(b"\0")
    if z >= 0:
        b = b[:z]
    return b.decode("latin-1")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("database", type=Path)
    parser.add_argument("snippets", nargs="+", type=Path)
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()

    if idapro.open_database(str(args.database.resolve()), True):
        raise RuntimeError(f"failed to open {args.database}")
    ida_hexrays.init_hexrays_plugin()
    buf = io.StringIO()
    try:
        ns = {k: v for k, v in globals().items() if not k.startswith("__")}
        ns.update({
            "ida_bytes": ida_bytes, "ida_funcs": ida_funcs, "ida_hexrays": ida_hexrays,
            "ida_name": ida_name, "ida_ua": ida_ua, "ida_xref": ida_xref,
            "idautils": idautils, "idc": idc,
        })
        for snippet in args.snippets:
            code = snippet.read_text(encoding="utf-8")
            with redirect_stdout(buf):
                try:
                    exec(compile(code, str(snippet), "exec"), ns)
                except Exception:
                    traceback.print_exc(file=buf)
    finally:
        idapro.close_database(False)
    text = buf.getvalue()
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(text, encoding="utf-8")
        print(f"wrote {args.out} ({len(text)} chars)")
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
