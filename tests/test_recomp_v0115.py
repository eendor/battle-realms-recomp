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


if __name__ == "__main__":
    unittest.main()


class HeavySceneFrames(unittest.TestCase):
    def test_raster_state_sends_only_changes(self):
        ffp = (RUNTIME / "d3d9_ffp.c").read_text(encoding="utf-8")
        raster = body(ffp, "static void raster_state(D3dDevice *dev, bool depth_buffer, bool has_alpha) {")
        self.assertIn("#define CHANGED(i) (all || o[i] != snap[i])", raster)
        self.assertIn("bool fresh = all || !o[BLEND];", raster)
        self.assertIn("bool fresh = !stencil_was;", raster)
        self.assertIn("if (all) glFrontFace(GL_CCW);", raster)
        # Back-face stencil state is part of the snapshot, so changes to it are seen.
        self.assertIn("r[186], r[187], r[188], r[189]", raster)
        self.assertIn("uint32_t gl_rs_cached[28];", (RUNTIME / "d3d9_internal.h").read_text(encoding="utf-8"))

    def test_report_splits_frame_between_threads(self):
        diag = (RUNTIME / "recomp_diag.c").read_text(encoding="utf-8")
        self.assertIn("Recent frame split: GL thread busy %.1f ms, game thread waiting for GL %.1f ms", diag)
        self.assertIn("recomp_diag_note(DIAG_WORK_GAME_WAIT_NS", (RUNTIME / "gles_queue.c").read_text(encoding="utf-8"))

    def test_game_thread_keeps_the_fastest_core(self):
        hint = (RUNTIME / "android_perfhint.c").read_text(encoding="utf-8")
        self.assertIn("if (g_fast_valid && reserved >= 0) CPU_CLR(reserved, &g_gl_set);", hint)
        present = (RUNTIME / "d3d9_present.c").read_text(encoding="utf-8")
        self.assertIn("recomp_cpu_prefer_fast_gl(0);", present)
        self.assertIn("recomp_cpu_prefer_fast(gles_last_submitter_tid());", present)

    def test_unlimited_asks_for_full_cpu_speed(self):
        present = (RUNTIME / "d3d9_present.c").read_text(encoding="utf-8")
        self.assertIn("recomp_perfhint_set_target_ns(fps > 0 ? (1000000000LL / fps) : fps == 0 ? 16666667LL : 4000000LL);", present)

    def test_background_threads_leave_the_big_cores(self):
        for name, entry in (("recomp_diag.c", "static void *report_writer(void *unused) {"),
                            ("recomp_diag.c", "static void *freeze_watchdog(void *unused) {"),
                            ("d3d9_ffp.c", "static void *warm_save(void *unused) {"),
                            ("gles_blob_cache.c", "static void *writer(void *unused) {"),
                            ("archive_warm.c", "static void *thread_start(void *raw) {")):
            self.assertIn("recomp_cpu_allow_all();", body((RUNTIME / name).read_text(encoding="utf-8"), entry), name)
