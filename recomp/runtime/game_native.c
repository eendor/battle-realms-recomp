#include "game_native.h"
#include "win32_abi.h"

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
