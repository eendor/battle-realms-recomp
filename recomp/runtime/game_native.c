#include "game_native.h"
#include <math.h>
#include <string.h>

#ifdef __ANDROID__
#include <android/log.h>
#include "recomp_profile.h"
#endif

uint32_t d3d_release_object(uint32_t object);

// std::_Fnv1a_append_bytes(unsigned value, const unsigned char *first,
//                          size_t count) at 0x60693A, cdecl. It hashes every
// string key of the workbook loader's unordered_maps; profiling put the
// lifted byte loop at ~6% of boot.
//
// Guest exit state: EAX = ECX = hash, EDX = count (the loop index, or 0 when
// count is 0), ESI/EBP preserved, and flags from the final `cmp` of two
// equal values.
bool recomp_native_fnv1a(Cpu *cpu) {
    uint32_t hash = ARG32(0);
    const uint8_t *bytes = guest_ptr(ARG32(1));
    const uint32_t count = ARG32(2);
    for (uint32_t i = 0; i < count; ++i) hash = (hash ^ bytes[i]) * 0x01000193u;
    cpu->ecx = hash;
    cpu->edx = count;
    cpu->flags_op = FLAGS_SUB;
    cpu->flags_a = count;
    cpu->flags_b = count;
    cpu->flags_res = 0;
    cpu->flags_size = 4;
    cpu->flags_aux = 0;
    return_cdecl(cpu, hash);
    return true;
}

static inline float round_f32_by_mode(const Cpu *cpu, float x) {
    uint32_t mode = (cpu->mxcsr >> 13) & 3u;
    if (!mode) mode = (cpu->fpu_control >> 10) & 3u;
    switch (mode) {
        case 0:  return nearbyintf(x);
        case 1:  return floorf(x);
        case 2:  return ceilf(x);
        default: return truncf(x);
    }
}

// UCRT _rintf(float) at 0x74f6b0 (cdecl, returns float in x87 ST(0)).
// Without SSE4.1 roundss, lifted _rintf falls into a slow software fenv path
// (~10% of game-thread CPU in busy scenes).
bool recomp_native_rintf(Cpu *cpu) {
    float x = recomp_read_f32(cpu->esp + 4u);
    float r = isfinite(x) ? round_f32_by_mode(cpu, x) : x;
    cpu->st_top = (uint8_t)((cpu->st_top - 1u) & 7u);
    cpu->st[cpu->st_top] = (double)r;
    cpu->esp += 4u;
    return true;
}

// UCRT _lrintf(float) at 0x73a720 (cdecl, returns int32 in EAX).
bool recomp_native_lrintf(Cpu *cpu) {
    float x = recomp_read_f32(cpu->esp + 4u);
    if (x == 0.0f || !isfinite(x)) {
        cpu->eax = 0u;
    } else {
        float r = round_f32_by_mode(cpu, x);
        if (r >= -2147483648.0f && r < 2147483648.0f) {
            cpu->eax = (uint32_t)(int32_t)r;
        } else if (r == 2147483648.0f) {
            cpu->eax = 0x80000000u;
        } else {
            cpu->eax = 0u;
        }
    }
    cpu->esp += 4u;
    return true;
}

// MSVC __ftol3 at 0x730660: converts float in XMM0 to signed int64 in EDX:EAX.
bool recomp_native_ftol3(Cpu *cpu) {
    uint32_t u = cpu->xmm[0].u32[0];
    float x = cpu->xmm[0].f32[0];
    if ((u << 1) < 0x9e000000u) {
        int32_t v = (int32_t)x;
        cpu->eax = (uint32_t)v;
        cpu->edx = (uint32_t)(v >> 31);
    } else if ((u << 1) < 0xbe000000u) {
        int64_t v = (int64_t)x;
        cpu->eax = (uint32_t)v;
        cpu->edx = (uint32_t)((uint64_t)v >> 32);
    } else {
        cpu->eax = 0u;
        cpu->edx = 0x80000000u;
    }
    cpu->esp += 4u;
    return true;
}

// UCRT fmod(double x, double y) at 0x73fec0 (cdecl, returns double in ST(0)).
bool recomp_native_fmod(Cpu *cpu) {
    double x = recomp_read_f64(cpu->esp + 4u);
    double y = recomp_read_f64(cpu->esp + 12u);
    cpu->st_top = (uint8_t)((cpu->st_top - 1u) & 7u);
    cpu->st[cpu->st_top] = fmod(x, y);
    cpu->esp += 4u;
    return true;
}

// UCRT atan2(double y, double x) at 0x73b770 (cdecl, returns double in ST(0)).
bool recomp_native_atan2(Cpu *cpu) {
    double y = recomp_read_f64(cpu->esp + 4u);
    double x = recomp_read_f64(cpu->esp + 12u);
    cpu->st_top = (uint8_t)((cpu->st_top - 1u) & 7u);
    cpu->st[cpu->st_top] = atan2(y, x);
    cpu->esp += 4u;
    return true;
}

// UCRT sqrt(double x) at 0x73a710 (cdecl, returns double in ST(0)).
bool recomp_native_sqrt(Cpu *cpu) {
    double x = recomp_read_f64(cpu->esp + 4u);
    cpu->st_top = (uint8_t)((cpu->st_top - 1u) & 7u);
    cpu->st[cpu->st_top] = sqrt(x);
    cpu->esp += 4u;
    return true;
}

// Clamped acosf(xmm0) -> xmm0 at 0x4d8807.
bool recomp_native_clamped_acosf(Cpu *cpu) {
    float x = cpu->xmm[0].f32[0];
    if (x < -1.0f) x = -1.0f;
    else if (x > 1.0f) x = 1.0f;
    cpu->xmm[0].u64[0] = 0;
    cpu->xmm[0].u64[1] = 0;
    cpu->xmm[0].f32[0] = (float)acos((double)x);
    cpu->esp += 4u;
    return true;
}

