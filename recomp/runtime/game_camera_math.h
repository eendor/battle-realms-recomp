#ifndef RECOMP_GAME_CAMERA_MATH_H
#define RECOMP_GAME_CAMERA_MATH_H

#include <math.h>
#include <stdbool.h>

typedef struct { float x, y, z; } CameraVector;
typedef struct { float lo, hi; } CameraRange;
typedef struct { CameraRange x, y; } CameraBounds;

static inline CameraRange camera_axis(float size, float min_offset, float max_offset) {
    // Small inset for floating-point/terrain edge rounding, not a viewport crop.
    float lo = fmaxf(0, 0.25f - min_offset);
    float hi = fminf(size, size - 0.25f - max_offset);
    if (lo > hi) {
        // A very small map or an extreme scripted pose need not fit a whole
        // frustum. Balance the overhang rather than reversing the pan limits.
        lo = hi = fminf(size, fmaxf(0, (lo + hi) * 0.5f));
    }
    return (CameraRange){ lo, hi };
}

// eye is the original look-at eye minus its target. sx and sy are the
// horizontal and vertical slopes of the original corner pick rays.
// relief bounds the terrain perimeter's height relative to the target.
static inline bool camera_pan_bounds(float width, float height, CameraVector eye,
                                     float sx, float sy, CameraRange relief,
                                     CameraBounds *out) {
    float flat = hypotf(eye.x, eye.y);
    float length = hypotf(flat, eye.z);
    if (!(flat > 0 && eye.z > relief.hi && isfinite(length) &&
          isfinite(relief.lo) && relief.lo <= relief.hi &&
          sx > 0 && sy > 0 && width > 0 && height > 0))
        return false;

    CameraVector forward = { -eye.x / length, -eye.y / length, -eye.z / length };
    // Same axes as the guest's look-at matrix with world up = (0, 0, 1).
    CameraVector right = { -eye.y / flat, eye.x / flat, 0 };
    CameraVector up = { right.y * forward.z, -right.x * forward.z, flat / length };
    float x0 = INFINITY, x1 = -INFINITY, y0 = INFINITY, y1 = -INFINITY;
    for (int i = -1; i <= 1; i += 2) {
        for (int j = -1; j <= 1; j += 2) {
            float h = i * sx, v = j * sy;
            float dz = forward.z + v * up.z;
            if (!(dz < -0.0001f)) return false; // a horizon view is not a terrain footprint
            float dx = forward.x + h * right.x + v * up.x;
            float dy = forward.y + h * right.y + v * up.y;
            // A downward ray must be over the map by the highest possible
            // point of entry and still on it at the lowest possible exit.
            // A flat plane's projected footprint is a quadrilateral, so the
            // two sets of four corners also bound all interior rays.
            const float levels[] = { relief.lo, relief.hi };
            for (unsigned k = 0; k < 2; ++k) {
                float t = (levels[k] - eye.z) / dz;
                float x = eye.x + t * dx, y = eye.y + t * dy;
                if (!(isfinite(x) && isfinite(y))) return false;
                x0 = fminf(x0, x); x1 = fmaxf(x1, x);
                y0 = fminf(y0, y); y1 = fmaxf(y1, y);
            }
        }
    }
    *out = (CameraBounds){ camera_axis(width, x0, x1), camera_axis(height, y0, y1) };
    return true;
}

#endif
