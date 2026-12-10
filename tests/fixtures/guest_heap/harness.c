// Fills the 384 MiB main heap and checks allocation continues in the
// overflow arenas: free, realloc and the usage report all handle them.
#include "guest_heap.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

uint8_t *recomp_mem_base;
uint32_t guest_alloc(uint32_t size);
int guest_free(uint32_t addr);
uint32_t guest_realloc(uint32_t addr, uint32_t size);
uint32_t guest_block_size(uint32_t addr);

#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
#define CHUNK (16u << 20)

static int in(uint32_t a, uint32_t lo, uint32_t hi) { return a >= lo && a < hi; }

int main(void) {
    recomp_mem_base = VirtualAlloc(NULL, (SIZE_T)1 << 32, MEM_RESERVE, PAGE_NOACCESS);
    CHECK(recomp_mem_base);

    uint32_t blocks[256];
    unsigned n = 0;
    for (;;) {
        uint32_t a = guest_alloc(CHUNK);
        CHECK(a);
        blocks[n++] = a;
        if (!in(a, 0x10000000u, 0x28000000u)) break;
    }
    unsigned main_blocks = n - 1;
    CHECK(main_blocks >= 22 && main_blocks <= 24);
    // The first block past the main heap is in the low overflow arena.
    CHECK(in(blocks[n - 1], 0x01000000u, 0x10000000u));
    memset(recomp_mem_base + blocks[n - 1], 0xAB, CHUNK);

    GuestHeapUsage u;
    guest_heap_usage(&u);
    CHECK(u.main_capacity == 384u << 20 && u.extra_capacity == (240u + 48u) << 20);
    CHECK(u.main_used > 360u << 20 && u.extra_used >= CHUNK && u.failures == 0);

    // Fill the overflow arenas too; then a request fails and is counted.
    for (;;) {
        uint32_t a = guest_alloc(CHUNK);
        if (!a) break;
        CHECK(in(a, 0x01000000u, 0x10000000u) || in(a, 0x55000000u, 0x58000000u));
        CHECK(n < 256);
        blocks[n++] = a;
    }
    CHECK(in(blocks[n - 1], 0x55000000u, 0x58000000u));
    guest_heap_usage(&u);
    CHECK(u.failures == 1 && u.largest_failure == CHUNK);

    // Overflow blocks are real heap blocks: size lookup, realloc and free.
    uint32_t extra = blocks[main_blocks];
    CHECK(guest_block_size(extra) == CHUNK);
    CHECK(guest_realloc(extra, CHUNK / 2) == extra);
    CHECK(guest_free(extra) == 1);
    uint32_t again = guest_alloc(CHUNK);
    CHECK(again == extra);

    // A freed main-heap block is reused before the overflow space.
    CHECK(guest_free(blocks[3]) == 1);
    CHECK(guest_alloc(CHUNK) == blocks[3]);

    // Growing a main-heap block when the main heap is full moves it to overflow
    // with its contents.
    memset(recomp_mem_base + blocks[5], 0x5A, 64);
    CHECK(guest_free(blocks[main_blocks + 1]) == 1);
    CHECK(guest_free(blocks[main_blocks + 2]) == 1);   // adjacent: merged with the one above
    uint32_t moved = guest_realloc(blocks[5], CHUNK + 4096);
    CHECK(moved && !in(moved, 0x10000000u, 0x28000000u));
    CHECK(recomp_mem_base[moved] == 0x5A && recomp_mem_base[moved + 63] == 0x5A);
    printf("OK main=%u extra=%u MiB\n", u.main_used >> 20, u.extra_used >> 20);
    return 0;
}
