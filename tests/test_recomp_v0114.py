"""v0.11.4 (#31): more room for large modded matches, and freeze/memory diagnostics."""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / "recomp/runtime"
FIXTURE = Path(__file__).resolve().parent / "fixtures/guest_heap"
GCC = shutil.which("gcc")


def source(name):
    return (RUNTIME / name).read_text(encoding="utf-8")


@unittest.skipUnless(GCC, "gcc not available")
class OverflowHeap(unittest.TestCase):
    def test_main_heap_continues_into_overflow_arenas(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "heap.exe"
            subprocess.run([GCC, "-O1", "-std=gnu11", "-I", str(FIXTURE), "-I", str(RUNTIME),
                            "-o", str(exe), str(FIXTURE / "harness.c"),
                            str(RUNTIME / "guest_heap.c"), "-lpthread"], check=True)
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertIn("OK", run.stdout)


class AddressSpace(unittest.TestCase):
    def test_overflow_ranges_are_unused(self):
        heap = source("guest_heap.c")
        value = lambda name: int(re.search(rf"#define {name}\s+(0x[0-9A-Fa-f]+)u", heap).group(1), 16)
        low = (value("OVERFLOW0_BASE"), value("OVERFLOW0_LIMIT"))
        high = (value("OVERFLOW1_BASE"), value("OVERFLOW1_LIMIT"))
        # The executable ends at 0x00A40000 and the main heap starts at 0x10000000.
        self.assertGreaterEqual(low[0], 0x00A40000)
        self.assertLessEqual(low[1], value("HEAP_BASE"))
        # Guest DLL images end at 0x549A9000; VirtualAlloc starts at 0x58000000.
        self.assertGreaterEqual(high[0], 0x549A9000)
        vm_start = int(re.search(r"#define VM_START (0x[0-9a-fA-F]+)u", source("win32_system.c")).group(1), 16)
        self.assertLessEqual(high[1], vm_start)

    def test_snapshots_never_use_overflow(self):
        heap = source("guest_heap.c")
        body = heap[heap.index("static uint32_t alloc_any_locked"):]
        body = body[:body.index("\n}\n")]
        self.assertIn("if (result || a != &g_main_arena) return result;", body)


class FreezeDiagnostics(unittest.TestCase):
    def test_every_game_thread_wait_is_published_and_cleared(self):
        queue = source("gles_queue.c")
        for wait in ("GLES_WAIT_SPACE", "GLES_WAIT_FRAME"):
            self.assertIn(f"gles_queue_set_game_wait({wait});", queue)
        self.assertGreaterEqual(queue.count("gles_queue_set_game_wait(GLES_WAIT_NONE);"), 4)
        platform = source("gles_platform.c")
        run = platform[platform.index("int gles_run("):]
        run = run[:run.index("\n}\n")]
        self.assertLess(run.index("GLES_WAIT_SYNC"), run.index("gles_await_phase"))
        self.assertLess(run.index("gles_await_phase"), run.index("GLES_WAIT_NONE"))

    def test_report_has_memory_and_freezes(self):
        diag = source("recomp_diag.c")
        for line in ("Game heap: %u / %u MiB, extra heap: %u / %u MiB",
                     "Failed game allocations: %u (largest %u KiB), failed VirtualAlloc: %u",
                     "App memory: %u MiB (peak %u MiB)",
                     "Freezes (no frame for 5 s): %s"):
            self.assertIn(line, diag)
        self.assertIn("pthread_once(&watchdog_once, start_watchdog);", diag)
        watchdog = diag[diag.index("static void *freeze_watchdog(void *unused) {"):]
        watchdog = watchdog[:watchdog.index("\n}\n")]
        self.assertIn("win32_window_active()", watchdog)
        self.assertIn("publish_locked(false);", watchdog)

    def test_previous_exit_reason_in_report(self):
        boot = (ROOT / "recompapp/src/main/java/org/battlerealms/recomp/BootActivity.java").read_text(encoding="utf-8")
        self.assertIn("getHistoricalProcessExitReasons(null, 0, 1)", boot)
        self.assertIn('sb.append("Previous app exit: ").append(previousExit(context))', boot)
        self.assertIn("REASON_LOW_MEMORY", boot)


if __name__ == "__main__":
    unittest.main()
