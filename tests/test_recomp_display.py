"""Test the presentation and inverse touch geometry without an Android device."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

RUNTIME = Path(__file__).resolve().parents[1] / "recomp/runtime"
CC = shutil.which("gcc") or shutil.which("clang")

HARNESS = r"""
#include <assert.h>
#include "gles_frame.h"

static void rect_is(GlesRect rect, int left, int top, int right, int bottom) {
    assert(rect.left == left && rect.top == top && rect.right == right && rect.bottom == bottom);
}

static void pixel_is(GlesFrame frame, float x, float y, int want_x, int want_y) {
    GlesPixel pixel = gles_frame_map_point(frame, x, y);
    assert(pixel.x == want_x && pixel.y == want_y);
}

int main(void) {
    uint32_t w = 2400, h = 1080;
    assert(gles_scaled_size(&w, &h, 75) && w == 1800 && h == 810);
    w = 2400; h = 1080;
    assert(gles_scaled_size(&w, &h, 60) && w == 1440 && h == 648);
    w = 1280; h = 720;
    assert(gles_scaled_size(&w, &h, 60) && w == 1066 && h == 600);
    w = 1920; h = 1080;
    assert(gles_scaled_size(&w, &h, 100) && w == 1920 && h == 1080);
    w = 0;
    assert(!gles_scaled_size(&w, &h, 75));

    // An offset source, a landscape notch on the left, and a wider display.
    GlesRect source = {32, 16, 832, 616};
    GlesRect safe = {60, 0, 2400, 1080};
    GlesFrame fit = gles_frame_layout(source, safe, 2400, 1080, false);
    rect_is(fit.destination, 510, 0, 1950, 1080);
    assert(!gles_frame_accepts_touch(fit, 20, 540));
    assert(gles_frame_accepts_touch(fit, 80, 540));  // allow safe-area overlays
    pixel_is(fit, 1230, 540, 432, 316);

    GlesFrame stretch = gles_frame_layout(source, safe, 2400, 1080, true);
    rect_is(stretch.destination, 0, 0, 2400, 1080);
    rect_is(stretch.source, 32, 16, 832, 616);
    rect_is(stretch.safe, 60, 0, 2400, 1080);
    assert(gles_frame_accepts_touch(stretch, 20, 540));
    assert(!gles_frame_accepts_touch(stretch, 2400, 540));
    pixel_is(stretch, 20, 540, 38, 316);
    pixel_is(stretch, 1200, 540, 432, 316);
    pixel_is(stretch, 2600, 1200, 831, 615);
    pixel_is(stretch, -1, -1, 32, 16);

    GlesFrame scaled = gles_frame_layout((GlesRect){0, 0, 1800, 810}, safe, 2400, 1080, true);
    pixel_is(scaled, 1200, 540, 900, 405);
    pixel_is(scaled, 2399, 1079, 1799, 809);

    // Rotating the phone can put the notch on the opposite edge.
    GlesRect flipped = {0, 0, 2340, 1080};
    fit = gles_frame_layout(source, flipped, 2400, 1080, false);
    rect_is(fit.destination, 450, 0, 1890, 1080);
    assert(!gles_frame_accepts_touch(fit, 2370, 810));
    stretch = gles_frame_layout(source, flipped, 2400, 1080, true);
    rect_is(stretch.destination, 0, 0, 2400, 1080);
    assert(gles_frame_accepts_touch(stretch, 2370, 810));
    pixel_is(stretch, 2370, 810, 822, 466);

    // A narrower (tablet-like) window must retain centered letterboxing in Fit.
    fit = gles_frame_layout((GlesRect){0, 0, 1920, 1080}, (GlesRect){0, 0, 1024, 768},
                            1024, 768, false);
    rect_is(fit.destination, 0, 96, 1024, 672);
    pixel_is(fit, 512, 384, 960, 540);
    return 0;
}
"""


@unittest.skipIf(CC is None, "no host C compiler")
class DisplayGeometry(unittest.TestCase):
    def test_fit_and_stretch_with_matching_touch_coordinates(self):
        with tempfile.TemporaryDirectory() as tmp:
            harness = Path(tmp) / "display.c"
            harness.write_text(HARNESS, encoding="ascii")
            executable = harness.with_suffix(".exe")
            build = subprocess.run(
                [CC, "-std=c11", "-Wall", "-Wextra", "-Werror", f"-I{RUNTIME}",
                 str(harness), "-lm", "-o", str(executable)],
                capture_output=True, text=True, timeout=20,
            )
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(executable)], capture_output=True, text=True, timeout=10)
            self.assertEqual(run.returncode, 0, run.stderr)


if __name__ == "__main__":
    unittest.main()