// sinf_wrapper(xmm0) -> xmm0 at 0x4e01d5.
bool recomp_native_sinf_xmm0(Cpu *cpu) {
    float x = cpu->xmm[0].f32[0];
    cpu->xmm[0].u64[0] = 0;
    cpu->xmm[0].u64[1] = 0;
    cpu->xmm[0].f32[0] = (float)sin((double)x);
    cpu->esp += 4u;
    return true;
}

// cosf_wrapper(xmm0) -> xmm0 at 0x4e01fb.
bool recomp_native_cosf_xmm0(Cpu *cpu) {
    float x = cpu->xmm[0].f32[0];
    cpu->xmm[0].u64[0] = 0;
    cpu->xmm[0].u64[1] = 0;
    cpu->xmm[0].f32[0] = (float)cos((double)x);
    cpu->esp += 4u;
    return true;
}

// Quaternion -> 3x3 rotation matrix at 0x68ce37 (thiscall, ret 4).
bool recomp_native_quat_to_mat3(Cpu *cpu) {
    uint32_t m_addr = cpu->ecx;
    uint32_t q_addr = recomp_read32(cpu->esp + 4u);
    if (m_addr < 0x10000u || q_addr < 0x10000u ||
        (uint64_t)m_addr + 44ull > RECOMP_GUEST_SIZE ||
        (uint64_t)q_addr + 16ull > RECOMP_GUEST_SIZE) return false;
    uint8_t *mem = recomp_guest_memory(cpu);
    float q[4];
    memcpy(q, mem + q_addr, 16);
    float w = q[0], x = q[1], y = q[2], z = q[3];
    float x2 = x + x, y2 = y + y, z2 = z + z;
    float xx = x * x2, xy = x * y2, xz = x * z2;
    float yy = y * y2, yz = y * z2, zz = z * z2;
    float wx = w * x2, wy = w * y2, wz = w * z2;
    float r0[3] = { 1.0f - (zz + yy), wz + xy, xz - wy };
    float r1[3] = { xy - wz, 1.0f - (zz + xx), wx + yz };
    float r2[3] = { wy + xz, yz - wx, 1.0f - (yy + xx) };
    memcpy(mem + m_addr + 0x00u, r0, 12);
    memcpy(mem + m_addr + 0x10u, r1, 12);
    memcpy(mem + m_addr + 0x20u, r2, 12);
    cpu->esp += 8u;
    return true;
}

// Quaternion SLERP at 0x68d807 (thiscall(out, a, b), t in xmm3, ret 8).
bool recomp_native_quat_slerp(Cpu *cpu) {
    uint32_t out_addr = cpu->ecx;
    uint32_t a_addr = recomp_read32(cpu->esp + 4u);
    uint32_t b_addr = recomp_read32(cpu->esp + 8u);
    if (out_addr < 0x10000u || a_addr < 0x10000u || b_addr < 0x10000u ||
        (uint64_t)out_addr + 16ull > RECOMP_GUEST_SIZE ||
        (uint64_t)a_addr + 16ull > RECOMP_GUEST_SIZE ||
        (uint64_t)b_addr + 16ull > RECOMP_GUEST_SIZE) return false;
    uint8_t *mem = recomp_guest_memory(cpu);
    float a[4], b[4];
    memcpy(a, mem + a_addr, 16);
    memcpy(b, mem + b_addr, 16);
    float t = cpu->xmm[3].f32[0];
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    float dot = a[1] * b[1] + a[2] * b[2] + a[3] * b[3] + a[0] * b[0];
    if (dot < 0.0f) {
        dot = -dot;
        b[0] = -b[0]; b[1] = -b[1]; b[2] = -b[2]; b[3] = -b[3];
    }
    float w0 = 1.0f - t;
    float w1 = t;
    if (1.0 - (double)dot > 9.99999993922529e-09) {
        float cdot = dot > 1.0f ? 1.0f : (dot < -1.0f ? -1.0f : dot);
        float omega = (float)acos((double)cdot);
        float sin_omega = (float)sin((double)omega);
        w0 = (float)sin((double)(w0 * omega)) / sin_omega;
        w1 = (float)sin((double)(w1 * omega)) / sin_omega;
    }
    float res[4] = {
        w0 * a[0] + w1 * b[0],
        w0 * a[1] + w1 * b[1],
        w0 * a[2] + w1 * b[2],
        w0 * a[3] + w1 * b[3],
    };
    memcpy(mem + out_addr, res, 16);
    cpu->esp += 12u;
    return true;
}

