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
        # Edge-scrolling (#36, #37): snap near border (including safe cutout edges) and always update world_point.
        self.assertIn("p.x = frame.source.left;", hover)
        self.assertIn("p.x = frame.source.right - 1;", hover)
        self.assertIn("frame.safe.left", hover)
        self.assertIn("frame.safe.right", hover)
        self.assertLess(hover.index("world_point(p);"), hover.index("!hud_hit(cpu, p)"))
        boot = (ROOT / "recompapp/src/main/java/org/battlerealms/recomp/BootActivity.java").read_text(encoding="utf-8")
        self.assertIn("getLocationInWindow(surfaceLocation)", boot)
        self.assertIn("action == MotionEvent.ACTION_HOVER_EXIT", boot)

    def test_camera_3d_zoom_tilt_and_orbit(self):
        touch = (RUNTIME / "game_touch.c").read_text(encoding="utf-8")
        self.assertIn("CameraPitch = 0x84300c", touch)
        self.assertIn("CameraPitchPending = 0x843048", touch)
        self.assertIn("CameraNextPitch = 0x843058", touch)
        self.assertIn("apply_zoom_3d_pitch(zoom, lo, hi);", touch)
        self.assertIn("orbit_camera_delta(", touch)
        settings = (ROOT / "recompapp/src/main/java/org/battlerealms/recomp/DisplaySettingsActivity.java").read_text(encoding="utf-8")
        self.assertIn("3D camera zoom:", settings)
        self.assertIn("Reset camera angle", settings)


class PlayProtect(unittest.TestCase):
    def test_no_cleartext_traffic(self):
        manifest = (ROOT / "recompapp/src/main/AndroidManifest.xml").read_text(encoding="utf-8")
        self.assertIn('android:usesCleartextTraffic="false"', manifest)

    def test_no_high_risk_dropper_or_storage_permissions(self):
        manifest = (ROOT / "recompapp/src/main/AndroidManifest.xml").read_text(encoding="utf-8")
        self.assertNotIn("REQUEST_INSTALL_PACKAGES", manifest)
        self.assertNotIn("MANAGE_EXTERNAL_STORAGE", manifest)
        self.assertNotIn("UpdateApkProvider", manifest)


class PerformancePathV0118(unittest.TestCase):
    """v0.11.8 keeps v0.11.2.1 pacing/pinning plus incremental raster_state and unpinned helpers."""

    def test_runtime_optimizations_without_regressions(self):
        ffp = (RUNTIME / "d3d9_ffp.c").read_text(encoding="utf-8")
        self.assertIn("#define CHANGED(i)", ffp)
        self.assertIn("gl_raster_serial == dev->gl_state_serial", ffp)
        self.assertIn("dev->gl_key_program", ffp)
        self.assertIn("recomp_cpu_allow_all();", ffp)
        present = (RUNTIME / "d3d9_present.c").read_text(encoding="utf-8")
        self.assertIn("dev->gl_read_fb_bound", present)
        self.assertNotIn("prefer_fast_gl", present)
        self.assertIn("recomp_perfhint_set_target_ns(fps > 0 ? (1000000000LL / fps) : 16666667LL);", present)
        hint = (RUNTIME / "android_perfhint.c").read_text(encoding="utf-8")
        self.assertNotIn("g_gl_set", hint)
        diag = (RUNTIME / "recomp_diag.c").read_text(encoding="utf-8")
        self.assertNotIn("dladdr", diag)
        self.assertIn("recomp_cpu_allow_all();", diag)


class FixesV0119(unittest.TestCase):
    """v0.11.9: Clean diagnostics, HUD tooltips, peasant farming, map crash guards, LAN profile & Online PvP."""

    def test_clean_diagnostics_never_clobbered_with_zeros(self):
        diag = (RUNTIME / "recomp_diag.c").read_text(encoding="utf-8")
        self.assertIn("if (g_total_frames > 0) publish_locked(true);", diag)
        self.assertIn("finalize_window_locked();", diag)
        boot = (ROOT / "recompapp/src/main/java/org/battlerealms/recomp/BootActivity.java").read_text(encoding="utf-8")
        self.assertIn("nativeFlushDiagnostics();", boot)

    def test_touch_hud_tooltips_and_peasant_resource_harvest(self):
        touch = (RUNTIME / "game_touch.c").read_text(encoding="utf-8")
        self.assertIn("gesture.hud_hover = !popup && world && !event.mouse;", touch)
        self.assertIn("resource_harvest_hit(cpu)", touch)
        self.assertIn("selection_has_peasant(cpu)", touch)

    def test_custom_map_bitset_guards_and_pvp_tunnel(self):
        native = (RUNTIME / "game_native.c").read_text(encoding="utf-8")
        for fn in ("recomp_native_bitset_clear", "recomp_native_bitset_set", "recomp_native_bitset_set_all"):
            self.assertIn(fn, native)
        self.assertTrue((RUNTIME / "pvp_tunnel.c").is_file())
        self.assertTrue((ROOT / "recompapp/src/main/java/org/battlerealms/recomp/OnlinePvp.java").is_file())
        self.assertTrue((ROOT / "recompapp/src/main/java/org/battlerealms/recomp/PlayerProfile.java").is_file())

    def test_resume_recreates_egl_surface_and_preserves_running_session(self):
        plat = (RUNTIME / "gles_platform.c").read_text(encoding="utf-8")
        self.assertIn("if (!next && !window) return;", plat)
        self.assertIn("gles_surface_generation(void)", plat)
        self.assertIn("if (!onscreen_bound)", plat)
        present = (RUNTIME / "d3d9_present.c").read_text(encoding="utf-8")
        self.assertIn("dev->gl_surface_gen != surf_gen", present)
        user32 = (RUNTIME / "win32_user32.c").read_text(encoding="utf-8")
        self.assertIn("if (message == WM_ACTIVATEAPP)", user32)
        manifest = (ROOT / "recompapp/src/main/AndroidManifest.xml").read_text(encoding="utf-8")
        self.assertIn('android:launchMode="singleTask"', manifest)
        boot = (ROOT / "recompapp/src/main/java/org/battlerealms/recomp/BootActivity.java").read_text(encoding="utf-8")
        self.assertIn("if (guestStarted) {", boot)


if __name__ == "__main__":
    unittest.main()
