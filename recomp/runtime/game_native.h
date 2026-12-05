#ifndef RECOMP_GAME_NATIVE_H
#define RECOMP_GAME_NATIVE_H

#include "recomp_runtime.h"
#include <stdbool.h>

// Native bodies for pure, hot guest library routines. Each reproduces the
// guest's results and exit register state exactly; only the speed differs.
bool recomp_native_fnv1a(Cpu *cpu);

#endif