// Keyframe vertex position lerp + scatter inside sub_641E9D (hooked at 0x641f32).
bool recomp_native_anim_positions(Cpu *cpu) {
    uint8_t *mem = recomp_guest_memory(cpu);
    uint32_t mesh = cpu->ebx;
    uint32_t anim_idx = cpu->esi;
    uint32_t frameB_addr = cpu->eax;
    uint32_t frameA_addr = recomp_mem_read32(mem, cpu->ebp - 0x14u);
    uint32_t self = recomp_mem_read32(mem, cpu->ebp - 0x24u);
    uint32_t total = recomp_mem_read32(mem, cpu->ebp - 0x18u);
    uint32_t anim_count = recomp_mem_read32(mem, cpu->ebp - 0x0cu);
    uint32_t static_addr = recomp_mem_read32(mem, cpu->ebp - 0x30u);
    uint32_t out_vb = recomp_mem_read32(mem, cpu->ebp + 0x08u);
    uint32_t anim_table = recomp_mem_read32(mem, mesh + 0xa4u);
    uint32_t counts_addr = recomp_mem_read32(mem, mesh + 0x84u);
    uint32_t indices_addr = recomp_mem_read32(mem, mesh + 0x94u);
    if (!out_vb || !counts_addr || !indices_addr || !anim_table) return false;
    uint32_t flags = recomp_mem_read32(mem, anim_table + anim_idx * 0x3cu + 0x1cu);
    const uint32_t *counts = (const uint32_t *)(mem + counts_addr);
    const uint32_t *indices = (const uint32_t *)(mem + indices_addr);
    uint8_t *out = mem + out_vb;
    uint32_t idx_pos = 0;

    if (anim_count) {
        if (!frameA_addr) return false;
        const float *fa = (const float *)(mem + frameA_addr);
        if ((flags & 0x101u) == 0x101u) {
            if (!frameB_addr) return false;
            const float *fb = (const float *)(mem + frameB_addr);
            float t = recomp_mem_read_f32(mem, self + 0xb4u);
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            float *temp = NULL;
            if (recomp_mem_read32(mem, self + 4u) != 0u) {
                uint32_t t_addr = recomp_mem_read32(mem, self)
                    ? recomp_mem_read32(mem, recomp_mem_read32(mem, self + 0xcu) + 0x14u)
                    : recomp_mem_read32(mem, self + 0x20u);
                if (!t_addr) return false;
                temp = (float *)(mem + t_addr);
            }
            for (uint32_t v = 0; v < anim_count; ++v) {
                float p[3] = {
                    (fb[v * 3 + 0] - fa[v * 3 + 0]) * t + fa[v * 3 + 0],
                    (fb[v * 3 + 1] - fa[v * 3 + 1]) * t + fa[v * 3 + 1],
                    (fb[v * 3 + 2] - fa[v * 3 + 2]) * t + fa[v * 3 + 2],
                };
                if (temp) memcpy(temp + v * 3, p, 12);
                uint32_t n = counts[v];
                for (uint32_t k = 0; k < n; ++k)
                    memcpy(out + (size_t)indices[idx_pos++] * 40u, p, 12);
            }
        } else {
            for (uint32_t v = 0; v < anim_count; ++v) {
                const float *p = fa + v * 3;
                uint32_t n = counts[v];
                for (uint32_t k = 0; k < n; ++k)
                    memcpy(out + (size_t)indices[idx_pos++] * 40u, p, 12);
            }
        }
    }
    if (anim_count < total) {
        if (!static_addr) return false;
        const float *st = (const float *)(mem + static_addr);
        for (uint32_t v = anim_count; v < total; ++v) {
            const float *p = st + v * 3;
            uint32_t n = counts[v];
            for (uint32_t k = 0; k < n; ++k)
                memcpy(out + (size_t)indices[idx_pos++] * 40u, p, 12);
        }
    }
    return true;
}

// Keyframe vertex normal lerp + scatter inside sub_642211 (hooked at 0x64229e).
bool recomp_native_anim_normals(Cpu *cpu) {
    uint8_t *mem = recomp_guest_memory(cpu);
    uint32_t mesh = cpu->ebx;
    uint32_t anim_idx = cpu->esi;
    uint32_t frameB_addr = cpu->eax;
    uint32_t frameA_addr = recomp_mem_read32(mem, cpu->ebp - 0x14u);
    uint32_t self = recomp_mem_read32(mem, cpu->ebp - 0x18u);
    uint32_t total = recomp_mem_read32(mem, cpu->ebp - 0x08u);
    uint32_t anim_count = recomp_mem_read32(mem, cpu->ebp - 0x10u);
    uint32_t static_addr = recomp_mem_read32(mem, cpu->ebp - 0x20u);
    uint32_t out_vb = recomp_mem_read32(mem, cpu->ebp + 0x08u);
    uint32_t anim_table = recomp_mem_read32(mem, mesh + 0xa4u);
    uint32_t counts_addr = recomp_mem_read32(mem, mesh + 0x88u);
    uint32_t indices_addr = recomp_mem_read32(mem, mesh + 0x98u);
    if (!out_vb || !counts_addr || !indices_addr || !anim_table) return false;
    uint32_t flags = recomp_mem_read32(mem, anim_table + anim_idx * 0x3cu + 0x1cu);
    const uint32_t *counts = (const uint32_t *)(mem + counts_addr);
    const uint32_t *indices = (const uint32_t *)(mem + indices_addr);
    uint8_t *out = mem + out_vb + 0x0cu;
    uint32_t idx_pos = 0;

    if (anim_count) {
        if (!frameA_addr) return false;
        const float *fa = (const float *)(mem + frameA_addr);
        if ((flags & 0x202u) == 0x202u) {
            if (!frameB_addr) return false;
            const float *fb = (const float *)(mem + frameB_addr);
            float t = recomp_mem_read_f32(mem, self + 0xb4u);
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            for (uint32_t v = 0; v < anim_count; ++v) {
                float p[3] = {
                    (fb[v * 3 + 0] - fa[v * 3 + 0]) * t + fa[v * 3 + 0],
                    (fb[v * 3 + 1] - fa[v * 3 + 1]) * t + fa[v * 3 + 1],
                    (fb[v * 3 + 2] - fa[v * 3 + 2]) * t + fa[v * 3 + 2],
                };
                uint32_t n = counts[v];
                for (uint32_t k = 0; k < n; ++k)
                    memcpy(out + (size_t)indices[idx_pos++] * 40u, p, 12);
            }
        } else {
            for (uint32_t v = 0; v < anim_count; ++v) {
                const float *p = fa + v * 3;
                uint32_t n = counts[v];
                for (uint32_t k = 0; k < n; ++k)
                    memcpy(out + (size_t)indices[idx_pos++] * 40u, p, 12);
            }
        }
    }
    if (anim_count < total) {
        if (!static_addr) return false;
        const float *st = (const float *)(mem + static_addr);
        for (uint32_t v = anim_count; v < total; ++v) {
            const float *p = st + v * 3;
            uint32_t n = counts[v];
            for (uint32_t k = 0; k < n; ++k)
                memcpy(out + (size_t)indices[idx_pos++] * 40u, p, 12);
        }
    }
    return true;
}

