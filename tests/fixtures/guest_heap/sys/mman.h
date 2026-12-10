// MinGW stand-in for the mmap calls guest_heap.c makes. The guest space is a
// 4 GiB VirtualAlloc reservation; MAP_FIXED maps commit or decommit pages.
#ifndef GUEST_HEAP_SHIM_MMAN_H
#define GUEST_HEAP_SHIM_MMAN_H
#include <windows.h>
#include <stddef.h>
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define MAP_PRIVATE 2
#define MAP_FIXED 0x10
#define MAP_ANONYMOUS 0x20
#define MAP_NORESERVE 0x4000
#define MAP_FAILED ((void *)-1)
static inline void *mmap(void *at, size_t length, int prot, int flags, int fd, long offset) {
    (void)flags; (void)fd; (void)offset;
    if (prot == PROT_NONE) return VirtualFree(at, length, MEM_DECOMMIT) ? at : MAP_FAILED;
    return VirtualAlloc(at, length, MEM_COMMIT, PAGE_READWRITE) ? at : MAP_FAILED;
}
static inline int getpagesize(void) { return 4096; }
#endif
