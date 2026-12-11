"""Execute the lifted HRESULT guards with a synthetic texture uploader."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "recomp"))
try:
    from recompile import Recompiler
except ModuleNotFoundError as exc:
    if exc.name not in {"capstone", "pefile"}:
        raise
    Recompiler = None

CC = shutil.which("gcc") or shutil.which("clang")

START, END, MOCK_CALL = 0x6814AE, 0x6817A5, 0x681B00
CALLBACK_START, CALLBACK_END, MOCK_UPLOAD = 0x68116B, 0x6812FC, 0x681B10
RETURN_SITES = (0x68169B, 0x6816C4, 0x6816DD, 0x68172B, 0x681741, 0x681758, 0x681772)


def lift_fixture():
    # Each mock D3D call returns at the same address as in the real uploader.
    # All other instructions are synthetic: only copy one byte after LockRect,
    # initialize the surface slots after UnlockRect, then take the epilogue.
    code = bytearray(b"\x90" * (END - START))

    def put(addr, data):
        offset = addr - START
        code[offset:offset + len(data)] = data

    for ret_addr in RETURN_SITES:
        put(ret_addr - 5, b"\xe8" + (MOCK_CALL - ret_addr).to_bytes(4, "little"))
    put(0x6816E4, bytes.fromhex("8b45f0 c600a5"))  # mov eax, [ebp-16]; mov byte [eax], 0xa5
    put(0x68172B, bytes.fromhex("c745f800000000 c745fc00000000"))  # surface output slots
    put(0x68179E, bytes.fromhex("31c0 5f5e5bc9c3"))
    return lift_code(START, code)


def lift_callback_fixture():
    code = bytearray(b"\x90" * (CALLBACK_END - CALLBACK_START))
    offset = 0x6812AB - CALLBACK_START
    code[offset:offset + 11] = (
        b"\xe8" + (MOCK_UPLOAD - 0x6812B0).to_bytes(4, "little")
        + bytes.fromhex("85c0 7946 c9c3")  # test eax,eax; jns success; leave; ret
    )
    code[-2:] = bytes.fromhex("c9c3")  # success: leave; ret
    return lift_code(CALLBACK_START, code)


def lift_code(start, code):
    end = start + len(code)
    section = SimpleNamespace(VirtualAddress=start - 0x400000, Misc_VirtualSize=len(code),
                              get_data=lambda: bytes(code))
    pe = SimpleNamespace(
        OPTIONAL_HEADER=SimpleNamespace(ImageBase=0x400000, AddressOfEntryPoint=0x33050E),
        sections=[section],
    )
    fn = {"ea": start, "end": end, "name": "fixture", "size": len(code),
          "chunks": [{"start": start, "end": end}]}
    # This intentionally synthetic image exercises the 1.60.1 hook itself.
    # Production hook selection still requires the exact original PE digest.
    with patch("recompile.uses_legacy_mobile_hooks", return_value=True):
        rc = Recompiler({"functions": [fn, {"ea": MOCK_CALL}, {"ea": MOCK_UPLOAD}],
                         "imports": [], "switches": []}, pe)
    rc.mid_entries, rc.emitted_entries, rc.dropped_entries = {}, {}, []
    source, _, failed = rc.emit_function(fn)
    if failed:
        raise AssertionError(f"synthetic uploader has {failed} unsupported instructions")
    return source


HARNESS = r"""
#include <assert.h>
#include <string.h>
#include "game_native.h"

static uint8_t memory[0x1000];
uint8_t *recomp_mem_base = memory;

enum { TEX = 0x100, REF = 0x200, FRAME = 0x500, STACK = 0x400,
       STALE_BITS = 0x300, REAL_BITS = 0x340 };
enum { DEST = 1, STAGE = 2, DEST_VIEW = 3, STAGE_VIEW = 4 };
static const uint32_t oom = 0x8007000eu;
static unsigned fail_at, calls, release_count, discard_count;
static uint32_t released[4];

uint32_t d3d_release_object(uint32_t object) {
    assert(release_count < 4);
    released[release_count++] = object;
    return 0;
}

uint32_t recomp_call_guest(Cpu *cpu, uint32_t target, unsigned argc, const uint32_t *args) {
    if (discard_count++ == 0) {
        assert(target == 0x681124 && argc == 0 && cpu->ecx == TEX);
    } else {
        assert(discard_count == 2);
        assert(target == 0x72fe24 && argc == 2 && args[0] == TEX && args[1] == 0x88);
    }
    cpu->eax = 0;
    return 0;
}

static void fn_00681b10(Cpu *cpu) {
    cpu->esp += 4;
    cpu->eax = fail_at ? oom : 1;
}