// Keyframe vertex UV lerp + scatter inside sub_642615 (hooked at 0x642698).
bool recomp_native_anim_uvs(Cpu *cpu) {
    uint8_t *mem = recomp_guest_memory(cpu);
    uint32_t mesh = cpu->ebx;
    uint32_t anim_idx = cpu->esi;
    uint32_t frameB_addr = cpu->eax;
    uint32_t frameA_addr = recomp_mem_read32(mem, cpu->ebp - 0x0cu);
    uint32_t self = recomp_mem_read32(mem, cpu->ebp - 0x04u);
    uint32_t total = recomp_mem_read32(mem, cpu->ebp - 0x1cu);
    uint32_t anim_count = recomp_mem_read32(mem, cpu->ebp - 0x14u);
    uint32_t static_addr = recomp_mem_read32(mem, cpu->ebp - 0x18u);
    uint32_t out_vb = recomp_mem_read32(mem, cpu->ebp + 0x08u);
    uint32_t anim_table = recomp_mem_read32(mem, mesh + 0xa4u);
    uint32_t counts_addr = recomp_mem_read32(mem, mesh + 0x90u);
    uint32_t indices_addr = recomp_mem_read32(mem, mesh + 0xa0u);
    if (!out_vb || !counts_addr || !indices_addr || !anim_table) return false;
    uint32_t flags = recomp_mem_read32(mem, anim_table + anim_idx * 0x3cu + 0x1cu);
    const uint32_t *counts = (const uint32_t *)(mem + counts_addr);
    const uint32_t *indices = (const uint32_t *)(mem + indices_addr);
    uint8_t *out = mem + out_vb + 0x20u;
    uint32_t idx_pos = 0;

    if (anim_count) {
        if (!frameA_addr) return false;
        const float *fa = (const float *)(mem + frameA_addr);
        if ((flags & 0x808u) == 0x808u) {
            if (!frameB_addr) return false;
            const float *fb = (const float *)(mem + frameB_addr);
            float t = recomp_mem_read_f32(mem, self + 0xb4u);
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            for (uint32_t v = 0; v < anim_count; ++v) {
                float p[2] = {
                    (fb[v * 2 + 0] - fa[v * 2 + 0]) * t + fa[v * 2 + 0],
                    (fb[v * 2 + 1] - fa[v * 2 + 1]) * t + fa[v * 2 + 1],
                };
                uint32_t n = counts[v];
                for (uint32_t k = 0; k < n; ++k)
                    memcpy(out + (size_t)indices[idx_pos++] * 40u, p, 8);
            }
        } else {
            for (uint32_t v = 0; v < anim_count; ++v) {
                const float *p = fa + v * 2;
                uint32_t n = counts[v];
                for (uint32_t k = 0; k < n; ++k)
                    memcpy(out + (size_t)indices[idx_pos++] * 40u, p, 8);
            }
        }
    }
    if (anim_count < total) {
        if (!static_addr) return false;
        const float *st = (const float *)(mem + static_addr);
        for (uint32_t v = anim_count; v < total; ++v) {
            const float *p = st + v * 2;
            uint32_t n = counts[v];
            for (uint32_t k = 0; k < n; ++k)
                memcpy(out + (size_t)indices[idx_pos++] * 40u, p, 8);
        }
    }
    return true;
}

// Native UCRT _memset at 0x731710 (cdecl).
bool recomp_native_memset(Cpu *cpu) {
    uint32_t dst = recomp_read32(cpu->esp + 4u);
    int val = (int)(recomp_read32(cpu->esp + 8u) & 0xFFu);
    uint32_t n = recomp_read32(cpu->esp + 12u);
    if (n) {
        if (dst < 0x10000u || (uint64_t)dst + (uint64_t)n > RECOMP_GUEST_SIZE) return false;
        memset(recomp_guest_memory(cpu) + dst, val, n);
    }
    cpu->eax = dst;
    cpu->esp += 4u;
    return true;
}

// Native UCRT _memmove at 0x731870 (cdecl).
bool recomp_native_memmove(Cpu *cpu) {
    uint32_t dst = recomp_read32(cpu->esp + 4u);
    uint32_t src = recomp_read32(cpu->esp + 8u);
    uint32_t n = recomp_read32(cpu->esp + 12u);
    if (n) {
        if (dst < 0x10000u || src < 0x10000u ||
            (uint64_t)dst + (uint64_t)n > RECOMP_GUEST_SIZE ||
            (uint64_t)src + (uint64_t)n > RECOMP_GUEST_SIZE) return false;
        uint8_t *mem = recomp_guest_memory(cpu);
        memmove(mem + dst, mem + src, n);
    }
    cpu->eax = dst;
    cpu->esp += 4u;
    return true;
}

// Native UCRT _memcmp at 0x731e13 (cdecl, returns -1 / 0 / 1).
bool recomp_native_memcmp(Cpu *cpu) {
    uint32_t a = recomp_read32(cpu->esp + 4u);
    uint32_t b = recomp_read32(cpu->esp + 8u);
    uint32_t n = recomp_read32(cpu->esp + 12u);
    int r = 0;
    if (n) {
        if (a < 0x10000u || b < 0x10000u ||
            (uint64_t)a + (uint64_t)n > RECOMP_GUEST_SIZE ||
            (uint64_t)b + (uint64_t)n > RECOMP_GUEST_SIZE) return false;
        uint8_t *mem = recomp_guest_memory(cpu);
        r = memcmp(mem + a, mem + b, n);
    }
    cpu->eax = (r < 0) ? 0xFFFFFFFFu : (r > 0 ? 1u : 0u);
    cpu->esp += 4u;
    return true;
}

