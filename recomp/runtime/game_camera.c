#include "game_camera.h"
#include "game_camera_math.h"
#include "game_touch.h"
#include "recomp_runtime.h"

#include <float.h>

enum {
    CameraEnabled = 0x842ff0,
    CameraX = 0x842ffc,
    CameraY = 0x843000,
    CameraLocked = 0x84301c,
    CameraDirty = 0x843020,
    CameraTerrain = 0x843024,
    CameraGridWidth = 0x843034,
    CameraGridHeight = 0x843038,
    CameraGrid = 0x843040,
    ScriptCamera = 0x843138,
    PickHalfWidth = 0x82c494,
    PickHalfHeight = 0x82c49c,
    PickNear = 0x82c4b0,
};

// Only the guest frame thread touches this cache. Reset at original level
// setup even if the allocator reuses the terrain or height grid address.
static struct {
    uint32_t terrain;
    float width, height;
    CameraRange relief;
    bool applied;
} level;

void recomp_camera_level(void) {
    level.terrain = 0;
    level.applied = false;
    if (!recomp_touch_enabled()) return;
    uint32_t terrain = recomp_read32(CameraTerrain);
    uint32_t grid = recomp_read32(CameraGrid);
    if (!terrain || !grid) return;

    uint32_t nx = recomp_read32(terrain + 0x564), ny = recomp_read32(terrain + 0x568);
    uint32_t width = recomp_read32(terrain + 0x56c), height = recomp_read32(terrain + 0x570);
    uint32_t vx = recomp_read32(terrain + 0x34);
    if (!vx || nx < 3 || nx > 257 || ny < 3 || ny > 257 ||
        width != 2 * (nx - 1) || height != 2 * (ny - 1)) return;

    // Intersect corner rays against the target's local terrain plane (z = 0)
    // rather than global map-wide height extrema, which otherwise inflate the
    // clamp margin by 2-3x on hilly maps and lock out spawns near map edges
    // even when zoomed in.
    level.width = (float)width;
    level.height = (float)height;
    level.relief = (CameraRange){ 0.0f, 0.0f };
    level.terrain = terrain;
}

static bool player_camera(void) {
    return recomp_touch_enabled() && level.terrain &&
           level.terrain == recomp_read32(CameraTerrain) &&
           recomp_read32(CameraEnabled) && !recomp_read32(CameraLocked) &&
           !recomp_read32(ScriptCamera);
}

void recomp_camera_refresh(void) {
    // The first player-controlled view may be left over from level setup,
    // when the guest's normal camera wasn't enabled yet.
    if (!level.applied && player_camera()) recomp_write32(CameraDirty, 1);
}

void recomp_camera_clamp(uint32_t eye_offset) {
    if (!player_camera()) {
        level.applied = false;
        return;
    }
    CameraVector eye = { recomp_read_f32(eye_offset), recomp_read_f32(eye_offset + 4),
                         recomp_read_f32(eye_offset + 8) };
    float near = recomp_read_f32(PickNear);
    if (!(near > 0)) return;
    float sx = recomp_read_f32(PickHalfWidth) / near;
    float sy = recomp_read_f32(PickHalfHeight) / near;
    CameraBounds bounds;
    // Don't keep rebuilding an unchanged view if this pose has no downward
    // footprint; the game's next camera movement will try it again.
    level.applied = true;
    if (!camera_pan_bounds(level.width, level.height, eye, sx, sy, level.relief, &bounds)) return;
    float x = recomp_read_f32(CameraX), y = recomp_read_f32(CameraY);
    if (!isfinite(x) || !isfinite(y)) return;
    float cx = fminf(bounds.x.hi, fmaxf(bounds.x.lo, x));
    float cy = fminf(bounds.y.hi, fmaxf(bounds.y.lo, y));
    if (cx != x) recomp_write_f32(CameraX, cx);
    if (cy != y) recomp_write_f32(CameraY, cy);
}
