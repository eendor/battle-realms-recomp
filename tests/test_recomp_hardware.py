"""Keyboard transitions use the x86 DirectInput layout, even on a 64-bit host."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

RUNTIME = Path(__file__).resolve().parents[1] / "recomp/runtime"
CC = shutil.which("gcc") or shutil.which("clang")
HARNESS = """
#include "hardware_input.h"
#include <assert.h>
#include <string.h>
#define KEY RECOMP_INPUT_KEYBOARD
int main(void) {
    uint8_t bytes[64], state[256];
    uint32_t record[5];
    memset(bytes, 0x66, sizeof(bytes));
    recomp_hardware_key(0x1d, true, 42);
    recomp_hardware_key(0x1d, true, 43);
    recomp_hardware_key(0x1e, true, 44);
    assert(recomp_hardware_read(KEY, 512, true, NULL, 20) == 2);
    assert(recomp_hardware_read(KEY, 1, true, bytes, 16) == 1 && bytes[16] == 0x66);
    memcpy(record, bytes, 16);
    assert(record[0] == 0x1d && record[1] == 0x80 && record[2] == 42);
    assert(recomp_hardware_read(KEY, 2, false, bytes, 20) == 2 && bytes[40] == 0x66);
    memcpy(record, bytes + 20, 20);
    assert(record[0] == 0x1e && record[1] == 0x80 && record[2] == 44 && record[4] == UINT32_MAX);
    recomp_hardware_reset();
    recomp_hardware_keyboard_state(state);
    assert(state[0x1d] == 0 && state[0x1e] == 0);
    assert(recomp_hardware_read(KEY, 512, false, bytes, 16) == 2);
    memcpy(record, bytes, 16);
    assert(record[0] == 0x1d && record[1] == 0);
    assert(recomp_hardware_read(KEY, 1, false, bytes, 20) == 0);
    recomp_hardware_key(0x20, true, 45);
    assert(recomp_hardware_read(KEY, 1, false, NULL, 16) == 1);
    assert(recomp_hardware_read(KEY, 1, true, NULL, 16) == 0);
    return 0;
}
"""


@unittest.skipUnless(CC, "host C compiler required")
class HardwareInput(unittest.TestCase):
    def test_buffer_formats_peek_flush_and_disconnect(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "hardware.c"
            src.write_text(HARNESS, encoding="ascii")
            exe = src.with_suffix(".exe")
            subprocess.run([CC, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pthread",
                            "-I" + str(RUNTIME), str(src), str(RUNTIME / "hardware_input.c"),
                            "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)
