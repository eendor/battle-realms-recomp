"""Compare the v1.60.1 mesh shortcuts with the original lifted instructions."""
from collections import Counter
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "recomp"))
try:
    import pefile
    from recompile import APPLY_TEXTURE_STAGE, DRAW_INDEXED_MESH, Recompiler
except ModuleNotFoundError as exc:
    if exc.name not in {"capstone", "pefile"}:
        raise
    Recompiler = None

GAME = Path(os.environ.get("BR_GAME_EXE", ROOT.parent / "Battle_Realms_F.exe"))
CC = shutil.which("gcc") or shutil.which("clang")


def lift_pair(start, end):
    fn = {"ea": start, "end": end, "name": "mesh", "size": end - start,
          "chunks": [{"start": start, "end": end}]}
    rc = Recompiler({"functions": [fn], "imports": [], "switches": []},
                    pefile.PE(str(GAME), fast_load=True))
    rc.emitted_entries, rc.dropped_entries, rc.import_uses = {}, [], Counter()
    pair = []
    for mobile in (False, True):
        rc.mobile_game = mobile
        source, _, failed = rc.emit_function(fn)
        if failed:
            raise AssertionError(f"mesh lift has {failed} unsupported instructions")
        pair.append(source)
    return pair


HARNESS = r"""
#include <assert.h>
#include <string.h>
#include "game_native.h"

enum { STACK = 0x6000, DEVICE = 0x10000, TABLE = 0x11000, DESC = 0x12000, STAGE = 3 };
static uint8_t original[0x960000], optimized[sizeof original];
static unsigned scalar_iterations, calls;
typedef struct { uint32_t color, alpha, texture; bool can_skip; } Stage;
static Stage state;

static void set_op(Cpu *cpu) {
    assert(ARG32(0) == DEVICE && ARG32(1) == STAGE);
    assert(ARG32(2) == 1 || ARG32(2) == 4);
    if (ARG32(2) == 1) state.color = ARG32(3);
    else state.alpha = ARG32(3);
    ++calls;
    return_stdcall(cpu, 0, 4);
}

static void set_texture(Cpu *cpu) {
    assert(ARG32(0) == DEVICE && ARG32(1) == STAGE);
    state.texture = ARG32(2);
    ++calls;
    return_stdcall(cpu, 0, 3);
}

RecompFn recomp_lookup(uint32_t address) {
    assert(address == 65 || address == 67);
    return address == 65 ? set_texture : set_op;
}

// Substitute the D3D device only. Both lifts run all guest bookkeeping.
bool recomp_native_stage_idle(uint32_t device, uint32_t stage) {
    assert(device == DEVICE && stage == STAGE);
    return state.can_skip && state.color == 1 && state.alpha == 1 && !state.texture;
}

uint32_t d3d_release_object(uint32_t object) { abort(); }
uint32_t recomp_call_guest(Cpu *cpu, uint32_t target, unsigned argc, const uint32_t *args) { abort(); }
"""

