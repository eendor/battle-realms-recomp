"""Executes lifted SSE/SSE2, string, atomic and bit-count instructions.

Each case is encoded as x86 machine code, translated by the real emitter,
compiled with the host C compiler against the runtime's x86_state.h and flag
code, run, and compared with a Python model of the instruction. The models
use Python integers, so they are free of the C promotion and signedness rules
the generated code has to get right.
"""
from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "recomp"))
try:
    from recompile import Recompiler
except ModuleNotFoundError as exc:
    if exc.name not in {"capstone", "pefile"}:
        raise
    Recompiler = None

CC = shutil.which("gcc") or shutil.which("clang")
GUEST = 0x1000          # guest address of the scratch memory block
ESP = 0x1800
FLAG_CF, FLAG_ZF, FLAG_DF = 0x1, 0x40, 0x400


# ---------------------------------------------------------------------------
# Lane models
# ---------------------------------------------------------------------------
def lanes(data: bytes, width: int, signed: bool = False) -> list[int]:
    return [int.from_bytes(data[i:i + width], "little", signed=signed)
            for i in range(0, 16, width)]


def join(values, width: int) -> bytes:
    mask = (1 << (8 * width)) - 1
    return b"".join((v & mask).to_bytes(width, "little") for v in values)


def clamp(v: int, lo: int, hi: int) -> int:
    return max(lo, min(hi, v))


def lanewise(width, signed, fn):
    return lambda a, b: join([fn(x, y) for x, y in
                              zip(lanes(a, width, signed), lanes(b, width, signed))], width)


def interleave(width, high):
    def model(a, b):
        la, lb = lanes(a, width), lanes(b, width)
        half = len(la) // 2
        start = half if high else 0
        out = []
        for k in range(half):
            out += [la[start + k], lb[start + k]]
        return join(out, width)
    return model


def pack(src_width, lo, hi, dst_width):
    return lambda a, b: join([clamp(v, lo, hi) for v in
                              lanes(a, src_width, True) + lanes(b, src_width, True)], dst_width)


def pmaddwd(a, b):
    sa, sb = lanes(a, 2, True), lanes(b, 2, True)
    return join([sa[2 * k] * sb[2 * k] + sa[2 * k + 1] * sb[2 * k + 1] for k in range(4)], 4)


def pmuludq(a, b):
    ua, ub = lanes(a, 4), lanes(b, 4)
    return join([ua[0] * ub[0], ua[2] * ub[2]], 8)


def psadbw(a, b):
    ua, ub = lanes(a, 1), lanes(b, 1)
    return join([sum(abs(x - y) for x, y in zip(ua[h:h + 8], ub[h:h + 8])) for h in (0, 8)], 8)


def f32(data: bytes) -> list[float]:
    return list(struct.unpack("<4f", data))


def from_f32(values) -> bytes:
    return struct.pack("<4f", *values)


def f64(data: bytes) -> list[float]:
    return list(struct.unpack("<2d", data))


def from_f64(values) -> bytes:
    return struct.pack("<2d", *values)


def float_minmax(unpack, repack, greater):
    def model(a, b):
        out = []
        for x, y in zip(unpack(a), unpack(b)):
            # The first operand only when the compare holds; NaN compares false.
            out.append(x if ((x > y) if greater else (x < y)) else y)
        return repack(out)
    return model


