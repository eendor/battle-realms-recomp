// Reads the parts of the game archives a player used before into the page
// cache, ahead of time.
//
// The H2O archives are memory-mapped, so the first read of a model, effect or
// sound waits for flash inside the game thread; in a battle that is the frame
// where a new unit or spell first appears. While the game runs, this records
// which 1 MiB chunks of each archive it read. The next session asks the kernel
// to read those chunks in on a low-priority thread (POSIX_FADV_WILLNEED), so
// the game finds them in memory. Page cache is reclaimable; the kernel drops
// it under memory pressure as usual.
#include "archive_warm.h"
#ifdef RECOMP_PACKAGED_GPU
#include "gles_provider.h"
#endif
#include "recomp_profile.h"

#include <android/log.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

enum {
    CHUNK_SHIFT = 20,                 // 1 MiB
    MAX_ARCHIVES = 48,
    FORMAT_VERSION = 1,
};
#ifndef ARCHIVE_WARM_SAVE_INTERVAL_S
#define ARCHIVE_WARM_SAVE_INTERVAL_S 30
#endif
// At most this much is read ahead per archive and per session.
#define ARCHIVE_BUDGET ((uint64_t)160 << 20)
#define SESSION_BUDGET ((uint64_t)512 << 20)

struct ArchiveWarm {
    char name[96];                    // file name and size: one record per archive file
    uint64_t size;
    size_t words;
    _Atomic uint64_t *used;           // chunks read this session
    uint64_t *known;                  // chunks from earlier sessions
    atomic_bool dirty;
};

typedef struct {
    char magic[4];
    uint32_t version, chunk_shift, words;
    uint64_t size, checksum;
} BitsHeader;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static ArchiveWarm *archives[MAX_ARCHIVES];
static unsigned archive_count;
static bool saver_started;
static uint64_t session_prefetched;

static uint64_t checksum(const void *data, size_t size) {
    uint64_t hash = 0xcbf29ce484222325ull;
    const uint8_t *p = data;
    for (size_t i = 0; i < size; ++i) hash = (hash ^ p[i]) * 0x100000001b3ull;
    return hash;
}

static bool bits_path(char *out, size_t size, const ArchiveWarm *w, const char *suffix) {
#ifdef RECOMP_PACKAGED_GPU
    const char *dir = gles_provider_cache_dir();
    if (!dir || !dir[0]) return false;
    char folder[PATH_MAX];
    if (snprintf(folder, sizeof(folder), "%s/archive-warm", dir) >= (int)sizeof(folder)) return false;
    mkdir(folder, 0700);
    return snprintf(out, size, "%s/%s.bits%s", folder, w->name, suffix) < (int)size;
#else
    (void)out; (void)size; (void)w; (void)suffix;
    return false;
#endif
}

static void load_known(ArchiveWarm *w) {
    char path[PATH_MAX];
    if (!bits_path(path, sizeof(path), w, "")) return;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    BitsHeader h;
    size_t bytes = w->words * sizeof(uint64_t);
    if (read(fd, &h, sizeof(h)) == (ssize_t)sizeof(h) && !memcmp(h.magic, "BRAW", 4) &&
        h.version == FORMAT_VERSION && h.chunk_shift == CHUNK_SHIFT && h.size == w->size &&
        h.words == w->words && read(fd, w->known, bytes) == (ssize_t)bytes &&
        checksum(w->known, bytes) == h.checksum) {
        close(fd);
        return;
    }
    memset(w->known, 0, bytes);
    close(fd);
}

static void save(ArchiveWarm *w) {
    size_t bytes = w->words * sizeof(uint64_t);
    uint64_t *merged = malloc(bytes);
    if (!merged) return;
    for (size_t i = 0; i < w->words; ++i)
        merged[i] = w->known[i] | atomic_load_explicit(&w->used[i], memory_order_relaxed);
    char path[PATH_MAX], temp[PATH_MAX + 8];
    if (!bits_path(path, sizeof(path), w, "") || !bits_path(temp, sizeof(temp), w, ".tmp")) {
        free(merged);
        return;
    }
    BitsHeader h = { {'B', 'R', 'A', 'W'}, FORMAT_VERSION, CHUNK_SHIFT, (uint32_t)w->words,
                     w->size, checksum(merged, bytes) };
    int fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd >= 0) {
        bool ok = write(fd, &h, sizeof(h)) == (ssize_t)sizeof(h) &&
                  write(fd, merged, bytes) == (ssize_t)bytes;
        ok = fsync(fd) == 0 && ok;
        if (close(fd) != 0) ok = false;
        if (!ok || rename(temp, path) != 0) unlink(temp);
    }
    free(merged);
}

static void *saver(void *unused) {
    (void)unused;
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 10);
    for (;;) {
        sleep(ARCHIVE_WARM_SAVE_INTERVAL_S);
        pthread_mutex_lock(&lock);
        unsigned count = archive_count;
        pthread_mutex_unlock(&lock);
        for (unsigned i = 0; i < count; ++i)   // entries are never removed
            if (atomic_exchange(&archives[i]->dirty, false)) save(archives[i]);
    }
    return NULL;
}

typedef struct { int fd; uint64_t *chunks; size_t count; } Prefetch;

