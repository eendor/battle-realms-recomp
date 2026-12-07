#ifndef RECOMP_GAME_NATIVE_H
#define RECOMP_GAME_NATIVE_H

#include "recomp_runtime.h"
#include <stdbool.h>

// Native bodies for pure, hot guest library routines. Each reproduces the
// guest's results and exit register state exactly; only the speed differs.
bool recomp_native_fnv1a(Cpu *cpu);

// Clean up an incomplete 1.60.1 texture upload without modifying the guest
// registers. The lifted function returns the HRESULT through its own epilogue.
void recomp_texture_upload_failed(Cpu *cpu, const char *operation, bool have_surfaces);
void recomp_discard_unpublished_texture(Cpu *cpu);

#endif
