#ifndef RECOMP_GUEST_HEAP_H
#define RECOMP_GUEST_HEAP_H

#include <stdint.h>

// Growth of the game's main heap (high-water mark) and of the overflow arenas
// it continues into, with their capacities in bytes, plus main-heap requests
// that could not be met anywhere.
typedef struct {
    uint32_t main_used, main_capacity, extra_used, extra_capacity;
    uint32_t failures, largest_failure;
} GuestHeapUsage;

void guest_heap_usage(GuestHeapUsage *out);

#endif