static void fn_00681b00(Cpu *cpu) {
    ++calls;
    cpu->esp += 4;
    if (calls == fail_at) {
        // Leave the out-parameters untouched, as a failed LockRect does.
        cpu->eax = oom;
        return;
    }
    switch (calls) {
        case 1: recomp_write32(TEX + 0x70, DEST); break;
        case 2: recomp_write32(TEX + 0x74, STAGE); break;
        case 3: recomp_write32(FRAME - 0x10, REAL_BITS); break;
        case 5: recomp_write32(FRAME - 8, DEST_VIEW); break;
        case 6: recomp_write32(FRAME - 4, STAGE_VIEW); break;
    }
    cpu->eax = 1;  // Any nonnegative HRESULT is a success.
}
"""

RUN = r"""
int main(void) {
    static const uint32_t want[][4] = {
        {0}, {0}, {DEST}, {STAGE, DEST}, {STAGE, DEST},
        {STAGE, DEST}, {DEST_VIEW, STAGE, DEST}, {STAGE_VIEW, DEST_VIEW, STAGE, DEST}
    };
    static const unsigned counts[] = {0, 0, 1, 2, 2, 2, 3, 4};
    for (fail_at = 0; fail_at <= 7; ++fail_at) {
        memset(memory, 0, sizeof memory);
        memset(released, 0, sizeof released);
        calls = release_count = 0;
        recomp_write32(REF, TEX);
        recomp_write32(TEX + 0x78, REAL_BITS);
        recomp_write32(STACK, 0x11);
        recomp_write32(STACK + 4, 0x22);
        recomp_write32(STACK + 8, 0x33);
        recomp_write32(FRAME, 0x44);
        recomp_write32(FRAME - 0x10, STALE_BITS);
        recomp_write32(FRAME - 8, 0xff); // not COM pointers until initialized
        recomp_write32(FRAME - 4, 0xff);
        Cpu cpu = {.edi = REF, .ebp = FRAME, .esp = STACK};
        fn_006814ae(&cpu);

        assert(cpu.eax == (fail_at ? oom : 0));
        assert(cpu.esp == FRAME + 8 && cpu.ebp == 0x44);
        assert(cpu.edi == 0x11 && cpu.esi == 0x22 && cpu.ebx == 0x33);
        assert(calls == (fail_at ? fail_at : 7));
        assert(recomp_read8(STALE_BITS) == 0);
        assert(recomp_read8(REAL_BITS) == (!fail_at || fail_at > 3 ? 0xa5 : 0));
        assert(release_count == counts[fail_at]);
        assert(memcmp(released, want[fail_at], sizeof released) == 0);
        if (fail_at) {
            assert(recomp_read32(TEX + 0x70) == 0 && recomp_read32(TEX + 0x74) == 0);
            assert(recomp_read32(TEX + 0x78) == 0);
            assert(recomp_read32(FRAME - 8) == (fail_at <= 4 ? 0xff : 0));
            assert(recomp_read32(FRAME - 4) == (fail_at <= 4 ? 0xff : 0));
        }
    }
    for (fail_at = 0; fail_at <= 1; ++fail_at) {
        Cpu cpu = {.ebp = FRAME, .esp = STACK};
        recomp_write32(FRAME - 4, TEX);
        recomp_write32(FRAME, 0x44);
        discard_count = 0;
        fn_0068116b(&cpu);
        assert(cpu.eax == (fail_at ? oom : 1));
        assert(cpu.esp == FRAME + 8 && cpu.ebp == 0x44);
        assert(discard_count == (fail_at ? 2 : 0));
        assert(recomp_read32(FRAME - 4) == (fail_at ? 0 : TEX));
    }
    return 0;
}
"""


@unittest.skipIf(Recompiler is None, "the recompiler needs capstone and pefile")
@unittest.skipIf(CC is None, "no host C compiler")
class TextureUpload(unittest.TestCase):
    def test_failed_upload_returns_hresult_without_using_failed_outputs(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            for name in ("recomp_functions.h", "recomp_imports.h"):
                (work / name).write_text("#pragma once\n")
            harness = work / "harness.c"
            harness.write_text(HARNESS + lift_fixture() + lift_callback_fixture() + RUN)
            exe = work / "harness.exe"
            runtime = ROOT / "recomp/runtime"
            build = subprocess.run(
                [CC, "-std=gnu11", "-O1", f"-I{work}", f"-I{runtime}",
                 str(harness), str(runtime / "game_native.c"), "-o", str(exe)],
                capture_output=True, text=True, timeout=30,
            )
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=15)
            self.assertEqual(run.returncode, 0, run.stderr)


if __name__ == "__main__":
    unittest.main()
