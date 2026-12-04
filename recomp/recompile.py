"""Drive the x86 -> C recompilation of a whole PE image and report coverage.

Control flow model, per guest function:
  * every branch target inside the function becomes a C label `L_<ea>`
  * direct conditional/unconditional jumps become `goto`
  * computed jumps dispatch on the real computed address through a `switch`
    over the targets IDA resolved, so a stale table entry fails loudly
  * `call` writes the return address to the guest stack and then calls the
    callee's C function; `ret` pops it and returns. That keeps cdecl, stdcall
    and thiscall working with no calling-convention knowledge in the lifter.
  * a jump out of the function is a tail call, routed through the dispatcher.
"""
from __future__ import annotations

import argparse
import json
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import pefile
from capstone import CS_GRP_JUMP, CS_OP_IMM, CS_OP_MEM, CS_OP_REG

from emit import Emitter
from lift import Unsupported


class Recompiler(Emitter):
    # -- control flow -------------------------------------------------------
    def _target_in_function(self, ea: int) -> bool:
        # A label exists only where an instruction was actually decoded. Being
        # inside the function's address range is not sufficient: a chunk can
        # contain embedded data or an instruction boundary the linear decode
        # did not land on, and a goto to a non-existent label will not compile.
        return ea in self._decoded

    def _branch_to(self, ea: int, indent: str = "") -> list[str]:
        if self._target_in_function(ea):
            self._targets.add(ea)
            return [f"{indent}goto L_{ea:08x};"]
        # Tail call into another function: the guest stack already holds the
        # correct return address, so transferring control is enough.
        if ea in self.functions:
            return [f"{indent}fn_{ea:08x}(cpu);", f"{indent}return;"]
        return [f"{indent}recomp_lookup({ea:#x}u)(cpu);", f"{indent}return;"]

    def _jcc(self, insn, ops):
        cond = self.condition(insn.mnemonic[1:])
        if ops[0].type != CS_OP_IMM:
            raise Unsupported(f"indirect {insn.mnemonic}")
        target = ops[0].imm
        body = self._branch_to(target, "  ")
        return [f"if ({cond}) {{"] + body + ["}"]

    def _op_jmp(self, insn, ops):
        op = ops[0]
        if op.type == CS_OP_IMM:
            return self._branch_to(op.imm)
        # Computed jump. Prefer the switch targets IDA resolved for this site.
        info = self.switches.get(insn.address)
        targets = info["targets"] if info else self._code_pointer_targets()
        value = self.operand(insn, op)
        t = self.tmp()
        lines = [f"uint32_t {t} = {value.read};"]
        if targets:
            lines.append(f"switch ({t}) {{")
            for target in targets:
                lines.append(f"case {target:#x}u:")
                lines += self._branch_to(target, "  ")
            lines.append("default: break;")
            lines.append("}")
        # Anything not in the resolved target set is a tail jump to an address
        # only known at run time. The overwhelming case is an import thunk
        # compiled as `jmp [IAT slot]`, whose slot the loader fills with a host
        # thunk address. Reporting here instead of dispatching would reject
        # every such call, so the dispatcher decides, and it reports only if
        # the address really is unknown.
        lines.append(f"recomp_lookup({t})(cpu);")
        lines.append("return;")
        return lines

    def _code_pointer_targets(self) -> list[int]:
        # An unresolved computed jump is almost always a thunk table; fall
        # back to the dispatcher rather than guessing a target set.
        return []

    def _op_call(self, insn, ops):
        op = ops[0]
        ret_addr = insn.address + insn.size
        prologue = self.push32(f"{ret_addr:#x}u")
        if op.type == CS_OP_IMM:
            target = op.imm
            if target in self.functions:
                return prologue + [f"fn_{target:08x}(cpu);"]
            if self._target_in_function(target):
                # A relative call to a local subroutine (e.g. an MSVC cleanup
                # funclet) need not have a relocation or a stored code pointer.
                # Enter a fresh host call frame at its label: a goto would let
                # the funclet's ret return from the *caller* as well.
                self._local_calls.add(target)
                return prologue + [f"fn_{self._fn_ea:08x}_body(cpu, {target:#010x}u);"]
            return prologue + [f"recomp_lookup({target:#x}u)(cpu);"]
        # call [IAT slot] -> the Win32/D3D9 implementation for that import.
        if op.type == CS_OP_MEM and not op.mem.base and not op.mem.index:
            slot = op.mem.disp & 0xFFFFFFFF
            imported = self.import_slots.get(slot)
            if imported is not None:
                self.import_uses[(imported["module"], imported["name"])] += 1
                return prologue + [f"{self.import_symbol(imported)}(cpu);"]
        # The target is computed before the return address is pushed, so an
        # esp-relative operand such as `call [esp+8]` must be read first.
        value = self.operand(insn, op)
        t = self.tmp()
        return ([f"uint32_t {t} = {value.read};"] + prologue +
                [f"recomp_call_indirect(cpu, {t});"])

    @staticmethod
    def import_symbol(imported: dict) -> str:
        # Must match gen_imports.symbol and gen_modules.symbol.
        module = imported["module"].lower().replace(".dll", "").replace(".", "_")
        name = imported["name"]
        if name.startswith("__imp_"):      # IDA's name for some ordinal imports
            name = name[len("__imp_"):]
        name = "".join(c if c.isalnum() or c == "_" else "_" for c in name)
        return f"imp_{module}__{name}"

    def _op_ret(self, insn, ops):
        purge = ops[0].imm if ops else 0
        return [f"cpu->esp += {4 + purge}u;", "return;"]

    _op_retn = _op_ret

    def _op_int3(self, insn, ops):
        return [f"recomp_breakpoint(cpu, {insn.address:#x}u);"]

    def _op_ud2(self, insn, ops):
        return [f"recomp_unresolved({insn.address:#x}u, \"ud2\");"]

    # -- function emission --------------------------------------------------
    def emit_function(self, fn: dict) -> tuple[str, int, int]:
        """Returns (C source, instructions lifted, instructions failed)."""
        self.begin_function()
        self._chunks = fn["chunks"]
        self._targets = set()
        self._decoded: set[int] = set()
        ea = self._fn_ea = fn["ea"]
        self._local_calls: set[int] = set()

        # Pass 1: decode every chunk so the set of label addresses is known
        # before any branch is translated.
        instructions = []
        for chunk in fn["chunks"]:
            data = self.code_at(chunk["start"], chunk["end"] - chunk["start"])
            instructions.extend(self.md.disasm(data, chunk["start"]))
        self._decoded = {insn.address for insn in instructions}

        # Pass 2: translate.
        decoded: list[tuple[int, object, list[str] | None, str | None]] = []
        lifted = failed = 0
        for insn in instructions:
            try:
                stmts = self.translate(insn, ea)
                lifted += 1
            except Unsupported as exc:
                key = str(exc)
                self.unsupported[key] = self.unsupported.get(key, 0) + 1
                stmts = None
                failed += 1
            decoded.append((insn.address, insn, stmts,
                            f"{insn.mnemonic} {insn.op_str}".strip()))

        body: list[str] = []
        for addr, insn, stmts, text in decoded:
            body.append(f"L_{addr:08x}: /* {text} */ ;")
            if stmts is None:
                body.append(f"  recomp_not_lifted(cpu, {addr:#x}u, \"{text}\");")
            else:
                body.extend(f"  {s}" for s in stmts)

        name = fn["name"]
        header = [f"/* {name}  {ea:#x}..{fn['end']:#x}  {fn['size']} bytes */"]

        # Addresses inside this function that the image stores as pointers,
        # which something will call indirectly. MSVC x86 exception handling
        # does exactly this with its filter and handler funclets. Such a call
        # has to enter the body partway through, so the body takes an entry
        # address and jumps to the matching label.
        requested = set(self.mid_entries.get(ea, ()))
        entries = sorted(requested & self._decoded)
        # A stored pointer that does not land on a decoded instruction boundary
        # gets no wrapper, because there is no label to enter at. Record it so
        # the dispatcher never references a wrapper that was not emitted.
        self.dropped_entries.extend(sorted(requested - self._decoded))
        for address in entries:
            self.emitted_entries[address] = f"fn_{ea:08x}__at_{address:08x}"

        # Direct local calls also need cases in the body, but unlike a
        # stored pointer they need no public wrapper or dispatch-table slot.
        body_entries = sorted(self._local_calls.union(entries))
        if not body_entries:
            source = header + [f"void fn_{ea:08x}(Cpu *cpu) {{"] + body + ["}"]
            return "\n".join(source) + "\n", lifted, failed

        dispatch = [f"static void fn_{ea:08x}_body(Cpu *cpu, uint32_t entry) {{",
                    "  switch (entry) {",
                    "  case 0u: break;"]
        for address in body_entries:
            dispatch.append(f"  case {address:#010x}u: goto L_{address:08x};")
        dispatch += [f'  default: recomp_unresolved(entry, "entry into '
                     f'fn_{ea:08x}");',
                     "  }"]

        source = header + dispatch + body + ["}", ""]
        source += [f"void fn_{ea:08x}(Cpu *cpu) {{ fn_{ea:08x}_body(cpu, 0u); }}"]
        for address in entries:
            source.append(
                f"void fn_{ea:08x}__at_{address:08x}(Cpu *cpu) "
                f"{{ fn_{ea:08x}_body(cpu, {address:#010x}u); }}")
        return "\n".join(source) + "\n", lifted, failed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path, help="JSON from tools/recomp_export.py")
    parser.add_argument("pe", type=Path, help="the original PE")
    parser.add_argument("--out", type=Path, help="directory for generated C")
    parser.add_argument("--limit", type=int, default=0,
                        help="only process the first N functions")
    parser.add_argument("--report", type=Path, help="write a JSON coverage report")
    parser.add_argument("--entries", type=Path,
                        help="entrypoints.json from recomp/gen_entrypoints.py, "
                             "giving the mid-function addresses that need an "
                             "entry point of their own")
    parser.add_argument("--prefix", default="game",
                        help="shard file name prefix; each image lifted into the "
                             "same program needs its own, because objects are "
                             "named after their sources")
    args = parser.parse_args()

    image = json.loads(args.image.read_text(encoding="utf-8"))
    pe = pefile.PE(str(args.pe), fast_load=True)
    rc = Recompiler(image, pe)
    rc.import_uses = Counter()

    rc.mid_entries = {}
    rc.emitted_entries = {}
    rc.dropped_entries = []
    if args.entries:
        payload = json.loads(args.entries.read_text(encoding="utf-8"))
        rc.mid_entries = {int(owner, 16): [int(a, 16) for a in addresses]
                          for owner, addresses in payload["mid_function"].items()}
        print(f"mid-function entries: "
              f"{sum(len(v) for v in rc.mid_entries.values()):,} in "
              f"{len(rc.mid_entries):,} functions")

    functions = sorted(image["functions"], key=lambda f: f["ea"])
    if args.limit:
        functions = functions[:args.limit]

    total_lifted = total_failed = 0
    ok_functions = 0
    sources: list[str] = []
    for fn in functions:
        if fn["size"] == 0:
            continue
        try:
            source, lifted, failed = rc.emit_function(fn)
        except Unsupported as exc:
            rc.unsupported[f"function: {exc}"] = rc.unsupported.get(f"function: {exc}", 0) + 1
            continue
        total_lifted += lifted
        total_failed += failed
        if failed == 0:
            ok_functions += 1
        if args.out:
            sources.append(source)

    if args.out:
        args.out.mkdir(parents=True, exist_ok=True)
        # Shard so no single translation unit is unreasonably large.
        shard_size = 500
        for index in range(0, len(sources), shard_size):
            shard = sources[index:index + shard_size]
            path = args.out / f"{args.prefix}_{index // shard_size:04d}.c"
            text = '#include "recomp_runtime.h"\n\n' + "\n".join(shard)
            # Leave identical shards alone so the ARM build only recompiles
            # functions affected by a change to the lifter.
            if not path.is_file() or path.read_text(encoding="utf-8") != text:
                path.write_text(text, encoding="utf-8")
        # The authoritative list of mid-function wrappers that exist in the
        # generated C. gen_dispatch.py builds its table from this, never from
        # the requested set, so the two cannot disagree.
        (args.out / "emitted_entries.json").write_text(json.dumps({
            "entries": {f"{a:#010x}": n for a, n in sorted(rc.emitted_entries.items())},
            "dropped": [f"{a:#010x}" for a in sorted(rc.dropped_entries)],
        }, indent=2), encoding="utf-8")
        print(f"mid-function wrappers emitted: {len(rc.emitted_entries):,}, "
              f"dropped (not on an instruction boundary): {len(rc.dropped_entries):,}")

    total = total_lifted + total_failed
    pct = 100.0 * total_lifted / total if total else 0.0
    print(f"functions processed : {len(functions):,}")
    print(f"fully lifted        : {ok_functions:,} "
          f"({100.0 * ok_functions / max(1, len(functions)):.1f}%)")
    print(f"instructions        : {total:,}")
    print(f"lifted              : {total_lifted:,} ({pct:.2f}%)")
    print(f"not lifted          : {total_failed:,}")
    print(f"imports referenced  : {len(rc.import_uses):,}")
    print("\ntop unsupported opcodes:")
    for key, count in sorted(rc.unsupported.items(), key=lambda kv: -kv[1])[:30]:
        print(f"  {count:>8,}  {key}")

    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps({
            "functions": len(functions),
            "fully_lifted": ok_functions,
            "instructions": total,
            "lifted": total_lifted,
            "failed": total_failed,
            "unsupported": rc.unsupported,
            "mnemonics": rc.stats,
            "imports": {f"{m}!{n}": c for (m, n), c in rc.import_uses.items()},
        }, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