// Native UCRT _strlen at 0x739d30 (cdecl).
bool recomp_native_strlen(Cpu *cpu) {
    uint32_t s = recomp_read32(cpu->esp + 4u);
    if (s < 0x10000u || s >= RECOMP_GUEST_SIZE) return false;
    size_t limit = (size_t)(RECOMP_GUEST_SIZE - s);
    size_t len = strnlen((const char *)(recomp_guest_memory(cpu) + s), limit);
    if (len == limit) return false;
    cpu->eax = (uint32_t)len;
    cpu->esp += 4u;
    return true;
}

// Native UCRT _strcmp at 0x73fe30 (cdecl, returns -1 / 0 / 1).
bool recomp_native_strcmp(Cpu *cpu) {
    uint32_t a = recomp_read32(cpu->esp + 4u);
    uint32_t b = recomp_read32(cpu->esp + 8u);
    if (a < 0x10000u || b < 0x10000u ||
        a >= RECOMP_GUEST_SIZE || b >= RECOMP_GUEST_SIZE) return false;
    uint8_t *mem = recomp_guest_memory(cpu);
    int r = strcmp((const char *)(mem + a), (const char *)(mem + b));
    cpu->eax = (r < 0) ? 0xFFFFFFFFu : (r > 0 ? 1u : 0u);
    cpu->esp += 4u;
    return true;
}

static inline bool native_trig_table_lookup(Cpu *cpu, uint32_t table_ptr_addr) {
    uint8_t *mem = recomp_guest_memory(cpu);
    uint32_t tbl = recomp_mem_read32(mem, table_ptr_addr);
    if (tbl < 0x10000u || (uint64_t)tbl + 3600ull * 4ull > RECOMP_GUEST_SIZE) return false;
    int32_t r = (int32_t)cpu->ecx % 3600;
    if (r < 0) r += 3600;
    cpu->xmm[0].u64[0] = 0;
    cpu->xmm[0].u64[1] = 0;
    cpu->xmm[0].u32[0] = recomp_mem_read32(mem, tbl + (uint32_t)r * 4u);
    cpu->esp += 4u;
    return true;
}

// 3600-entry trig lookup tables at 0x691e92 and 0x691ecc (used 3x/vertex in 0x5b8807).
bool recomp_native_trig_table_a(Cpu *cpu) { return native_trig_table_lookup(cpu, 0x82cca8u); }
bool recomp_native_trig_table_b(Cpu *cpu) { return native_trig_table_lookup(cpu, 0x831300u); }

// 3x3 bitset neighbor smoothing filter for fog-of-war at 0x50d2ba (stdcall/thiscall, ret 8).
bool recomp_native_fog_smooth_3x3(Cpu *cpu) {
    uint8_t *mem = recomp_guest_memory(cpu);
    uint32_t tile = recomp_mem_read32(mem, cpu->esp + 4u);
    uint32_t bits_addr = recomp_mem_read32(mem, cpu->esp + 8u);
    uint32_t w = recomp_mem_read32(mem, 0x842d10u);
    uint32_t h = recomp_mem_read32(mem, 0x842d14u);
    if (!w || !h || bits_addr < 0x10000u) return false;
    uint64_t total = (uint64_t)w * (uint64_t)h;
    if ((uint64_t)tile >= total) return false;
    uint64_t words = (total + 31ull) >> 5;
    if ((uint64_t)bits_addr + words * 4ull > RECOMP_GUEST_SIZE) return false;
    const uint32_t *bits = (const uint32_t *)(mem + bits_addr);
    int32_t row = (int32_t)(tile / w);
    int32_t col = (int32_t)(tile % w);
    uint32_t sum = 0;
    for (int32_t dr = -1; dr <= 1; ++dr) {
        int32_t r = row + dr;
        if (r < 0 || r >= (int32_t)h) {
            sum += 3u;
            continue;
        }
        uint32_t row_off = (uint32_t)r * w;
        for (int32_t dc = -1; dc <= 1; ++dc) {
            int32_t c = col + dc;
            if (c < 0 || c >= (int32_t)w) {
                sum += 1u;
            } else {
                uint32_t idx = row_off + (uint32_t)c;
                sum += (bits[idx >> 5] >> (idx & 31u)) & 1u;
            }
        }
    }
    cpu->eax = (sum * 254u) / 9u;
    cpu->esp += 12u;
    return true;
}

