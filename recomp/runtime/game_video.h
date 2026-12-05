#ifndef RECOMP_GAME_VIDEO_H
#define RECOMP_GAME_VIDEO_H

#include "recomp_runtime.h"
#include <stdbool.h>

bool recomp_mobile_mode_encode(Cpu *cpu);
bool recomp_mobile_mode_decode(Cpu *cpu, bool render_abi);
bool recomp_mobile_mode_apply(Cpu *cpu);

#endif
