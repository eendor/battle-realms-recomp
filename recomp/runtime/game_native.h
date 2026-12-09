#ifndef RECOMP_GAME_NATIVE_H
#define RECOMP_GAME_NATIVE_H

#include "recomp_runtime.h"
#include "win32_abi.h"
#include <stdbool.h>

// Native bodies for pure, hot guest library routines. Each reproduces the
// guest's results and exit register state exactly; only the speed differs.
bool recomp_native_fnv1a(Cpu *cpu);

// Prepare the last iteration of the lifted maximum-index scan.
bool recomp_native_index_prefix(Cpu *cpu);
// Can the real D3D device omit both disable operations and the null binding?
bool recomp_native_stage_idle(uint32_t device, uint32_t stage);

// Clean up an incomplete 1.60.1 texture upload without modifying the guest
// registers. The lifted function returns the HRESULT through its own epilogue.
void recomp_texture_upload_failed(Cpu *cpu, const char *operation, bool have_surfaces);
void recomp_discard_unpublished_texture(Cpu *cpu);

#endif