// Minimap fog-of-war pixel masking double-loop inside sub_54CC33 (hooked at 0x54cd64).
bool recomp_native_minimap_fog_mask(Cpu *cpu) {
    uint8_t *mem = recomp_guest_memory(cpu);
    uint32_t dst_addr = recomp_mem_read32(mem, cpu->ebp - 0x30u);
    uint32_t src_addr = recomp_mem_read32(mem, cpu->ebp - 0x34u);
    uint32_t bitset_addr = recomp_mem_read32(mem, cpu->ebp - 0x3cu);
    uint32_t dim = recomp_mem_read32(mem, 0x873884u);
    uint32_t x_start = recomp_mem_read32(mem, cpu->ebp - 0x20u);
    uint32_t x_end = recomp_mem_read32(mem, cpu->ebp - 0x04u);
    uint32_t y = cpu->esi;
    uint32_t y_end = recomp_mem_read32(mem, cpu->ebp - 0x0cu);
    uint32_t map_w = recomp_mem_read32(mem, cpu->ebp - 0x24u);
    uint32_t map_h = recomp_mem_read32(mem, cpu->ebp - 0x18u);
    uint32_t stride = recomp_mem_read32(mem, cpu->ebp - 0x2cu);
    if (dst_addr < 0x10000u || src_addr < 0x10000u || bitset_addr < 0x10000u || !dim)
        return false;
    uint64_t pixels = (uint64_t)y_end * (uint64_t)dim;
    if ((uint64_t)dst_addr + pixels * 4ull > RECOMP_GUEST_SIZE ||
        (uint64_t)src_addr + pixels * 4ull > RECOMP_GUEST_SIZE)
        return false;
    uint64_t max_bits = ((uint64_t)map_h + 1ull) * (uint64_t)stride + (uint64_t)map_w + 1ull;
    if ((uint64_t)bitset_addr + ((max_bits + 31ull) >> 5) * 4ull > RECOMP_GUEST_SIZE)
        return false;
    float fy = recomp_mem_read_f32(mem, cpu->ebp - 0x14u);
    float dfy = recomp_mem_read_f32(mem, cpu->ebp - 0x4cu);
    float fx0 = recomp_mem_read_f32(mem, cpu->ebp - 0x1cu);
    float dfx = recomp_mem_read_f32(mem, cpu->ebp - 0x44u);
    float max_fy = (float)map_h;
    float max_fx = (float)map_w;
    uint32_t *dst_base = (uint32_t *)(mem + dst_addr);
    const uint32_t *src_base = (const uint32_t *)(mem + src_addr);
    const uint32_t *bitset = (const uint32_t *)(mem + bitset_addr);

    for (; y < y_end; ++y, fy += dfy) {
        if (fy > max_fy) break;
        if (fy < 0.0f || x_start >= x_end) continue;
        uint32_t row_base = (map_h - (uint32_t)(int32_t)fy) * stride;
        uint32_t off = y * dim + x_start;
        uint32_t *dst = dst_base + off;
        const uint32_t *src = src_base + off;
        float fx = fx0;
        for (uint32_t x = x_start; x < x_end; ++x, ++dst, ++src, fx += dfx) {
            if (fx > max_fx) break;
            if (fx < 0.0f) continue;
            uint32_t idx = (uint32_t)(int32_t)fx + row_base;
            if (!(bitset[idx >> 5] & (1u << (idx & 31u))))
                *dst = *src;
        }
    }
    return true;
}

// BitSet::ClearBit(idx) at 0x4db55f, BitSet::SetBit(idx) at 0x4db58f, and
// BitSet::SetAll() at 0x4db605. Adds null-pointer and bounds guards so
// broken legacy .sam/.bre custom map headers cannot SIGSEGV on [esi+8] == 0.
bool recomp_native_bitset_clear(Cpu *cpu) {
    uint32_t self = cpu->ecx;
    uint32_t idx = recomp_read32(cpu->esp + 4u);
    if (self >= 0x10000u && (uint64_t)self + 12ull <= RECOMP_GUEST_SIZE) {
        uint8_t *mem = recomp_guest_memory(cpu);
        uint32_t bits = recomp_mem_read32(mem, self + 8u);
        uint32_t cap = recomp_mem_read32(mem, self + 4u);
        uint64_t word_addr = (uint64_t)bits + (uint64_t)(idx >> 5) * 4ull;
        if (bits >= 0x10000u && word_addr + 4ull <= RECOMP_GUEST_SIZE &&
            (cap == 0 || idx <= (cap | 31u))) {
            uint32_t mask = 1u << (idx & 31u);
            uint32_t w = recomp_mem_read32(mem, (uint32_t)word_addr);
            if (w & mask) {
                recomp_mem_write32(mem, self, recomp_mem_read32(mem, self) - 1u);
                recomp_mem_write32(mem, (uint32_t)word_addr, w & ~mask);
            }
        }
    }
    cpu->esp += 8u;
    return true;
}

bool recomp_native_bitset_set(Cpu *cpu) {
    uint32_t self = cpu->ecx;
    uint32_t idx = recomp_read32(cpu->esp + 4u);
    if (self >= 0x10000u && (uint64_t)self + 12ull <= RECOMP_GUEST_SIZE) {
        uint8_t *mem = recomp_guest_memory(cpu);
        uint32_t bits = recomp_mem_read32(mem, self + 8u);
        uint32_t cap = recomp_mem_read32(mem, self + 4u);
        uint64_t word_addr = (uint64_t)bits + (uint64_t)(idx >> 5) * 4ull;
        if (bits >= 0x10000u && word_addr + 4ull <= RECOMP_GUEST_SIZE &&
            (cap == 0 || idx <= (cap | 31u))) {
            uint32_t mask = 1u << (idx & 31u);
            uint32_t w = recomp_mem_read32(mem, (uint32_t)word_addr);
            if (!(w & mask)) {
                recomp_mem_write32(mem, self, recomp_mem_read32(mem, self) + 1u);
                recomp_mem_write32(mem, (uint32_t)word_addr, w | mask);
            }
        }
    }
    cpu->esp += 8u;
    return true;
}

bool recomp_native_bitset_set_all(Cpu *cpu) {
    uint32_t self = cpu->ecx;
    if (self >= 0x10000u && (uint64_t)self + 12ull <= RECOMP_GUEST_SIZE) {
        uint8_t *mem = recomp_guest_memory(cpu);
        uint32_t count = recomp_mem_read32(mem, self + 4u);
        uint32_t bits = recomp_mem_read32(mem, self + 8u);
        uint64_t bytes = ((uint64_t)(count >> 5) + 1ull) * 4ull;
        if (bits >= 0x10000u && (uint64_t)bits + bytes <= RECOMP_GUEST_SIZE) {
            memset(mem + bits, 0xFF, (size_t)bytes);
            recomp_mem_write32(mem, self, count);
        }
    }
    cpu->esp += 4u;
    return true;
}