# mnemonic -> (encoding with xmm0, xmm1 operands, model)
BINARY = {
    "paddb": ("660ffcc1", lanewise(1, False, lambda x, y: x + y)),
    "paddw": ("660ffdc1", lanewise(2, False, lambda x, y: x + y)),
    "paddd": ("660ffec1", lanewise(4, False, lambda x, y: x + y)),
    "paddq": ("660fd4c1", lambda a, b: join([x + y for x, y in zip(
        [int.from_bytes(a[:8], "little"), int.from_bytes(a[8:], "little")],
        [int.from_bytes(b[:8], "little"), int.from_bytes(b[8:], "little")])], 8)),
    "psubb": ("660ff8c1", lanewise(1, False, lambda x, y: x - y)),
    "psubw": ("660ff9c1", lanewise(2, False, lambda x, y: x - y)),
    "psubd": ("660ffac1", lanewise(4, False, lambda x, y: x - y)),
    "paddsb": ("660fecc1", lanewise(1, True, lambda x, y: clamp(x + y, -128, 127))),
    "paddsw": ("660fedc1", lanewise(2, True, lambda x, y: clamp(x + y, -32768, 32767))),
    "psubsb": ("660fe8c1", lanewise(1, True, lambda x, y: clamp(x - y, -128, 127))),
    "psubsw": ("660fe9c1", lanewise(2, True, lambda x, y: clamp(x - y, -32768, 32767))),
    "paddusb": ("660fdcc1", lanewise(1, False, lambda x, y: clamp(x + y, 0, 255))),
    "paddusw": ("660fddc1", lanewise(2, False, lambda x, y: clamp(x + y, 0, 65535))),
    "psubusb": ("660fd8c1", lanewise(1, False, lambda x, y: clamp(x - y, 0, 255))),
    "psubusw": ("660fd9c1", lanewise(2, False, lambda x, y: clamp(x - y, 0, 65535))),
    "pavgb": ("660fe0c1", lanewise(1, False, lambda x, y: (x + y + 1) >> 1)),
    "pavgw": ("660fe3c1", lanewise(2, False, lambda x, y: (x + y + 1) >> 1)),
    "pminub": ("660fdac1", lanewise(1, False, min)),
    "pmaxub": ("660fdec1", lanewise(1, False, max)),
    "pminsw": ("660feac1", lanewise(2, True, min)),
    "pmaxsw": ("660feec1", lanewise(2, True, max)),
    "pcmpgtb": ("660f64c1", lanewise(1, True, lambda x, y: -1 if x > y else 0)),
    "pcmpgtw": ("660f65c1", lanewise(2, True, lambda x, y: -1 if x > y else 0)),
    "pcmpgtd": ("660f66c1", lanewise(4, True, lambda x, y: -1 if x > y else 0)),
    "pcmpeqb": ("660f74c1", lanewise(1, False, lambda x, y: -1 if x == y else 0)),
    "pcmpeqw": ("660f75c1", lanewise(2, False, lambda x, y: -1 if x == y else 0)),
    "pcmpeqd": ("660f76c1", lanewise(4, False, lambda x, y: -1 if x == y else 0)),
    "pmullw": ("660fd5c1", lanewise(2, True, lambda x, y: x * y)),
    "pmulhw": ("660fe5c1", lanewise(2, True, lambda x, y: (x * y) >> 16)),
    "pmulhuw": ("660fe4c1", lanewise(2, False, lambda x, y: (x * y) >> 16)),
    "pmuludq": ("660ff4c1", pmuludq),
    "pmaddwd": ("660ff5c1", pmaddwd),
    "psadbw": ("660ff6c1", psadbw),
    "packsswb": ("660f63c1", pack(2, -128, 127, 1)),
    "packuswb": ("660f67c1", pack(2, 0, 255, 1)),
    "packssdw": ("660f6bc1", pack(4, -32768, 32767, 2)),
    "punpcklbw": ("660f60c1", interleave(1, False)),
    "punpcklwd": ("660f61c1", interleave(2, False)),
    "punpckldq": ("660f62c1", interleave(4, False)),
    "punpckhbw": ("660f68c1", interleave(1, True)),
    "punpckhwd": ("660f69c1", interleave(2, True)),
    "punpckhdq": ("660f6ac1", interleave(4, True)),
    "punpcklqdq": ("660f6cc1", interleave(8, False)),
    "punpckhqdq": ("660f6dc1", interleave(8, True)),
    "unpcklps": ("0f14c1", interleave(4, False)),
    "unpckhps": ("0f15c1", interleave(4, True)),
}

FLOAT_BINARY = {
    "maxps": ("0f5fc1", float_minmax(f32, from_f32, True)),
    "minps": ("0f5dc1", float_minmax(f32, from_f32, False)),
    "maxpd": ("660f5fc1", float_minmax(f64, from_f64, True)),
    "minpd": ("660f5dc1", float_minmax(f64, from_f64, False)),
}

