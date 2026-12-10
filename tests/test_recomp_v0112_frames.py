"""v0.11.2 follow-up: archive read-ahead, shader prebuild, slow-frame report, #28 and #30."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / "recomp/runtime"
FIXTURE = Path(__file__).resolve().parent / "fixtures/archive_warm"
GCC = shutil.which("gcc")


def source(name):
    return (RUNTIME / name).read_text(encoding="utf-8")


class SourceRules(unittest.TestCase):
    def test_every_slow_frame_gets_a_reason(self):
        diag = source("recomp_diag.c")
        self.assertIn("Other slow frames by wait (file reads / game thread / GPU / other)", diag)
        self.assertIn("recomp_diag_note(DIAG_WORK_IDLE_NS", source("gles_queue.c"))
        self.assertIn("recomp_diag_note(DIAG_WORK_SWAP_NS", source("gles_platform.c"))
        self.assertIn("recomp_diag_note(DIAG_WORK_DISK_NS", source("win32_archive.c"))

    def test_programs_prebuilt_before_first_draw(self):
        ffp = source("d3d9_ffp.c")
        find = ffp[ffp.index("static Program *find_program(D3dDevice *dev, const ProgramKey *k) {"):]
        find = find[:find.index("\n}\n")]
        self.assertLess(find.index("warm_programs(dev)"), find.index("hash_key("))
        self.assertIn("if (p->handle) warm_record(k);", find)

    def test_menu_labels_use_original_position(self):
        touch = source("game_touch.c")
        fix = touch[touch.index("static void fix_main_menu_labels"):]
        fix = fix[:fix.index("\n}\n")]
        self.assertIn("menu_labels[i].original", fix)
        self.assertIn("0.5f * w * (1.0f - scale)", fix)

    def test_cutscene_skip_leaves_panel_taps_alone(self):
        touch = source("game_touch.c")
        self.assertIn("skippable && !(on_frame && panel && (!world || hud_hit(cpu, p)))", touch)
        self.assertIn("gesture.skip_armed = skippable;", touch)


@unittest.skipUnless(GCC and os.name == "nt", "needs MinGW gcc")
class ArchiveReadAhead(unittest.TestCase):
    def test_chunks_used_are_read_ahead_next_session(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            for item in FIXTURE.iterdir():
                (shutil.copytree if item.is_dir() else shutil.copy)(item, tmp / item.name)
            for name in ("archive_warm.c", "archive_warm.h"):
                shutil.copy(RUNTIME / name, tmp / name)
            exe = tmp / "warm.exe"
            subprocess.run([GCC, "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                            "-Wno-format-truncation", "-DRECOMP_PACKAGED_GPU",
                            "-DARCHIVE_WARM_SAVE_INTERVAL_S=1", "-include", "shim.h", "-I.",
                            "-Istub", "harness.c", "archive_warm.c", "-o", str(exe), "-lpthread"],
                           cwd=tmp, check=True)
            cache = tmp / "cache"
            cache.mkdir()
            data = tmp / "Models.H2O"
            data.write_bytes(b"\0" * 64)
            size = str(8 << 20)
            run = lambda *a: subprocess.run([str(exe), *a], cwd=tmp, check=True,
                                            capture_output=True, text=True).stdout
            self.assertIn("advised\n", run("use", str(cache), str(data), size))   # nothing known yet
            self.assertIn("advised 0 3 4 5\n", run("look", str(cache), str(data), size))
            # Another size is another file: nothing is reused.
            self.assertIn("advised\n", run("look", str(cache), str(data), str(9 << 20)))
            bits = next((cache / "archive-warm").glob("Models.H2O-*.bits"))
            damaged = bytearray(bits.read_bytes())
            damaged[-1] ^= 0xFF
            bits.write_bytes(damaged)
            self.assertIn("advised\n", run("look", str(cache), str(data), size))


if __name__ == "__main__":
    unittest.main()
