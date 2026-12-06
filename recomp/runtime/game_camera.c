#include "game_camera.h"

// Let the game's own [0, width] x [0, height] map bounds in 0x4c3c6f govern
// camera panning so minimap jumps and two-finger panning can reach 100% of
// the map, including edge and corner spawns in Skirmish.
void recomp_camera_level(void) {
}

void recomp_camera_refresh(void) {
}

void recomp_camera_clamp(uint32_t eye_offset) {
    (void)eye_offset;
}
