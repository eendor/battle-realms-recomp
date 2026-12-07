#ifndef RECOMP_GLES_FRAME_H
#define RECOMP_GLES_FRAME_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct { int left, top, right, bottom; } GlesRect;
typedef struct { int x, y; } GlesPixel;
typedef struct {
    GlesRect source, destination, safe;
    bool stretched;
} GlesFrame;

// Keep the guest backbuffer and the Android HUD's safe area unchanged. Only
// the destination of the final blit changes when stretching is enabled.
static inline GlesFrame gles_frame_layout(GlesRect source, GlesRect safe,
                                          int width, int height, bool stretch) {
    if (stretch) return (GlesFrame){source, {0, 0, width, height}, safe, true};

    int sw = source.right - source.left, sh = source.bottom - source.top;
    int w = safe.right - safe.left, h = safe.bottom - safe.top;
    int shown_w = w, shown_h = h;
    if ((int64_t)w * sh > (int64_t)h * sw)
        shown_w = (int)((int64_t)h * sw / sh);
    else
        shown_h = (int)((int64_t)w * sh / sw);
    int left = safe.left + (w - shown_w) / 2;
    int top = safe.top + (h - shown_h) / 2;
    return (GlesFrame){source, {left, top, left + shown_w, top + shown_h}, safe, false};
}

static inline bool gles_rect_contains(GlesRect rect, float x, float y) {
    return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom;
}

static inline bool gles_frame_accepts_touch(GlesFrame frame, float x, float y) {
    return gles_rect_contains(frame.stretched ? frame.destination : frame.safe, x, y);
}

// Invert the destination blit (including non-uniform stretch), clamping to
// the last valid source pixel when a finger drags outside the image.
static inline GlesPixel gles_frame_map_point(GlesFrame frame, float x, float y) {
    GlesRect src = frame.source, dst = frame.destination;
    x = (x - dst.left) / (dst.right - dst.left);
    y = (y - dst.top) / (dst.bottom - dst.top);
    int w = src.right - src.left, h = src.bottom - src.top;
    return (GlesPixel){
        src.left + (int)fminf(fmaxf(x, 0) * w, w - 1),
        src.top + (int)fminf(fmaxf(y, 0) * h, h - 1),
    };
}

#endif
