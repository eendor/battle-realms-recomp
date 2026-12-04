"""Recover MSVC RTTI class names and vtables from a local IDA database.

The build retains decorated names (`?LoadMap@BattleScriptInterface@@`), so if
RTTI survived it names the classes behind the 12,423 code pointers the
recompiler has to dispatch. Those names are what let the touch layer bind to
the real selection, order and command objects instead of guessing at
addresses.

Usage:
    python tools/recomp_rtti.py docs/re/game.i64 build/recomp/rtti.json
"""
import argparse
import json
import re
from pathlib import Path

import idapro  # Initialize the IDA kernel before importing IDAPython.

import ida_bytes
import ida_funcs
import ida_name
import ida_segment
import idautils

# MSVC type descriptors begin with a vftable pointer, spare field, then the
# decorated name, which always starts with ".?AV" for a class.
TYPE_NAME = re.compile(rb"\.\?A[VU][A-Za-z0-9_@?$]+@@")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("database", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--filter", default="",
                        help="only report classes whose name contains this")
    args = parser.parse_args()

    if idapro.open_database(str(args.database.resolve()), True):
        raise RuntimeError(f"failed to open {args.database}")
    try:
        classes = []
        for ea in idautils.Segments():
            seg = ida_segment.getseg(ea)
            name = ida_segment.get_segm_name(seg)
            if name not in (".rdata", ".data"):
                continue
            data = ida_bytes.get_bytes(seg.start_ea, seg.end_ea - seg.start_ea)
            if not data:
                continue
            for match in TYPE_NAME.finditer(data):
                raw = match.group().decode("ascii", "replace")
                # The type descriptor starts two pointers before the name.
                descriptor = seg.start_ea + match.start() - 8
                demangled = ida_name.demangle_name("??_R0" + raw[1:] + "@8", 0)
                classes.append({
                    "mangled": raw,
                    "name": demangled or raw,
                    "type_descriptor": descriptor,
                })

        # Decorated function names are independently useful: they give exact
        # signatures for anything the touch layer wants to call.
        decorated = []
        for ea in idautils.Functions():
            fname = ida_funcs.get_func_name(ea)
            if not fname or not fname.startswith("?"):
                continue
            decorated.append({
                "ea": ea,
                "mangled": fname,
                "name": ida_name.demangle_name(fname, 0) or fname,
            })

        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(
            {"classes": classes, "functions": decorated}, indent=2),
            encoding="utf-8")

        print(f"RTTI class descriptors : {len(classes)}")
        print(f"decorated functions    : {len(decorated)}")
        needle = args.filter.lower()
        shown = [c for c in classes if needle in c["name"].lower()]
        print(f"\nclasses{' matching ' + args.filter if needle else ''}: {len(shown)}")
        for entry in sorted(shown, key=lambda c: c["name"])[:80]:
            print(f"  {entry['type_descriptor']:#010x}  {entry['name']}")
        print(f"\nwrote {args.output}")
    finally:
        idapro.close_database(False)


if __name__ == "__main__":
    main()