// Vec3::Length() at 0x49c64e (thiscall, returns length in xmm0, ret).
bool recomp_native_vec3_length(Cpu *cpu) {
    uint32_t addr = cpu->ecx;
    if (addr < 0x10000u || (uint64_t)addr + 12ull > RECOMP_GUEST_SIZE) return false;
    float v[3];
    memcpy(v, recomp_guest_memory(cpu) + addr, 12);
    float len = (float)sqrt((double)(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
    cpu->xmm[0].u64[0] = 0;
    cpu->xmm[0].u64[1] = 0;
    cpu->xmm[0].f32[0] = len;
    cpu->esp += 4u;
    return true;
}

// Vec3::Normalize() at 0x49c695 (thiscall, ret).
bool recomp_native_vec3_normalize(Cpu *cpu) {
    uint32_t addr = cpu->ecx;
    if (addr < 0x10000u || (uint64_t)addr + 12ull > RECOMP_GUEST_SIZE) return false;
    uint8_t *mem = recomp_guest_memory(cpu);
    float v[3];
    memcpy(v, mem + addr, 12);
    float len = (float)sqrt((double)(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
    if (len != 0.0f) {
        float inv = 1.0f / len;
        v[0] *= inv;
        v[1] *= inv;
        v[2] *= inv;
        memcpy(mem + addr, v, 12);
    }
    cpu->esp += 4u;
    return true;
}

// 156-byte struct copy at 0x51faf5 (thiscall, returns this in eax, ret 4).
bool recomp_native_copy_156(Cpu *cpu) {
    uint32_t dst = cpu->ecx;
    uint32_t src = recomp_read32(cpu->esp + 4u);
    if (dst < 0x10000u || src < 0x10000u ||
        (uint64_t)dst + 0x9cull > RECOMP_GUEST_SIZE ||
        (uint64_t)src + 0x9cull > RECOMP_GUEST_SIZE) return false;
    uint8_t *mem = recomp_guest_memory(cpu);
    memmove(mem + dst, mem + src, 0x9cu);
    cpu->eax = dst;
    cpu->esp += 8u;
    return true;
}

// 20-byte struct copy at 0x68aae0 (thiscall, returns this in eax, ret 4).
bool recomp_native_copy_20(Cpu *cpu) {
    uint32_t dst = cpu->ecx;
    uint32_t src = recomp_read32(cpu->esp + 4u);
    if (dst < 0x10000u || src < 0x10000u ||
        (uint64_t)dst + 0x14ull > RECOMP_GUEST_SIZE ||
        (uint64_t)src + 0x14ull > RECOMP_GUEST_SIZE) return false;
    uint8_t *mem = recomp_guest_memory(cpu);
    memmove(mem + dst, mem + src, 0x14u);
    cpu->eax = dst;
    cpu->esp += 8u;
    return true;
}

// 6-plane sphere frustum cull at 0x677c7b (ecx=center, xmm1=radius, edx=out_inside, ret).
bool recomp_native_frustum_sphere(Cpu *cpu) {
    uint32_t center_addr = cpu->ecx;
    uint32_t out_addr = cpu->edx;
    if (center_addr < 0x10000u || out_addr < 0x10000u ||
        (uint64_t)center_addr + 12ull > RECOMP_GUEST_SIZE ||
        (uint64_t)out_addr + 4ull > RECOMP_GUEST_SIZE) return false;
    uint8_t *mem = recomp_guest_memory(cpu);
    float c[3];
    memcpy(c, mem + center_addr, 12);
    const float *p = (const float *)(mem + 0x948640u);
    float r = cpu->xmm[1].f32[0];
    float neg_r = -r;
    float d0 = c[0] * p[0]  + c[1] * p[1]  + c[2] * p[2]  + p[3];
    float d1 = c[0] * p[4]  + c[1] * p[5]  + c[2] * p[6]  + p[7];
    float d2 = c[0] * p[8]  + c[1] * p[9]  + c[2] * p[10] + p[11];
    float d3 = c[0] * p[12] + c[1] * p[13] + c[2] * p[14] + p[15];
    float d4 = c[0] * p[16] + c[1] * p[17] + c[2] * p[18] + p[19];
    float d5 = c[0] * p[20] + c[1] * p[21] + c[2] * p[22] + p[23];
    if (d0 <= neg_r && d1 <= neg_r && d2 <= neg_r &&
        d3 <= neg_r && d4 <= neg_r && d5 <= neg_r) {
        recomp_mem_write32(mem, out_addr, 1u);
        cpu->eax = 1u;
    } else if (d0 <= r && d1 <= r && d2 <= r &&
               d3 <= r && d4 <= r && d5 <= r) {
        recomp_mem_write32(mem, out_addr, 0u);
        cpu->eax = 1u;
    } else {
        recomp_mem_write32(mem, out_addr, 0u);
        cpu->eax = 0u;
    }
    cpu->esp += 4u;
    return true;
}

// 4x4 float identity matrix at 0x68c4e9 (thiscall, ret).
bool recomp_native_mat4_identity(Cpu *cpu) {
    uint32_t addr = cpu->ecx;
    if (addr < 0x10000u || (uint64_t)addr + 64ull > RECOMP_GUEST_SIZE) return false;
    static const float kIdentity[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    memcpy(recomp_guest_memory(cpu) + addr, kIdentity, 64);
    cpu->esp += 4u;
    return true;
}

// 4x4 row-major float matrix multiply (this *= *rhs) at 0x68c6c8 (thiscall, ret 4).
bool recomp_native_mat4_mul(Cpu *cpu) {
    uint32_t lhs_addr = cpu->ecx;
    uint32_t rhs_addr = recomp_read32(cpu->esp + 4u);
    if (lhs_addr < 0x10000u || rhs_addr < 0x10000u ||
        (uint64_t)lhs_addr + 64ull > RECOMP_GUEST_SIZE ||
        (uint64_t)rhs_addr + 64ull > RECOMP_GUEST_SIZE) return false;
    uint8_t *mem = recomp_guest_memory(cpu);
    float a[16], b[16], out[16];
    memcpy(a, mem + lhs_addr, 64);
    memcpy(b, mem + rhs_addr, 64);
    for (int r = 0; r < 4; ++r) {
        float a0 = a[r * 4 + 0], a1 = a[r * 4 + 1], a2 = a[r * 4 + 2], a3 = a[r * 4 + 3];
        for (int c = 0; c < 4; ++c)
            out[r * 4 + c] = a0 * b[0 + c] + a1 * b[4 + c] + a2 * b[8 + c] + a3 * b[12 + c];
    }
    memcpy(mem + lhs_addr, out, 64);
    cpu->esp += 8u;
    return true;
}

// 2D pixel channel rotation (ABGR -> BGRA: dst[0..3] = src[1,2,3,0]) inside
// sub_6817A5 at 0x681859. Replaces the lifted byte-by-byte stack-spilling loop.
bool recomp_native_swizzle_rgba(Cpu *cpu) {
    uint32_t width = cpu->eax;
    uint32_t height = cpu->edx;
    if (!height) return true;
    if (!width) return true;
    uint32_t src_addr = recomp_read32(cpu->esi + 0x78u);
    uint32_t dst_pitch = recomp_read32(cpu->esp + 0x30u);
    uint32_t dst_addr = recomp_read32(cpu->esp + 0x34u);
    uint64_t row_bytes = (uint64_t)width * 4ull;
    uint64_t src_end = (uint64_t)src_addr + row_bytes * height;
    uint64_t dst_end = (uint64_t)dst_addr + (uint64_t)(height - 1u) * dst_pitch + row_bytes;
    if (src_addr < 0x10000u || dst_addr < 0x10000u ||
        src_end > RECOMP_GUEST_SIZE || dst_end > RECOMP_GUEST_SIZE) return false;
    if (src_addr < dst_end && dst_addr < src_end) return false;
    uint8_t *mem = recomp_guest_memory(cpu);
    const uint8_t *src = mem + src_addr;
    uint8_t *dst = mem + dst_addr;
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *s = src + (size_t)y * (size_t)row_bytes;
        uint8_t *d = dst + (size_t)y * (size_t)dst_pitch;
        for (uint32_t x = 0; x < width; ++x) {
            uint32_t px;
            memcpy(&px, s + (size_t)x * 4u, 4u);
            px = (px >> 8) | (px << 24);
            memcpy(d + (size_t)x * 4u, &px, 4u);
        }
    }
    return true;
}

// At 0x67ffbd, EBX points to 16-bit indices, ESI is their count, and EDI
// is zero. Reduce all but the last index without materializing x86 registers
// and flags for each element. The lift runs the final cmp/inc itself, keeping
// its exact carry, maximum, stack counter, and caller-visible register state.
bool recomp_native_index_prefix(Cpu *cpu) {
    uint32_t count = cpu->esi, indices = cpu->ebx, counter = cpu->ebp - 4u;
    uint64_t end = indices + 2ull * count;
    if (count < 16 || end > RECOMP_GUEST_SIZE ||
        (indices < (uint64_t)counter + 4 && end > counter)) return false;

    const uint8_t *data = recomp_guest_memory(cpu) + indices;
    uint16_t maximum = 0;
    for (uint32_t i = 0; i < count - 1; ++i) {
        uint16_t index;
        memcpy(&index, data + (size_t)i * sizeof(index), sizeof(index));
        if (index > maximum) maximum = index;
    }
    cpu->edi = maximum;
    cpu->eax = count - 1;
    recomp_write32(counter, cpu->eax);
    return true;
}

static void release_slot(uint32_t addr) {
    uint32_t object = recomp_read32(addr);
    if (object) {
        recomp_write32(addr, 0);
        d3d_release_object(object);
    }
}

void recomp_texture_upload_failed(Cpu *cpu, const char *operation, bool have_surfaces) {
    // In sub_6814AE, EDI points to the reference to the texture record.
    uint32_t texture = recomp_read32(cpu->edi);
#ifdef __ANDROID__
    recomp_android_log(ANDROID_LOG_WARN, "recomp", "Texture upload %ux%u: %s failed (%#010x)",
                       recomp_read32(texture + 0x38), recomp_read32(texture + 0x3c),
                       operation, cpu->eax);
#else
    (void)operation;
#endif
    // These locals aren't initialized until after UnlockRect. Release any
    // surface views before the two textures they refer to.
    if (have_surfaces) {
        release_slot(cpu->ebp - 4u);
        release_slot(cpu->ebp - 8u);
    }
    release_slot(texture + 0x74u);
    release_slot(texture + 0x70u);
    // Drop the borrowed pixel buffer just as the successful guest path does.
    recomp_write32(texture + 0x78u, 0);
}

void recomp_discard_unpublished_texture(Cpu *cpu) {
    // The file loader already destroys its failed record. The callback
    // loader at 0x68116B misses that cleanup; mirror the file loader here.
    uint32_t slot = cpu->ebp - 4u;
    uint32_t texture = recomp_read32(slot);
    Cpu saved = *cpu;
    cpu->ecx = texture;
    recomp_call_guest(cpu, 0x681124u, 0, NULL);  // texture record destructor
    const uint32_t args[] = {texture, 0x88u};
    recomp_call_guest(cpu, 0x72fe24u, 2, args);  // sized operator delete
    *cpu = saved;
    recomp_write32(slot, 0);
}