# Shifts: (encoding prefix for "xmm0, imm8" or "xmm0, xmm1", lane width, kind)
SHIFT_IMM = {
    "psrlw": ("660f71d0", 2, "logical_right"), "psraw": ("660f71e0", 2, "arithmetic"),
    "psllw": ("660f71f0", 2, "left"), "psrld": ("660f72d0", 4, "logical_right"),
    "psrad": ("660f72e0", 4, "arithmetic"), "pslld": ("660f72f0", 4, "left"),
    "psrlq": ("660f73d0", 8, "logical_right"), "psllq": ("660f73f0", 8, "left"),
}
SHIFT_XMM = {
    "psrlw": "660fd1c1", "psraw": "660fe1c1", "psllw": "660ff1c1",
    "psrld": "660fd2c1", "psrad": "660fe2c1", "pslld": "660ff2c1",
    "psrlq": "660fd3c1", "psllq": "660ff3c1",
}


def shift_model(a: bytes, width: int, kind: str, count: int) -> bytes:
    bits = 8 * width
    if width == 8:
        values = [int.from_bytes(a[:8], "little", signed=kind == "arithmetic"),
                  int.from_bytes(a[8:], "little", signed=kind == "arithmetic")]
    else:
        values = lanes(a, width, signed=kind == "arithmetic")
    if kind == "arithmetic":
        out = [v >> min(count, bits - 1) for v in values]
    elif count >= bits:
        out = [0] * len(values)
    elif kind == "left":
        out = [v << count for v in values]
    else:
        out = [v >> count for v in values]
    return join(out, width)


# ---------------------------------------------------------------------------
# Harness
# ---------------------------------------------------------------------------
@dataclass
class Case:
    name: str
    code: bytes
    xmm0: bytes = bytes(16)
    xmm1: bytes = bytes(16)
    regs: dict = field(default_factory=dict)
    memory: bytes = b""            # placed at GUEST, where esi points
    flags: int = 0                 # eager flags (DF, ZF, ...)
    st0: float | None = None
    st1: float | None = None
    expect: dict = field(default_factory=dict)


REGISTERS = ("eax", "ecx", "edx", "ebx", "esp", "esi", "edi")


def c_bytes(data: bytes) -> str:
    return "(const uint8_t[]){" + ",".join(f"0x{b:02x}" for b in data) + "}"


HARNESS_PRELUDE = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_runtime.h"

static uint8_t memory[0x2000];

_Noreturn void recomp_unresolved(uint32_t address, const char *context) {
    printf("unresolved %08x %s\n", address, context);
    exit(2);
}

