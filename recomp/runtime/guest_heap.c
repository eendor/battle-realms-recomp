// An allocator that hands out guest addresses.
//
// The guest stores returned pointers in its own 32-bit structures, so host
// malloc cannot be used: its addresses do not fit and are not inside the
// guest address space. Size-indexed free lists and boundary tags let the CRT
// allocate and release the archive indexes without scanning live blocks.
#include "recomp_runtime.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define HEAP_BASE   0x10000000u
#define HEAP_LIMIT  0x50000000u     // 1 GiB of guest heap
#define ALIGNMENT   16u
#define EXACT_BINS  16u
#define BIN_COUNT   38u

// Block header, stored in guest memory immediately before each allocation.
// `size` covers the payload only. `magic` catches a guest that frees a
// pointer this allocator never produced, which would otherwise corrupt the
// list silently.
typedef struct {
    uint32_t size;
    uint32_t previous;
    uint32_t magic;
    uint32_t in_use;
} BlockHeader;

typedef struct {
    uint32_t previous;
    uint32_t next;
} FreeLinks;

#define HEADER_SIZE  ((uint32_t)sizeof(BlockHeader))
#define BLOCK_MAGIC  0x48454150u   // 'HEAP'

static uint32_t g_committed_end = HEAP_BASE;  // first uncommitted guest address
static uint32_t g_heap_end = HEAP_BASE;
static uint32_t g_last_block;
static uint32_t g_free[BIN_COUNT];
// Protected by g_heap_lock along with the free-list heads. Most bins are
// empty during the workbook's many small allocations.
static uint64_t g_nonempty_bins;
static pthread_mutex_t g_heap_lock = PTHREAD_MUTEX_INITIALIZER;

static uint32_t align_up(uint32_t value, uint32_t alignment) {
    return (value + alignment - 1u) & ~(alignment - 1u);
}

