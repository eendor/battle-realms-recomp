#include "win32_archive.h"
#include "archive_warm.h"
#include "recomp_diag.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>

struct Win32Archive {
    const uint8_t *bytes;
    size_t size;
    _Atomic int64_t position;
    atomic_uint refs;
    ArchiveWarm *warm;
};

Win32Archive *win32_archive_map(int fd, const char *path) {
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size <= 0 || (uint64_t)st.st_size > SIZE_MAX) return NULL;
    Win32Archive *archive = malloc(sizeof(*archive));
    if (!archive) return NULL;
    void *bytes = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (bytes == MAP_FAILED) { free(archive); return NULL; }
    archive->bytes = bytes;
    archive->size = (size_t)st.st_size;
    atomic_init(&archive->position, 0);
    atomic_init(&archive->refs, 1);
    archive->warm = archive_warm_open(path, fd, archive->size);
    return archive;
}

void win32_archive_retain(Win32Archive *archive) {
    atomic_fetch_add_explicit(&archive->refs, 1, memory_order_relaxed);
}

void win32_archive_release(Win32Archive *archive) {
    if (archive && atomic_fetch_sub_explicit(&archive->refs, 1, memory_order_acq_rel) == 1) {
        munmap((void *)archive->bytes, archive->size);
        free(archive);
    }
}

ssize_t win32_archive_read(Win32Archive *archive, void *out, uint32_t count) {
    int64_t pos = atomic_load_explicit(&archive->position, memory_order_relaxed);
    size_t bytes;
    do {
        if ((uint64_t)pos >= archive->size || !count) return 0;
        size_t left = archive->size - (size_t)pos;
        bytes = left < count ? left : count;
    } while (!atomic_compare_exchange_weak_explicit(&archive->position, &pos, pos + bytes,
                                                    memory_order_relaxed, memory_order_relaxed));
    // Pages not yet in memory are read from flash inside this copy.
    struct timespec from, to;
    clock_gettime(CLOCK_MONOTONIC, &from);
    memcpy(out, archive->bytes + pos, bytes);
    archive_warm_touch(archive->warm, (uint64_t)pos, bytes);
    clock_gettime(CLOCK_MONOTONIC, &to);
    recomp_diag_note(DIAG_WORK_DISK_NS, (uint64_t)((to.tv_sec - from.tv_sec) * 1000000000LL +
                                                   (to.tv_nsec - from.tv_nsec)));
    return (ssize_t)bytes;
}

int64_t win32_archive_seek(Win32Archive *archive, int64_t offset, int whence) {
    int64_t old = atomic_load_explicit(&archive->position, memory_order_relaxed);
    int64_t next;
    do {
        int64_t base;
        switch (whence) {
            case SEEK_SET: base = 0; break;
            case SEEK_CUR: base = old; break;
            case SEEK_END: base = (int64_t)archive->size; break;
            default: return -1;
        }
        if (__builtin_add_overflow(base, offset, &next) || next < 0) return -1;
    } while (!atomic_compare_exchange_weak_explicit(&archive->position, &old, next,
                                                    memory_order_relaxed, memory_order_relaxed));
    return next;
}
