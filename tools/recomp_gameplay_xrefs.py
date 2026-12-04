"""Locate gameplay command, selection and order entry points in a local IDA database.

Native touch control calls the game's own command path instead of synthesizing
mouse input, so the port needs the addresses of:
  * the command dispatcher fed by the Interface KEY table (key -> command id)
  * the selection set and the code that mutates it
  * the order-issue routine that gives a selected unit a target

This dumps every string whose text belongs to that vocabulary together with
the functions referencing it, so candidates can be confirmed by reading them.

Usage:
    python tools/recomp_gameplay_xrefs.py docs/re/game.i64 build/recomp/gameplay.json
"""
import argparse
import json
from collections import defaultdict
from pathlib import Path

import idapro  # Initialize the IDA kernel before importing IDAPython.

import ida_funcs
import ida_hexrays
import ida_nalt
import idautils

# Vocabulary chosen to hit command plumbing rather than asset or render code.
VOCABULARY = (
    "command", "order", "select", "attack", "patrol", "stance", "formation",
    "move", "stop", "hold", "guard", "garrison", "rally", "waypoint",
    "build", "place", "train", "queue", "research", "upgrade", "technique",
    "battlegear", "battle_gear", "spell", "ability", "cast",
    "hotkey", "keybind", "key_bind", "accel", "bind",
    "cursor", "click", "mouse", "drag", "rubber", "marquee",
    "minimap", "camera", "scroll", "zoom",
    "peasant", "worker", "gather", "harvest", "rice", "water",
    "group", "control_group", "idle", "unit",
)


def decompile(ea):
    try:
        return str(ida_hexrays.decompile(ea))
    except Exception as exc:  # DecompilationFailure and kernel errors alike
        return f"<decompilation failed: {exc}>"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("database", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--decompile", type=int, default=0,
                        help="decompile the N most-referenced candidates")
    args = parser.parse_args()

    if idapro.open_database(str(args.database.resolve()), True):
        raise RuntimeError(f"failed to open {args.database}")
    try:
        strings = idautils.Strings()
        strings.setup(strtypes=[ida_nalt.STRTYPE_C, ida_nalt.STRTYPE_C_16])

        hits = []
        # function ea -> set of matched strings, to rank candidates
        by_function = defaultdict(set)

        for item in strings:
            text = str(item)
            lowered = text.lower()
            if not any(word in lowered for word in VOCABULARY):
                continue
            if len(text) > 160:
                continue
            refs = []
            for ref in idautils.XrefsTo(item.ea):
                fn = ida_funcs.get_func(ref.frm)
                if fn is None:
                    continue
                refs.append({"ea": ref.frm, "function": fn.start_ea,
                             "name": ida_funcs.get_func_name(fn.start_ea)})
                by_function[fn.start_ea].add(text)
            if refs:
                hits.append({"text": text, "ea": item.ea, "refs": refs})

        ranked = sorted(by_function.items(), key=lambda kv: -len(kv[1]))
        candidates = [{
            "function": ea,
            "name": ida_funcs.get_func_name(ea),
            "match_count": len(words),
            "matches": sorted(words)[:40],
        } for ea, words in ranked]

        routines = {}
        if args.decompile and ida_hexrays.init_hexrays_plugin():
            for entry in candidates[:args.decompile]:
                routines[hex(entry["function"])] = decompile(entry["function"])

        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps({
            "strings": hits,
            "candidates": candidates,
            "routines": routines,
        }, indent=2), encoding="utf-8")

        print(f"matched strings : {len(hits)}")
        print(f"candidate funcs : {len(candidates)}")
        print(f"decompiled      : {len(routines)}")
        print("\ntop candidates by distinct matched strings:")
        for entry in candidates[:25]:
            sample = ", ".join(entry["matches"][:5])
            print(f"  {entry['function']:#010x} {entry['match_count']:>4}  "
                  f"{entry['name'][:32]:<32} {sample[:90]}")
        print(f"\nwrote {args.output}")
    finally:
        idapro.close_database(False)


if __name__ == "__main__":
    main()
