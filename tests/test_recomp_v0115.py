"""v0.11.5: run orders (#33), mouse targeting cancel and edge scrolling (#32), Play Protect."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / "recomp/runtime"


def body(text, start):
    section = text[text.index(start):]
    return section[:section.index("\n}\n")]


class RunOrders(unittest.TestCase):
    def test_repeat_order_sets_run_through_edx(self):
        touch = (RUNTIME / "game_touch.c").read_text(encoding="utf-8")
        order = body(touch, "static void smart_order(Cpu *cpu, uint32_t key_modifiers, bool run) {")
        self.assertIn("cpu->edx = run ? 1u : 0u;", order)
        self.assertLess(order.index("cpu->edx"), order.index("0x530ef1"))
        self.assertIn("smart_order(cpu, 0, !gesture.dragged && repeat_order(gesture.start));", touch)
        self.assertIn("smart_order(cpu, order.modifiers, repeat_order(at));", touch)
        # Pending G/F and targeting orders are never turned into a run.
        self.assertIn("    } else if (order_pending()) {\n        last_deselect_ptr = 0;\n        smart_order(cpu, 0, false);", touch)


class MouseFixes(unittest.TestCase):
    def test_right_click_cancels_armed_cursor(self):
        touch = (RUNTIME / "game_touch.c").read_text(encoding="utf-8")
        order = body(touch, "static void mouse_order(Cpu *cpu, GlesFrame frame, MouseOrder order) {")
        cancel = order.index("call(cpu, 0x52fd44, 0, 2, reset);")
        self.assertIn("const uint32_t reset[] = { 0u, 0xFFFFu };", order)
        self.assertLess(order.index("if (recomp_read32(Targeting)) {"), cancel)
        self.assertLess(cancel, order.index("smart_order("))

    def test_hover_outside_image_clamps_instead_of_clearing(self):
        touch = (RUNTIME / "game_touch.c").read_text(encoding="utf-8")
        frame = body(touch, "void recomp_touch_frame(Cpu *cpu) {")
        hover = frame[frame.index("if (moved && gesture.mode == Idle) {"):]
        hover = hover[:hover.index("if (ocount) {")]
        self.assertIn("if (hover.x >= 0 && hover.y >= 0 &&", hover)
        self.assertNotIn("if (contains(frame.destination, hover))", hover)


class PlayProtect(unittest.TestCase):
    def test_no_cleartext_traffic(self):
        manifest = (ROOT / "recompapp/src/main/AndroidManifest.xml").read_text(encoding="utf-8")
        self.assertIn('android:usesCleartextTraffic="false"', manifest)




class HeavySceneFrames(unittest.TestCase):
    def test_background_threads_leave_the_big_cores(self):
        for name, entry in (("recomp_diag.c", "static void *report_writer(void *unused) {"),
                            ("recomp_diag.c", "static void *freeze_watchdog(void *unused) {"),
                            ("d3d9_ffp.c", "static void *warm_save(void *unused) {"),
                            ("gles_blob_cache.c", "static void *writer(void *unused) {"),
                            ("archive_warm.c", "static void *thread_start(void *raw) {")):
            self.assertIn("recomp_cpu_allow_all();", body((RUNTIME / name).read_text(encoding="utf-8"), entry), name)


if __name__ == "__main__":
    unittest.main()