static int commit_to(uint32_t end) {
    if (end <= g_committed_end) return 0;
    if (end > HEAP_LIMIT) return -1;
    uint32_t start = g_committed_end;
    uint32_t aligned = align_up(end, (uint32_t)getpagesize());
    void *p = mmap(recomp_mem_base + start, (size_t)(aligned - start),
                   PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (p == MAP_FAILED) {
        fprintf(stderr, "guest_heap: commit %#x..%#x failed: %s\n",
                start, aligned, strerror(errno));
        return -1;
    }
    g_committed_end = aligned;
    return 0;
}

static BlockHeader *header(uint32_t block) {
    return recomp_ptr(block);
}

static FreeLinks *free_links(uint32_t block) {
    return recomp_ptr(block + HEADER_SIZE);
}

static unsigned size_bin(uint32_t size) {
    if (size <= EXACT_BINS * ALIGNMENT) return size / ALIGNMENT - 1;
    return EXACT_BINS + (31u - (unsigned)__builtin_clz(size)) - 8u;
}

static void remove_free(uint32_t block) {
    FreeLinks links = *free_links(block);
    if (links.previous) free_links(links.previous)->next = links.next;
    else {
        unsigned bin = size_bin(header(block)->size);
        g_free[bin] = links.next;
        if (!links.next) g_nonempty_bins &= ~(UINT64_C(1) << bin);
    }
    if (links.next) free_links(links.next)->previous = links.previous;
}

static void insert_free(uint32_t block) {
    unsigned bin = size_bin(header(block)->size);
    uint32_t next = g_free[bin];
    *free_links(block) = (FreeLinks){ .next = next };
    if (next) free_links(next)->previous = block;
    g_free[bin] = block;
    g_nonempty_bins |= UINT64_C(1) << bin;
}

static void update_successor(uint32_t block) {
    uint32_t next = block + HEADER_SIZE + header(block)->size;
    if (next < g_heap_end) header(next)->previous = block;
    else g_last_block = block;
}

static uint32_t alloc_locked(uint32_t size) {
    if (size > HEAP_LIMIT - HEAP_BASE - HEADER_SIZE) return 0;
    size = size ? align_up(size, ALIGNMENT) : ALIGNMENT;
    uint64_t bins = g_nonempty_bins & (UINT64_MAX << size_bin(size));
    for (; bins; bins &= bins - 1) {
        unsigned bin = (unsigned)__builtin_ctzll(bins);
        for (uint32_t block = g_free[bin]; block; block = free_links(block)->next) {
            BlockHeader *h = header(block);
            if (h->size < size) continue;
            remove_free(block);
            if (h->size >= size + HEADER_SIZE + ALIGNMENT) {
                uint32_t rest = block + HEADER_SIZE + size;
                *header(rest) = (BlockHeader){
                    .size = h->size - size - HEADER_SIZE, .previous = block, .magic = BLOCK_MAGIC,
                };
                h->size = size;
                update_successor(rest);
                insert_free(rest);
            }
            h->in_use = 1;
            return block + HEADER_SIZE;
        }
    }

    uint32_t block = g_heap_end;
    uint32_t end = block + HEADER_SIZE + size;
    if (commit_to(end) != 0) return 0;
    *header(block) = (BlockHeader){
        .size = size, .previous = g_last_block, .magic = BLOCK_MAGIC, .in_use = 1,
    };
    g_heap_end = end;
    g_last_block = block;
    return block + HEADER_SIZE;
}

uint32_t guest_alloc(uint32_t size) {
    pthread_mutex_lock(&g_heap_lock);
    uint32_t result = alloc_locked(size);
    pthread_mutex_unlock(&g_heap_lock);
    return result;
}

uint32_t guest_alloc_zeroed(uint32_t size) {
    uint32_t addr = guest_alloc(size);
    if (addr) memset(recomp_ptr(addr), 0, size);
    return addr;
}

static BlockHeader *live_header(uint32_t addr) {
    if (addr < HEAP_BASE + HEADER_SIZE || addr >= g_heap_end ||
        addr % ALIGNMENT != 0) return NULL;
    BlockHeader *h = header(addr - HEADER_SIZE);
    return h->magic == BLOCK_MAGIC && h->in_use ? h : NULL;
}

uint32_t guest_block_size(uint32_t addr) {
    pthread_mutex_lock(&g_heap_lock);
    BlockHeader *h = live_header(addr);
    uint32_t size = h ? h->size : 0;
    pthread_mutex_unlock(&g_heap_lock);
    return size;
}

static void free_locked(uint32_t addr, BlockHeader *h) {
    uint32_t block = addr - HEADER_SIZE;
    h->in_use = 0;
    uint32_t previous = h->previous;
    uint32_t next = addr + h->size;
    if (previous && !header(previous)->in_use) {
        remove_free(previous);
        header(previous)->size += HEADER_SIZE + h->size;
        h->magic = 0;
        block = previous;
        h = header(previous);
    }
    if (next < g_heap_end && !header(next)->in_use) {
        remove_free(next);
        h->size += HEADER_SIZE + header(next)->size;
        header(next)->magic = 0;
    }
    update_successor(block);
    insert_free(block);
}

int guest_free(uint32_t addr) {
    if (!addr) return 1;
    pthread_mutex_lock(&g_heap_lock);
    BlockHeader *h = live_header(addr);
    if (h) free_locked(addr, h);
    pthread_mutex_unlock(&g_heap_lock);
    return h != NULL;
}

uint32_t guest_realloc(uint32_t addr, uint32_t size) {
    if (addr == 0) return guest_alloc(size);
    pthread_mutex_lock(&g_heap_lock);
    BlockHeader *h = live_header(addr);
    uint32_t fresh = 0;
    if (h) {
        fresh = size <= h->size ? addr : alloc_locked(size);
        if (fresh && fresh != addr) {
            memcpy(recomp_ptr(fresh), recomp_ptr(addr), h->size);
            free_locked(addr, h);
        }
    }
    pthread_mutex_unlock(&g_heap_lock);
    return fresh;
}

// Reserve-and-commit used by the VirtualAlloc implementation, which the guest
// uses for large regions it manages itself rather than through the heap.
uint32_t guest_reserve(uint32_t size) {
    return guest_alloc(size);
}

void guest_heap_stats(uint32_t *committed, uint32_t *blocks, uint32_t *in_use) {
    pthread_mutex_lock(&g_heap_lock);
    uint32_t count = 0, used = 0;
    for (uint32_t block = HEAP_BASE; block < g_heap_end; ) {
        const BlockHeader *h = header(block);
        ++count;
        if (h->in_use) used += h->size;
        block += HEADER_SIZE + h->size;
    }
    if (committed) *committed = g_committed_end - HEAP_BASE;
    if (blocks) *blocks = count;
    if (in_use) *in_use = used;
    pthread_mutex_unlock(&g_heap_lock);
}
