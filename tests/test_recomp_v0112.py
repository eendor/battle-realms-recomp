"""v0.11.2: battle frame-rate fixes, the ANGLE shader cache and mouse/order input."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / "recomp/runtime"
FIXTURE = Path(__file__).resolve().parent / "fixtures/blob_cache"


def source(name):
    return (RUNTIME / name).read_text(encoding="utf-8")


class SourceRules(unittest.TestCase):
    def test_update_surface_does_not_wait_for_gl(self):
        device = source("d3d9_device.c")
        self.assertNotIn("D3D_GPU_METHOD(Device, UpdateSurface", device)
        body = device[device.index("D3D_METHOD(Device, UpdateSurface)"):]
        body = body[:body.index("\n}\n")]
        # The shadow copy is tried first; only GPU-sourced copies use gles_run.
        self.assertLess(body.index("d3d_try_copy_shadow"), body.index("gles_run"))

    def test_up_stream_fences_only_at_present(self):
        ffp = source("d3d9_ffp.c")
        upload = ffp[ffp.index("static size_t coherent_upload"):]
        upload = upload[:upload.index("\n}\n")]
        self.assertNotIn("glFenceSync", upload)
        present = source("d3d9_present.c")
        frame = present[present.index("uint32_t d3d_present_frame"):]
        self.assertLess(frame.index("d3d_fence_upload_streams"), frame.index("glBlitFramebuffer"))

    def test_guard_and_force_attack_turn_taps_into_orders(self):
        touch = source("game_touch.c")
        self.assertIn("GuardMode = 0x844934", touch)
        self.assertIn("ForceAttackMode = 0x844938", touch)
        finish = touch[touch.index("static void finish_world"):]
        finish = finish[:finish.index("\n}\n")]
        # Checked before the friendly-unit tap selects instead of ordering.
        self.assertLess(finish.index("order_pending()"), finish.index("friendly_hit"))

    def test_mouse_drag_draws_a_selection_box(self):
        touch = source("game_touch.c")
        self.assertRegex(touch, r"gesture\.mouse && gesture\.dragged && !gesture\.box && !order_pending\(\)\)\s*box_select\(\);")
        jni = (ROOT / "recompapp/src/main/cpp/jni_boot.c").read_text(encoding="utf-8")
        self.assertIn("recomp_touch_mouse_button(action, x, y, time_ms)", jni)

    def test_blob_cache_only_for_angle(self):
        platform = source("gles_platform.c")
        self.assertIn("if (provider == GPU_ANGLE) gles_blob_cache_attach(", platform)
        self.assertLess(platform.index("gles_blob_cache_attach(new_display"),
                        platform.index("eglCreateContext(new_display"))


GCC = shutil.which("gcc")
NDK_EGL = ROOT.parent / "android-ndk-r28c/toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/include"


@unittest.skipUnless(GCC and os.name == "nt" and (NDK_EGL / "EGL/egl.h").exists(),
                     "needs MinGW gcc and the NDK EGL headers")
class BlobCacheRoundTrip(unittest.TestCase):
    def test_entries_survive_a_new_process(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            for item in FIXTURE.iterdir():
                (shutil.copytree if item.is_dir() else shutil.copy)(item, tmp / item.name)
            for name in ("EGL", "KHR"):
                shutil.copytree(NDK_EGL / name, tmp / "stub" / name)
            for name in ("gles_blob_cache.c", "gles_blob_cache.h"):
                shutil.copy(RUNTIME / name, tmp / name)
            exe = tmp / "blob.exe"
            subprocess.run([GCC, "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                            "-Wno-format-truncation", "-Wno-attributes", "-DRECOMP_PACKAGED_GPU",
                            "-include", "shim.h", "-I.", "-Istub", "harness.c", "gles_blob_cache.c",
                            "-o", str(exe), "-lpthread"], cwd=tmp, check=True)
            cache = tmp / "cache"
            cache.mkdir()
            run = lambda *a: subprocess.run([str(exe), *a], cwd=tmp, check=True,
                                            capture_output=True, text=True).stdout
            self.assertIn("write ok", run("write", str(cache)))
            self.assertIn("read ok", run("read", str(cache)))
            h = 0xcbf29ce484222325
            for b in bytes([1]) * 20:
                h = ((h ^ b) * 0x100000001b3) & (2**64 - 1)
            blob = next(cache.glob(f"*/{h:016x}.blob"))
            data = bytearray(blob.read_bytes())
            data[-1] ^= 0xFF
            blob.write_bytes(data)
            self.assertIn("corrupt ok", run("corrupt", str(cache)))
            self.assertFalse(blob.exists())
            self.assertIn("version ok", run("empty", str(cache), "1.5 (ANGLE other)"))
            self.assertEqual(len(list(cache.iterdir())), 1)


if __name__ == "__main__":
    unittest.main()