CASES = r"""
static void indices(unsigned count, unsigned base, unsigned peak) {
    Cpu ref = {.ebp = STACK, .ebx = base, .esi = count, .flags_eager = FLAG_CF}, fast = ref;
    recomp_mem_base = original;
    memset(original, 0x55, STACK + 16);
    for (unsigned i = 0; i < count; ++i)
        recomp_write16(base + 2 * i, i == peak ? UINT16_MAX : (uint16_t)((i * 87) % 1117));
    memcpy(optimized, original, STACK + 16);
    scalar_iterations = 0;
    reference_scan(&ref);
    assert(scalar_iterations == count);
    recomp_mem_base = optimized;
    scalar_iterations = 0;
    optimized_scan(&fast);
    bool alias = base < STACK && base + count * 2 > STACK - 4;
    assert(scalar_iterations == (count < 16 || alias ? count : 1));
    assert(!memcmp(original, optimized, STACK + 16));
    assert(!memcmp(&ref, &fast, sizeof ref));
}

static void texture_stage(Stage initial, bool descriptor, unsigned expected) {
    memset(original, 0, sizeof original);
    recomp_mem_base = original;
    recomp_write32(0x868c68, DEVICE);
    recomp_write32(DEVICE, TABLE);
    recomp_write32(TABLE + 65 * 4, 65);
    recomp_write32(TABLE + 67 * 4, 67);
    uint32_t cache = 0x953870 + STAGE * 12;
    recomp_write32(cache, 0x77); // Guest bookkeeping still needs clearing.
    recomp_write32(cache + 4, 0x98765432);
    recomp_write32(DESC + 4, recomp_read32(cache + 4));
    memcpy(optimized, original, sizeof original);
    Cpu ref = {.esp = STACK, .ecx = STAGE, .edx = descriptor ? DESC : 0,
               .eax = 99, .edi = 31, .flags_eager = FLAG_CF}, fast = ref;
    calls = 0;
    state = initial;
    reference_stage(&ref);
    assert(calls == (descriptor ? 1 : 3));
    Stage reference = state;
    calls = 0;
    state = initial;
    recomp_mem_base = optimized;
    optimized_stage(&fast);
    assert(calls == expected);
    assert(state.color == reference.color && state.alpha == reference.alpha && state.texture == reference.texture);
    assert(!memcmp(&ref, &fast, sizeof ref));
    assert(!memcmp(original, optimized, sizeof original));
}

int main(void) {
    indices(3, 0x100, 0);
    indices(15, 0x100, 14);
    indices(16, 0x101, 15);
    indices(257, 0x101, 0);
    indices(4096, 0x301, 2055);
    indices(18, STACK - 38, 2); // Last 16-bit index overlaps the loop counter.
    Cpu wrapped = {.ebp = STACK, .ebx = UINT32_MAX - 5, .esi = 32};
    assert(!recomp_native_index_prefix(&wrapped));
    texture_stage((Stage){1, 1, 0, true}, false, 0);
    texture_stage((Stage){1, 1, 0, false}, false, 3); // tracing/recording/nonstandard methods
    texture_stage((Stage){4, 1, 0, true}, false, 3);
    texture_stage((Stage){1, 2, 0, true}, false, 3);
    texture_stage((Stage){1, 1, 9, true}, false, 3);
    texture_stage((Stage){1, 1, 0, true}, true, 1);
    return 0;
}
"""


@unittest.skipUnless(CC and Recompiler and GAME.is_file(), "requires C compiler and local 1.60.1 BR_GAME_EXE")
class MeshDraw(unittest.TestCase):
    def test_guest_state_memory_and_dispatch_counts(self):
        code = '#include <stdlib.h>\n' + HARNESS
        for name, draw, stage in zip(("reference", "optimized"),
                                     lift_pair(DRAW_INDEXED_MESH, 0x68009E),
                                     lift_pair(APPLY_TEXTURE_STAGE, 0x680506)):
            # Isolate the scan between its initialized inputs and first result use.
            scan = draw[draw.index("L_0067ffbd:"):draw.index("L_0067ffe1:")]
            scan = scan.replace("L_0067ffc2:", "L_0067ffc2: ++scalar_iterations;")
            code += f"static void {name}_scan(Cpu *cpu) {{\nuint8_t *mem = recomp_guest_memory(cpu);\n{scan}\n}}\n"
            code += stage.replace("fn_006802ac(", f"{name}_stage(") + "\n"
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            for name in ("recomp_functions.h", "recomp_imports.h"):
                (work / name).write_text("#pragma once\n")
            src, exe = work / "mesh.c", work / "mesh.exe"
            src.write_text(code + CASES)
            rt = ROOT / "recomp/runtime"
            build = subprocess.run([CC, "-std=gnu11", "-O2", "-fno-strict-aliasing", "-fwrapv",
                                    f"-I{work}", f"-I{rt}", str(src), str(rt / "x86_flags.c"),
                                    str(rt / "game_native.c"), "-o", str(exe)],
                                   capture_output=True, text=True, timeout=30)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=15)
            self.assertEqual(run.returncode, 0, run.stderr)
