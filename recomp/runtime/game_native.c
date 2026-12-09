#include "game_native.h"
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
