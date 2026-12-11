#ifndef RECOMP_GAME_NATIVE_H
#define RECOMP_GAME_NATIVE_H

#include "recomp_runtime.h"
#include "win32_abi.h"
#include <stdbool.h>

// Native bodies for pure, hot guest library routines. Each reproduces the
// guest's results and exit register state exactly; only the speed differs.
bool recomp_native_fnv1a(Cpu *cpu);
bool recomp_native_rintf(Cpu *cpu);
bool recomp_native_lrintf(Cpu *cpu);
bool recomp_native_ftol3(Cpu *cpu);
bool recomp_native_fmod(Cpu *cpu);
bool recomp_native_atan2(Cpu *cpu);
bool recomp_native_sqrt(Cpu *cpu);
bool recomp_native_clamped_acosf(Cpu *cpu);
bool recomp_native_sinf_xmm0(Cpu *cpu);
bool recomp_native_cosf_xmm0(Cpu *cpu);
bool recomp_native_vec3_length(Cpu *cpu);
bool recomp_native_vec3_normalize(Cpu *cpu);
bool recomp_native_copy_156(Cpu *cpu);
bool recomp_native_copy_20(Cpu *cpu);
bool recomp_native_frustum_sphere(Cpu *cpu);
bool recomp_native_mat4_identity(Cpu *cpu);
bool recomp_native_mat4_mul(Cpu *cpu);
bool recomp_native_quat_to_mat3(Cpu *cpu);
bool recomp_native_quat_slerp(Cpu *cpu);
bool recomp_native_swizzle_rgba(Cpu *cpu);
bool recomp_native_anim_positions(Cpu *cpu);
bool recomp_native_anim_normals(Cpu *cpu);
bool recomp_native_anim_uvs(Cpu *cpu);
bool recomp_native_draw_indexed_up(Cpu *cpu);
bool recomp_native_draw_primitive(Cpu *cpu);
bool recomp_native_draw_indexed(Cpu *cpu);
bool recomp_native_memset(Cpu *cpu);
bool recomp_native_memmove(Cpu *cpu);
bool recomp_native_memcmp(Cpu *cpu);
bool recomp_native_strlen(Cpu *cpu);
bool recomp_native_strcmp(Cpu *cpu);
bool recomp_native_trig_table_a(Cpu *cpu);
bool recomp_native_trig_table_b(Cpu *cpu);
bool recomp_native_fog_smooth_3x3(Cpu *cpu);
bool recomp_native_minimap_fog_mask(Cpu *cpu);
bool recomp_native_bitset_clear(Cpu *cpu);
bool recomp_native_bitset_set(Cpu *cpu);
bool recomp_native_bitset_set_all(Cpu *cpu);

// Prepare the last iteration of the lifted maximum-index scan.
bool recomp_native_index_prefix(Cpu *cpu);
// Can the real D3D device omit both disable operations and the null binding?
bool recomp_native_stage_idle(uint32_t device, uint32_t stage);

// Clean up an incomplete 1.60.1 texture upload without modifying the guest
// registers. The lifted function returns the HRESULT through its own epilogue.
void recomp_texture_upload_failed(Cpu *cpu, const char *operation, bool have_surfaces);
void recomp_discard_unpublished_texture(Cpu *cpu);

#endif
