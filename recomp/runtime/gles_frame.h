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

// The game needs an even render size and a 600-line minimum for its desktop UI.
static inline bool gles_scaled_size(uint32_t *width, uint32_t *height, int pct) {
    uint32_t w = *width, h = *height;
    if (!w || !h) return false;
    if (pct < 100) {
        w = (uint32_t)(((uint64_t)w * (uint64_t)pct + 50u) / 100u);
        h = (uint32_t)(((uint64_t)h * (uint64_t)pct + 50u) / 100u);
    }
    uint32_t max = w > h ? w : h;
    if (max > 4096) {
        w = (uint32_t)((uint64_t)w * 4096u / max);
        h = (uint32_t)((uint64_t)h * 4096u / max);
    }
    if (h && h < 600 && w * 600u <= 4096u * h) {
        w = (w * 600u + h / 2u) / h;
        h = 600;
    }
    *width = w & ~1u;
    *height = h & ~1u;
    return *width != 0 && *height != 0;
}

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