static void report(int n, Cpu *cpu) {
    printf("%d", n);
    for (int r = 0; r < 2; ++r) {
        printf(" ");
        for (int i = 0; i < 16; ++i) printf("%02x", cpu->xmm[r].u8[i]);
    }
    printf(" %08x %08x %08x %08x %08x %08x %08x %08x %u ", cpu->eax, cpu->ecx, cpu->edx,
           cpu->ebx, cpu->esp, cpu->esi, cpu->edi, recomp_flags_read(cpu), cpu->st_top);
    for (int i = 0; i < 64; ++i) printf("%02x", memory[i]);
    printf(" %.17g %.17g\n", cpu->st[cpu->st_top], cpu->st[(cpu->st_top + 1) & 7]);
}
"""


@unittest.skipIf(Recompiler is None, "the recompiler needs capstone and pefile")
@unittest.skipIf(CC is None, "no host C compiler")
class LiftedInstructionSemantics(unittest.TestCase):
    @classmethod
    def lift(cls, code: bytes) -> list[str]:
        section = type("S", (), {"VirtualAddress": 0x1000, "Misc_VirtualSize": len(code),
                                 "get_data": lambda self: code})()
        pe = type("P", (), {"OPTIONAL_HEADER": type("O", (), {"ImageBase": 0x400000})(),
                            "sections": [section]})()
        rc = Recompiler({"functions": [], "imports": [], "switches": []}, pe)
        rc.begin_function()
        insn = next(rc.md.disasm(code, 0x401000))
        if insn.size != len(code):
            raise AssertionError(f"{code.hex()} decodes as {insn.mnemonic} {insn.op_str}"
                                 f" of {insn.size} bytes")
        return rc.translate(insn, 0x401000)

    @classmethod
    def run_cases(cls, cases: list[Case]) -> dict[str, dict]:
        lines = [HARNESS_PRELUDE]
        main = ["int main(void) {", "  recomp_mem_base = memory - 0x1000;", "  Cpu cpu;"]
        for n, case in enumerate(cases):
            body = cls.lift(case.code)
            lines.append(f"static void case_{n}(Cpu *cpu) {{ /* {case.name} */")
            lines += [f"  {s}" for s in body]
            lines.append("}")
            main += ["  memset(&cpu, 0, sizeof cpu); memset(memory, 0, sizeof memory);",
                     f"  cpu.esi = {GUEST:#x}u; cpu.esp = {ESP:#x}u;",
                     f"  memcpy(&cpu.xmm[0], {c_bytes(case.xmm0)}, 16);",
                     f"  memcpy(&cpu.xmm[1], {c_bytes(case.xmm1)}, 16);",
                     f"  cpu.flags_op = FLAGS_NONE; cpu.flags_eager = {case.flags:#x}u;"]
            for reg, value in case.regs.items():
                main.append(f"  cpu.{reg} = {value & 0xFFFFFFFF:#x}u;")
            if case.memory:
                main.append(f"  memcpy(memory, {c_bytes(case.memory)}, {len(case.memory)});")
            if case.st0 is not None:
                main.append(f"  cpu.st_top = 7; cpu.st[7] = {case.st0.hex()};"
                            " cpu.fpu_control = 0x037f;")
            if case.st1 is not None:
                main.append(f"  cpu.st[(cpu.st_top + 1) & 7] = {case.st1.hex()};")
            main.append(f"  case_{n}(&cpu); report({n}, &cpu);")
        main += ["  return 0;", "}"]
        source = "\n".join(lines + main) + "\n"

        with tempfile.TemporaryDirectory() as work:
            work = Path(work)
            # The generated tables are not needed by these instructions.
            (work / "recomp_functions.h").write_text("#pragma once\n")
            (work / "recomp_imports.h").write_text("#pragma once\n")
            (work / "harness.c").write_text(source)
            exe = work / "harness.exe"
            build = subprocess.run(
                [CC, "-std=gnu11", "-O1", "-fwrapv", "-fno-strict-aliasing", "-w",
                 f"-I{work}", f"-I{ROOT / 'recomp' / 'runtime'}", str(work / "harness.c"),
                 str(ROOT / "recomp" / "runtime" / "x86_flags.c"),
                 str(ROOT / "recomp" / "runtime" / "guest_atomic.c"), "-o", str(exe)],
                capture_output=True, text=True)
            if build.returncode != 0:
                raise AssertionError(build.stderr[-4000:])
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
            if run.returncode != 0:
                raise AssertionError(run.stdout[-2000:] + run.stderr[-2000:])

        results = {}
        for line in run.stdout.splitlines():
            parts = line.split()
            n = int(parts[0])
            regs = [int(v, 16) for v in parts[3:11]]
            results[cases[n].name] = {
                "xmm0": bytes.fromhex(parts[1]), "xmm1": bytes.fromhex(parts[2]),
                **dict(zip(REGISTERS, regs[:7])), "eflags": regs[7],
                "st_top": int(parts[11]), "memory": bytes.fromhex(parts[12]),
                "st0": float(parts[13]), "st1": float(parts[14]),
            }
        return results

    def check(self, cases: list[Case]):
        results = self.run_cases(cases)
        for case in cases:
            with self.subTest(case.name):
                got = results[case.name]
                for key, want in case.expect.items():
                    if key == "zf":
                        self.assertEqual(bool(got["eflags"] & FLAG_ZF), want, key)
                    elif key == "cf":
                        self.assertEqual(bool(got["eflags"] & FLAG_CF), want, key)
                    elif key == "memory":
                        self.assertEqual(got["memory"][:len(want)].hex(), want.hex(), key)
                    elif isinstance(want, bytes):
                        self.assertEqual(got[key].hex(), want.hex(), key)
                    elif isinstance(want, float):
                        self.assertEqual(got[key], want, key)
                    else:
                        self.assertEqual(got[key], want & 0xFFFFFFFF, key)

    # -- operand patterns ---------------------------------------------------
    EDGE_WORDS = [0x0000, 0x0001, 0x7FFF, 0x8000, 0xFFFF, 0x00FF, 0xFF00, 0x8001]

    @classmethod
    def vectors(cls) -> list[tuple[bytes, bytes]]:
        rng = random.Random(0x5EED)
        pairs = [(bytes(rng.randrange(256) for _ in range(16)),
                  bytes(rng.randrange(256) for _ in range(16))) for _ in range(6)]
        edge = join(cls.EDGE_WORDS, 2)
        pairs.append((edge, edge[::-1]))
        pairs.append((edge, edge))
        pairs.append((join([0x80000000, 0x7FFFFFFF, 0xFFFFFFFF, 0], 4),
                      join([0x7FFFFFFF, 0x80000000, 0, 0xFFFFFFFF], 4)))
        return pairs

    def test_packed_integer(self):
        cases = []
        for name, (encoding, model) in BINARY.items():
            for i, (a, b) in enumerate(self.vectors()):
                cases.append(Case(f"{name}#{i}", bytes.fromhex(encoding), xmm0=a, xmm1=b,
                                  expect={"xmm0": model(a, b), "xmm1": b}))
        self.check(cases)

    def test_same_register_source(self):
        # pmaddwd xmm0, xmm0 and punpckhbw xmm0, xmm0 read the destination twice.
        a = self.vectors()[0][0]
        self.check([
            Case("pmaddwd self", bytes.fromhex("660ff5c0"), xmm0=a, expect={"xmm0": pmaddwd(a, a)}),
            Case("punpckhbw self", bytes.fromhex("660f68c0"), xmm0=a,
                 expect={"xmm0": interleave(1, True)(a, a)}),
            Case("packssdw self", bytes.fromhex("660f6bc0"), xmm0=a,
                 expect={"xmm0": pack(4, -32768, 32767, 2)(a, a)}),
        ])

    def test_memory_sources(self):
        a, b = self.vectors()[1]
        shuffle = [0x1B, 0x4E, 0xE4]
        cases = []
        for imm in shuffle:
            la, lb = lanes(a, 4), lanes(b, 4)
            want = join([la[imm & 3], la[(imm >> 2) & 3], lb[(imm >> 4) & 3], lb[(imm >> 6) & 3]], 4)
            # shufps xmm0, [esi], imm
            cases.append(Case(f"shufps mem {imm:#x}", bytes.fromhex("0fc606") + bytes([imm]),
                              xmm0=a, memory=b, expect={"xmm0": want}))
        cases.append(Case("unpcklps mem", bytes.fromhex("0f1406"), xmm0=a, memory=b,
                          expect={"xmm0": interleave(4, False)(a, b)}))
        cases.append(Case("punpckhwd mem", bytes.fromhex("660f6906"), xmm0=a, memory=b,
                          expect={"xmm0": interleave(2, True)(a, b)}))
        cases.append(Case("pmaddwd mem", bytes.fromhex("660ff506"), xmm0=a, memory=b,
                          expect={"xmm0": pmaddwd(a, b)}))
        self.check(cases)

    def test_byte_alignment_and_insertion(self):
        a, b = bytes(range(16)), bytes(range(16, 32))
        cases = []
        for shift in (0, 1, 4, 8, 12, 15, 16, 31, 32, 255):
            want = ((b + a + bytes(256))[shift:shift + 16]).ljust(16, b"\x00")
            cases.append(Case(f"palignr reg {shift}", bytes.fromhex("660f3a0fc1") + bytes([shift]),
                              xmm0=a, xmm1=b, expect={"xmm0": want, "xmm1": b}))
            cases.append(Case(f"palignr mem {shift}", bytes.fromhex("660f3a0f06") + bytes([shift]),
                              xmm0=a, memory=b, expect={"xmm0": want}))
        cases.append(Case("palignr alias", bytes.fromhex("660f3a0fc008"), xmm0=a,
                          expect={"xmm0": (a + a)[8:24]}))
        for lane in (0, 7, 15, 31):
            want = bytearray(a)
            want[lane & 15] = 0xBC
            cases.append(Case(f"pinsrb reg {lane}", bytes.fromhex("660f3a20c1") + bytes([lane]),
                              xmm0=a, regs={"ecx": 0x123456BC}, expect={"xmm0": bytes(want)}))
            cases.append(Case(f"pinsrb mem {lane}", bytes.fromhex("660f3a2006") + bytes([lane]),
                              xmm0=a, memory=b"\xbc", expect={"xmm0": bytes(want)}))
        self.check(cases)

    def test_x87_arithmetic_operand_order(self):
        # Start with ST(0)=8 and ST(1)=2. The explicit destination and the
        # direction of subtraction/division vary independently.
        cases = []
        for encoding, top, other in (
                ("d8e1", 6.0, 2.0), ("d8e9", -6.0, 2.0),
                ("d8f1", 4.0, 2.0), ("d8f9", 0.25, 2.0),
                ("dce1", 8.0, 6.0), ("dce9", 8.0, -6.0),
                ("dcf1", 8.0, 4.0), ("dcf9", 8.0, 0.25),
                ("dcc1", 8.0, 10.0), ("dcc9", 8.0, 16.0)):
            cases.append(Case(encoding, bytes.fromhex(encoding), st0=8.0, st1=2.0,
                              expect={"st_top": 7, "st0": top, "st1": other}))
        for encoding, top in (("dee1", 6.0), ("dee9", -6.0),
                              ("def1", 4.0), ("def9", 0.25),
                              ("dec1", 10.0), ("dec9", 16.0)):
            cases.append(Case(encoding, bytes.fromhex(encoding), st0=8.0, st1=2.0,
                              expect={"st_top": 0, "st0": top}))
        # The perspective setup uses FDIVRP after FLD1 to compute cot(fov/2).
        cases.append(Case("projection reciprocal", bytes.fromhex("def1"),
                          st0=1.0, st1=0.16875, expect={"st_top": 0, "st0": 1 / 0.16875}))
        for opcode, value in ((0x26, 6.0), (0x2e, -6.0), (0x36, 4.0), (0x3e, 0.25)):
            for prefix, fmt in ((0xd8, "<f"), (0xdc, "<d")):
                code = bytes((prefix, opcode))
                cases.append(Case(code.hex(), code, memory=struct.pack(fmt, 2.0),
                                  st0=8.0, st1=3.0,
                                  expect={"st_top": 7, "st0": value, "st1": 3.0}))
        self.check(cases)

    def test_x87_exchange(self):
        # Capstone reports "fxch st(i)" as st(0), st(i). The CRT's fmod
        # depends on this swap before FPREM; a no-op made fmod(x, 4) == 4.
        self.check([
            Case("fxch st(1)", bytes.fromhex("d9c9"), st0=8.0, st1=2.0,
                 expect={"st_top": 7, "st0": 2.0, "st1": 8.0}),
            Case("fxch st(0)", bytes.fromhex("d9c8"), st0=8.0, st1=2.0,
                 expect={"st_top": 7, "st0": 8.0, "st1": 2.0}),
        ])

    def test_scalar_carry_and_borrow(self):
        # Include equal operands with a carry/borrow in, narrow operands with
        # unrelated high bits, and producers that preserve or clear carry.
        cases = []
        for size, prefix, wide in ((8, b"", 0), (16, b"\x66", 1), (32, b"", 1)):
            mask = (1 << size) - 1
            for a, b in ((0, 0), (mask, mask), (mask, 1), (1, mask),
                         (mask, 0), (0, mask)):
                regs = {"eax": a | (0xa1b2c3d4 & ~mask), "ecx": b | (0x17293b4d & ~mask)}
                for carry in (0, 1):
                    for name, opcode, want in (
                            ("add", 0x00, a + b > mask),
                            ("adc", 0x10, a + b + carry > mask),
                            ("sub", 0x28, a < b),
                            ("sbb", 0x18, a < b + carry),
                            ("cmp", 0x38, a < b),
                            ("xor", 0x30, False)):
                        code = prefix + bytes((opcode + wide, 0xc8))
                        cases.append(Case(f"{name}{size} {a} {b} {carry}", code, regs=regs,
                                          flags=carry, expect={"cf": want}))
                    for name, opcode, modrm, want in (
                            ("inc", 0xfe, 0xc0, bool(carry)),
                            ("dec", 0xfe, 0xc8, bool(carry)),
                            ("neg", 0xf6, 0xd8, a != 0),
                            ("mul", 0xf6, 0xe1, a * b > mask),
                            ("shl", 0xd0, 0xe0, bool(a & (1 << (size - 1)))),
                            ("shr", 0xd0, 0xe8, bool(a & 1)),
                            ("sar", 0xd0, 0xf8, bool(a & 1))):
                        if name == "mul" and size != 32:
                            continue  # Only the 32-bit one-operand form is lifted.
                        code = prefix + bytes((opcode + wide, modrm))
                        cases.append(Case(f"{name}{size} {a} {b} {carry}", code, regs=regs,
                                          flags=carry, expect={"cf": want}))
        self.check(cases)

    def test_shifts(self):
        a = join([0x8001, 0x7FFE, 0xFFFF, 0x0001, 0x8000, 0x1234, 0xFEDC, 0x4000], 2)
        cases = []
        for name, (prefix, width, kind) in SHIFT_IMM.items():
            for count in (0, 1, 7, 15, 16, 31, 32, 63, 64, 200):
                cases.append(Case(f"{name} imm {count}", bytes.fromhex(prefix) + bytes([count]),
                                  xmm0=a, expect={"xmm0": shift_model(a, width, kind, count)}))
            for count in (3, 17, 33, 1 << 32, (1 << 64) - 1):
                cases.append(Case(f"{name} xmm {count:#x}", bytes.fromhex(SHIFT_XMM[name]),
                                  xmm0=a, xmm1=count.to_bytes(8, "little") + bytes(8),
                                  expect={"xmm0": shift_model(a, width, kind,
                                                              min(count, 255))}))
        self.check(cases)

    def test_packed_float(self):
        nan = float("nan")
        a32 = from_f32([1.5, nan, -0.0, -3.0])
        b32 = from_f32([2.5, 1.0, 0.0, nan])
        a64 = from_f64([-0.0, nan])
        b64 = from_f64([0.0, 7.0])
        cases = []
        for name, (encoding, model) in FLOAT_BINARY.items():
            a, b = (a32, b32) if name.endswith("ps") else (a64, b64)
            cases.append(Case(name, bytes.fromhex(encoding), xmm0=a, xmm1=b,
                              expect={"xmm0": model(a, b)}))
            cases.append(Case(name + " swapped", bytes.fromhex(encoding), xmm0=b, xmm1=a,
                              expect={"xmm0": model(b, a)}))
        values = from_f32([4.0, 0.25, -1.0, 16.0])
        cases += [
            Case("sqrtps", bytes.fromhex("0f51c1"), xmm1=from_f32([4.0, 0.25, 9.0, 2.0]),
                 expect={"xmm0": from_f32([2.0, 0.5, 3.0, struct.unpack(
                     "<f", struct.pack("<f", 2.0 ** 0.5))[0]])}),
            Case("rcpps", bytes.fromhex("0f53c1"), xmm1=values,
                 expect={"xmm0": from_f32([0.25, 4.0, -1.0, 0.0625])}),
            Case("rsqrtps", bytes.fromhex("0f52c1"), xmm1=from_f32([4.0, 0.25, 16.0, 1.0]),
                 expect={"xmm0": from_f32([0.5, 2.0, 0.25, 1.0])}),
            Case("rcpss keeps upper lanes", bytes.fromhex("f30f53c1"),
                 xmm0=from_f32([9.0, 8.0, 7.0, 6.0]), xmm1=values,
                 expect={"xmm0": from_f32([0.25, 8.0, 7.0, 6.0])}),
            Case("movmskps", bytes.fromhex("0f50c1"), regs={"eax": 0xFFFFFFFF},
                 xmm1=from_f32([-1.0, 2.0, -0.0, nan]), expect={"eax": 0b0101}),
            Case("movmskpd", bytes.fromhex("660f50c1"), regs={"eax": 0xFFFFFFFF},
                 xmm1=from_f64([3.0, -2.0]), expect={"eax": 0b10}),
        ]
        self.check(cases)

    def test_string_loads(self):
        data = bytes(range(0x10, 0x30))
        self.check([
            Case("lodsb", bytes.fromhex("ac"), regs={"eax": 0xAABBCCDD}, memory=data,
                 expect={"eax": 0xAABBCC10, "esi": GUEST + 1}),
            Case("lodsw", bytes.fromhex("66ad"), regs={"eax": 0xAABBCCDD}, memory=data,
                 expect={"eax": 0xAABB1110, "esi": GUEST + 2}),
            Case("lodsd", bytes.fromhex("ad"), memory=data,
                 expect={"eax": 0x13121110, "esi": GUEST + 4}),
            Case("lodsd backwards", bytes.fromhex("ad"), memory=data, flags=FLAG_DF,
                 expect={"eax": 0x13121110, "esi": GUEST - 4}),
        ])

    def test_cmpxchg8b(self):
        current = (0x1122334455667788).to_bytes(8, "little")
        regs = {"eax": 0x55667788, "edx": 0x11223344, "ebx": 0xDDCCBBAA, "ecx": 0x99887766}
        self.check([
            Case("cmpxchg8b equal", bytes.fromhex("f00fc70e"), regs=regs, memory=current,
                 expect={"memory": (0x99887766DDCCBBAA).to_bytes(8, "little"), "zf": True,
                         "eax": 0x55667788, "edx": 0x11223344}),
            Case("cmpxchg8b different", bytes.fromhex("f00fc70e"),
                 regs={**regs, "eax": 0}, memory=current, flags=FLAG_ZF | FLAG_CF,
                 expect={"memory": current, "zf": False, "cf": True,
                         "eax": 0x55667788, "edx": 0x11223344}),
        ])

    def test_segment_stores_and_word_pop(self):
        self.check([
            Case("mov [esi], fs", bytes.fromhex("8c26"), memory=b"\xff" * 4,
                 expect={"memory": b"\x53\x00\xff\xff"}),
            Case("mov eax, ss", bytes.fromhex("8cd0"), regs={"eax": 0xFFFFFFFF},
                 expect={"eax": 0x2B}),
            Case("pop si", bytes.fromhex("665e"), regs={"esi": 0xAAAA0000, "esp": GUEST},
                 memory=b"\x34\x12\x78\x56", expect={"esi": 0xAAAA1234, "esp": GUEST + 2}),
        ])

    def test_fisttp_truncates_regardless_of_rounding(self):
        self.check([
            Case("fisttp dword", bytes.fromhex("db0e"), st0=-2.7,
                 expect={"memory": (-2 & 0xFFFFFFFF).to_bytes(4, "little"), "st_top": 0}),
            Case("fisttp qword", bytes.fromhex("dd0e"), st0=12345678901.9,
                 expect={"memory": (12345678901).to_bytes(8, "little"), "st_top": 0}),
            Case("fisttp word", bytes.fromhex("df0e"), st0=-1.5, memory=b"\x00\x00\xee",
                 expect={"memory": b"\xff\xff\xee", "st_top": 0}),
        ])

    def test_bit_counts(self):
        cases = []
        for value in (0, 1, 0x80000000, 0x00F00000, 0xFFFFFFFF, 0x00010000):
            tz = 32 if value == 0 else (value & -value).bit_length() - 1
            lz = 32 - value.bit_length()
            pop = bin(value).count("1")
            regs = {"ecx": value, "eax": 0xDEADBEEF}
            cases += [
                Case(f"tzcnt {value:#x}", bytes.fromhex("f30fbcc1"), regs=regs,
                     expect={"eax": tz, "cf": value == 0, "zf": tz == 0}),
                Case(f"lzcnt {value:#x}", bytes.fromhex("f30fbdc1"), regs=regs,
                     expect={"eax": lz, "cf": value == 0, "zf": lz == 0}),
                Case(f"popcnt {value:#x}", bytes.fromhex("f30fb8c1"), regs=regs,
                     flags=FLAG_CF, expect={"eax": pop, "cf": False, "zf": value == 0}),
            ]
        cases.append(Case("tzcnt ax zero", bytes.fromhex("66f30fbcc1"),
                          regs={"ecx": 0xFFFF0000, "eax": 0xDEADBEEF},
                          expect={"eax": 0xDEAD0010, "cf": True}))
        cases.append(Case("lzcnt ax", bytes.fromhex("66f30fbdc1"),
                          regs={"ecx": 0x00000100, "eax": 0xDEADBEEF},
                          expect={"eax": 0xDEAD0007, "cf": False}))
        self.check(cases)


if __name__ == "__main__":
    unittest.main()