static void *prefetch(void *arg) {
    Prefetch *job = arg;
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 19);
    for (size_t i = 0; i < job->count; ++i)
        posix_fadvise(job->fd, (off_t)(job->chunks[i] << CHUNK_SHIFT), (off_t)1 << CHUNK_SHIFT,
                      POSIX_FADV_WILLNEED);
    close(job->fd);
    free(job->chunks);
    free(job);
    return NULL;
}

typedef struct { void *(*fn)(void *); void *arg; } ThreadStart;

#ifdef __ANDROID__
void recomp_cpu_allow_all(void);
#endif

// A new thread inherits its creator's affinity. The game thread is pinned to
// the big cores; this background work must not compete with it there.
static void *thread_start(void *raw) {
    ThreadStart start = *(ThreadStart *)raw;
    free(raw);
#ifdef __ANDROID__
    recomp_cpu_allow_all();
#endif
    return start.fn(start.arg);
}

static void start_detached(void *(*fn)(void *), void *arg, bool *started) {
    pthread_t thread;
    pthread_attr_t attr;
    ThreadStart *start = malloc(sizeof(*start));
    if (!start) {
        if (started) *started = false;
        return;
    }
    *start = (ThreadStart){ fn, arg };
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    bool ok = pthread_create(&thread, &attr, thread_start, start) == 0;
    if (!ok) free(start);
    pthread_attr_destroy(&attr);
    if (started) *started = ok;
}

// Called with lock held, for a newly registered archive.
static void start_prefetch(ArchiveWarm *w, int fd) {
    uint64_t budget = ARCHIVE_BUDGET;
    if (session_prefetched >= SESSION_BUDGET) return;
    if (SESSION_BUDGET - session_prefetched < budget) budget = SESSION_BUDGET - session_prefetched;
    size_t limit = (size_t)(budget >> CHUNK_SHIFT), count = 0;
    uint64_t *chunks = malloc(limit * sizeof(uint64_t));
    if (!chunks) return;
    for (size_t i = 0; i < w->words && count < limit; ++i)
        for (uint64_t bits = w->known[i]; bits && count < limit; bits &= bits - 1)
            chunks[count++] = i * 64 + (uint64_t)__builtin_ctzll(bits);
    Prefetch *job = count ? malloc(sizeof(*job)) : NULL;
    int copy = job ? fcntl(fd, F_DUPFD_CLOEXEC, 0) : -1;
    if (copy < 0) {
        free(job);
        free(chunks);
        return;
    }
    *job = (Prefetch){ copy, chunks, count };
    bool started = false;
    start_detached(prefetch, job, &started);
    if (!started) {
        close(copy);
        free(chunks);
        free(job);
        return;
    }
    session_prefetched += (uint64_t)count << CHUNK_SHIFT;
    recomp_android_log(ANDROID_LOG_INFO, "recomp", "Reading ahead %zu MiB of %s", count, w->name);
}

ArchiveWarm *archive_warm_open(const char *path, int fd, uint64_t size) {
    if (!path || size == 0) return NULL;
    const char *base = path;
    for (const char *c = path; *c; ++c)
        if (*c == '/' || *c == '\\') base = c + 1;
    char name[96];
    if (snprintf(name, sizeof(name), "%.70s-%llu", base, (unsigned long long)size) >= (int)sizeof(name))
        return NULL;
    for (char *c = name; *c; ++c)
        if (*c == '/' || *c == '\\') *c = '_';
    pthread_mutex_lock(&lock);
    for (unsigned i = 0; i < archive_count; ++i)
        if (!strcmp(archives[i]->name, name)) {
            ArchiveWarm *found = archives[i];
            pthread_mutex_unlock(&lock);
            return found;
        }
    ArchiveWarm *w = NULL;
    if (archive_count < MAX_ARCHIVES && (w = calloc(1, sizeof(*w)))) {
        snprintf(w->name, sizeof(w->name), "%s", name);
        w->size = size;
        w->words = (size_t)(((size + ((uint64_t)1 << CHUNK_SHIFT) - 1) >> CHUNK_SHIFT) + 63) / 64;
        w->used = calloc(w->words, sizeof(uint64_t));
        w->known = calloc(w->words, sizeof(uint64_t));
        if (!w->used || !w->known) {
            free((void *)w->used);
            free(w->known);
            free(w);
            w = NULL;
        } else {
            load_known(w);
            start_prefetch(w, fd);
            archives[archive_count++] = w;
            if (!saver_started) start_detached(saver, NULL, &saver_started);
        }
    }
    pthread_mutex_unlock(&lock);
    return w;
}

void archive_warm_touch(ArchiveWarm *w, uint64_t position, size_t bytes) {
    if (!w || !bytes || position >= w->size) return;
    uint64_t first = position >> CHUNK_SHIFT, last = (position + bytes - 1) >> CHUNK_SHIFT;
    bool added = false;
    for (uint64_t chunk = first; chunk <= last && chunk / 64 < w->words; ++chunk) {
        uint64_t bit = 1ull << (chunk % 64);
        _Atomic uint64_t *word = &w->used[chunk / 64];
        if (!(atomic_load_explicit(word, memory_order_relaxed) & bit)) {
            atomic_fetch_or_explicit(word, bit, memory_order_relaxed);
            if (!(w->known[chunk / 64] & bit)) added = true;
        }
    }
    if (added) atomic_store_explicit(&w->dirty, true, memory_order_relaxed);
}
