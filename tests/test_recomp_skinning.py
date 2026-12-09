"""Compare the 1.60.1 skinning optimization with the unmodified lift on synthetic meshes."""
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
    from recompile import Recompiler, SKIN_GROUPS
except ModuleNotFoundError as exc:
    if exc.name not in {"capstone", "pefile"}:
        raise
    Recompiler = None

GAME = Path(os.environ.get("BR_GAME_EXE", ROOT.parent / "Battle_Realms_F.exe"))
CC = shutil.which("gcc") or shutil.which("clang")

HARNESS = r"""
#include <assert.h>
#include <string.h>
#include "recomp_runtime.h"

enum { SKIN = 0x100, MESH = 0x200, STREAM = 0x300, POSE = 0x400,
       BIND = 0x500, MATRICES = 0x600, ORIGINS = 0x700, WEIGHTS = 0x800,
       COUNTS = 0x1000, BONES = 0x2000, INDICES = 0x3000, VERTICES = 0x5000,
       STACK = 0x18000 };
static unsigned char input[0x19000], original[sizeof(input)], optimized[sizeof(input)];
uint8_t *recomp_mem_base;
static unsigned prefix_adds;
"""

CASES = r"""
static void compare(unsigned groups, int alias, int stream) {
    memset(input, 0, sizeof(input));
    recomp_mem_base = input;
    unsigned counts = alias ? VERTICES : COUNTS;
    unsigned vertices = 4 * groups + 1;
    recomp_write32(SKIN, stream);
    recomp_write32(SKIN + 4, 1);
    recomp_write32(SKIN + 0xc, STREAM);
    recomp_write32(STREAM + 0x10, VERTICES);
    recomp_write32(SKIN + 0x1c, VERTICES);
    recomp_write32(SKIN + 0x10, MESH);
    recomp_write32(MESH + 0x3c, vertices);
    recomp_write32(MESH + 0x40, groups);
    recomp_write32(MESH + 0x84, counts);
    recomp_write32(MESH + 0x94, INDICES);
    recomp_write32(STACK + 4, POSE);
    recomp_write32(STACK + 8, BIND);
    recomp_write32(POSE + 4, 1);
    recomp_write32(POSE + 0x14, MATRICES);
    recomp_write32(BIND, groups);
    recomp_write32(BIND + 0xc, BONES);
    recomp_write32(BIND + 0x10, WEIGHTS);
    recomp_write32(BIND + 0x14, ORIGINS);
    for (unsigned bone = 0; bone < 2; ++bone) {
        unsigned matrix = MATRICES + 64 * bone;
        for (unsigned j = 0; j < 4; ++j) recomp_write_f32(matrix + 20 * j, 1.f);
        recomp_write_f32(matrix + 0x30, 0.5f + bone);
        recomp_write_f32(ORIGINS + 12 * bone + 4, 0.25f);
        recomp_write32(WEIGHTS + 8 * bone, bone);
        recomp_write_f32(WEIGHTS + 8 * bone + 4, bone ? 0.75f : 0.25f);
    }
    for (unsigned i = 0; i < vertices; ++i)
        for (unsigned xyz = 0; xyz < 3; ++xyz)
            recomp_write_f32(VERTICES + 40 * i + 4 * xyz, 0.125f * i + xyz);

    unsigned cursor = 0;
    for (unsigned i = 0; i < groups; ++i) {
        unsigned count = alias ? 1 : i % 4;
        recomp_write32(counts + 4 * i, count);
        recomp_write32(BONES + 8 * i + 4, alias ? (i == 3) : i % 3);
        for (unsigned j = 0; j < count; ++j, ++cursor) {
            // In the alias case group 1 clears counts for earlier groups.
            unsigned index = alias ? (i == 1 ? 0 : 2) : (cursor * 13 + 3) % vertices;
            recomp_write32(INDICES + 4 * cursor, index);
        }
    }

    Cpu ref = {.ecx = SKIN, .esp = STACK}, fast = ref;
    memcpy(original, input, sizeof(input));
    recomp_mem_base = original;
    prefix_adds = 0;
    skin_reference(&ref);
    unsigned reference_adds = prefix_adds;
    memcpy(optimized, input, sizeof(input));
    recomp_mem_base = optimized;
    prefix_adds = 0;
    fn_00642d5f(&fast);
    assert(!memcmp(&ref, &fast, sizeof(ref)));
    assert(!memcmp(original, optimized, sizeof(input)));
    assert(reference_adds == groups * (groups ? groups - 1 : 0) / 2);
    assert(prefix_adds == (alias ? reference_adds : (groups ? groups - 1 : 0)));
}

int main(void) {
    compare(0, 0, 0);
    compare(1, 0, 1);
    compare(37, 0, 0);
    compare(256, 0, 1);
    compare(4, 1, 0);
    return 0;
}
"""


@unittest.skipUnless(CC and Recompiler and GAME.is_file(), "requires C compiler and a local 1.60.1 BR_GAME_EXE")
class Skinning(unittest.TestCase):
    def test_vertex_output_guest_state_and_linear_prefix_work(self):
        functions = []
        for start, end in ((0x4D8768, 0x4D87F3), (SKIN_GROUPS, 0x643006)):
            functions.append({"ea": start, "end": end, "name": f"sub_{start:x}", "size": end - start,
                              "chunks": [{"start": start, "end": end}]})
        rc = Recompiler({"functions": functions, "imports": [], "switches": []},
                        pefile.PE(str(GAME), fast_load=True))
        rc.emitted_entries, rc.dropped_entries, rc.import_uses = {}, [], Counter()
        transform, _, failed = rc.emit_function(functions[0])
        self.assertEqual(failed, 0)
        fixed, _, failed = rc.emit_function(functions[1])
        self.assertEqual(failed, 0)
        rc.mobile_game = False
        reference, _, failed = rc.emit_function(functions[1])
        self.assertEqual(failed, 0)
        reference = reference.replace("fn_00642d5f(", "skin_reference(")
        bodies = (reference + fixed).replace("L_00642e5f:", "L_00642e5f: ++prefix_adds;")
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            for name in ("recomp_functions.h", "recomp_imports.h"):
                (work / name).write_text("#pragma once\n")
            source, exe = work / "skin.c", work / "skin.exe"
            source.write_text(HARNESS + transform + bodies + CASES)
            build = subprocess.run([CC, "-std=gnu11", "-O2", "-fno-strict-aliasing", "-fwrapv",
                                    f"-I{work}", f"-I{ROOT / 'recomp/runtime'}", str(source), "-o", str(exe)],
                                   capture_output=True, text=True, timeout=30)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10)
            self.assertEqual(run.returncode, 0, run.stderr)
