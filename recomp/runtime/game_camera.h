#ifndef RECOMP_GAME_CAMERA_H
#define RECOMP_GAME_CAMERA_H

#include <stdint.h>

void recomp_camera_level(void);
void recomp_camera_refresh(void);
void recomp_camera_clamp(uint32_t eye_offset);

#endif
