// Persistent EGL_ANDROID_blob_cache for the packaged ANGLE.
//
// Android installs its own shader cache for the system EGL driver, but not for
// a driver the app loads itself. Without one, ANGLE recompiles every program
// and rebuilds every Vulkan pipeline in each session, so the first use of an
// effect stalls the frame. ANGLE stores linked programs and its Vulkan
// pipeline cache through these callbacks.
//
// One file per entry under <cache>/angle-blob-<version hash>/. ANGLE calls
// get/set from its render and worker threads; reads are served from memory
// after the first lookup, and writes go to disk on a low-priority thread.
#ifdef RECOMP_PACKAGED_GPU
#include "gles_blob_cache.h"
#include "gles_provider.h"
#include "recomp_profile.h"

#include <EGL/eglext.h>
#include <android/log.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

enum {
    BUCKETS = 512,
    MAX_KEY = 4096,
    MAX_VALUE = 16u << 20,
    MEMORY_LIMIT = 48u << 20,   // entries kept in memory this session
    DISK_LIMIT = 96u << 20,     // trimmed at startup, oldest first
};
static const char MAGIC[4] = {'B', 'R', 'B', '1'};

typedef struct Entry {
    struct Entry *next;
    uint64_t hash;
    uint32_t key_size, value_size;   // value_size 0 = known missing
    uint8_t *data;                   // key then value
} Entry;

typedef struct Write {
    struct Write *next;
    uint64_t hash;
    uint32_t key_size, value_size;   // value_size 0 = erase
    uint8_t data[];
} Write;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static Entry *table[BUCKETS];
static size_t memory_bytes;
static Write *queue_head, *queue_tail;
static bool writer_started;
static char dir[PATH_MAX];

static uint64_t fnv64(const void *data, size_t size, uint64_t hash) {
    const uint8_t *p = data;
    for (size_t i = 0; i < size; ++i) hash = (hash ^ p[i]) * 0x100000001b3ull;
    return hash;
}

static const uint64_t FNV_BASIS = 0xcbf29ce484222325ull;

static void entry_path(char *out, size_t size, uint64_t hash) {
    snprintf(out, size, "%s/%016llx.blob", dir, (unsigned long long)hash);
}

static Entry *find(uint64_t hash, const void *key, uint32_t key_size) {
    for (Entry *e = table[hash % BUCKETS]; e; e = e->next)
        if (e->hash == hash && e->key_size == key_size && !memcmp(e->data, key, key_size)) return e;
    return NULL;
}

static void remember(uint64_t hash, const void *key, uint32_t key_size,
                     const void *value, uint32_t value_size) {
    Entry *e = find(hash, key, key_size);
    size_t need = (size_t)key_size + value_size;
    if (!e) {
        if (memory_bytes + need > MEMORY_LIMIT) return;
        e = calloc(1, sizeof(*e));
        if (!e) return;
        e->hash = hash;
        e->key_size = key_size;
        e->next = table[hash % BUCKETS];
        table[hash % BUCKETS] = e;
    } else {
        memory_bytes -= (size_t)e->key_size + e->value_size;
        free(e->data);
        e->data = NULL;
        e->value_size = 0;
    }
    e->data = malloc(need ? need : 1);
    if (!e->data) {
        e->value_size = 0;
        return;
    }
    memcpy(e->data, key, key_size);
    if (value_size) memcpy(e->data + key_size, value, value_size);
    e->value_size = value_size;
    memory_bytes += need;
}

// Reads one entry file; returns the value in a new buffer, or NULL.
static uint8_t *read_entry(uint64_t hash, const void *key, uint32_t key_size, uint32_t *value_size) {
    char path[PATH_MAX];
    entry_path(path, sizeof(path), hash);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    uint8_t header[20];
    uint8_t *data = NULL;
    bool bad = false;
    if (read(fd, header, sizeof(header)) != (ssize_t)sizeof(header) || memcmp(header, MAGIC, 4))
        goto done;
    uint32_t stored_key, stored_value;
    uint64_t checksum;
    memcpy(&stored_key, header + 4, 4);
    memcpy(&stored_value, header + 8, 4);
    memcpy(&checksum, header + 12, 8);
    if (stored_key != key_size || !stored_value || stored_value > MAX_VALUE) goto done;
    size_t total = (size_t)stored_key + stored_value;
    data = malloc(total);
    if (!data) goto done;
    size_t got = 0;
    while (got < total) {
        ssize_t n = read(fd, data + got, total - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    if (got != total || memcmp(data, key, key_size) || fnv64(data, total, FNV_BASIS) != checksum) {
        free(data);
        data = NULL;
        bad = true;   // corrupt or a hash collision with another key
        goto done;
    }
    memmove(data, data + key_size, stored_value);
    *value_size = stored_value;
done:
    close(fd);
    if (bad) unlink(path);
    return data;
}

static void write_entry(const Write *w) {
    char path[PATH_MAX], temp[PATH_MAX + 8];
    entry_path(path, sizeof(path), w->hash);
    if (!w->value_size) {
        unlink(path);
        return;
    }
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    int fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return;
    size_t total = (size_t)w->key_size + w->value_size;
    uint64_t checksum = fnv64(w->data, total, FNV_BASIS);
    uint8_t header[20];
    memcpy(header, MAGIC, 4);
    memcpy(header + 4, &w->key_size, 4);
    memcpy(header + 8, &w->value_size, 4);
    memcpy(header + 12, &checksum, 8);
    bool ok = write(fd, header, sizeof(header)) == (ssize_t)sizeof(header);
    size_t done = 0;
    while (ok && done < total) {
        ssize_t n = write(fd, w->data + done, total - done);
        if (n <= 0) ok = false;
        else done += (size_t)n;
    }
    if (ok) ok = fsync(fd) == 0;
    if (close(fd) != 0) ok = false;
    if (!ok || rename(temp, path) != 0) unlink(temp);
}

#ifdef __ANDROID__
void recomp_cpu_allow_all(void);
#endif

static void *writer(void *unused) {
#ifdef __ANDROID__
    recomp_cpu_allow_all();   // not on the big cores the render threads are pinned to
#endif
    (void)unused;
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 10);
    pthread_mutex_lock(&lock);
    for (;;) {
        while (!queue_head) pthread_cond_wait(&wake, &lock);
        Write *w = queue_head;
        queue_head = w->next;
        if (!queue_head) queue_tail = NULL;
        // A later write of the same key supersedes this one.
        bool superseded = false;
        for (Write *later = queue_head; later; later = later->next)
            if (later->hash == w->hash) superseded = true;
        pthread_mutex_unlock(&lock);
        if (!superseded) write_entry(w);
        free(w);
        pthread_mutex_lock(&lock);
    }
    return NULL;
}

static void EGLAPIENTRY blob_set(const void *key, EGLsizeiANDROID key_size,
                                 const void *value, EGLsizeiANDROID value_size) {
    if (!key || key_size <= 0 || key_size > MAX_KEY || value_size < 0 || value_size > MAX_VALUE ||
        (value_size && !value))
        return;
    uint64_t hash = fnv64(key, (size_t)key_size, FNV_BASIS);
    Write *w = malloc(sizeof(*w) + (size_t)key_size + (size_t)value_size);
    pthread_mutex_lock(&lock);
    remember(hash, key, (uint32_t)key_size, value, (uint32_t)value_size);
    if (w) {
        w->next = NULL;
        w->hash = hash;
        w->key_size = (uint32_t)key_size;
        w->value_size = (uint32_t)value_size;
        memcpy(w->data, key, (size_t)key_size);
        if (value_size) memcpy(w->data + key_size, value, (size_t)value_size);
        if (!writer_started) {
            pthread_t thread;
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            writer_started = pthread_create(&thread, &attr, writer, NULL) == 0;
            pthread_attr_destroy(&attr);
        }
        if (writer_started) {
            if (queue_tail) queue_tail->next = w;
            else queue_head = w;
            queue_tail = w;
            pthread_cond_signal(&wake);
        } else free(w);
    }
    pthread_mutex_unlock(&lock);
}

static EGLsizeiANDROID EGLAPIENTRY blob_get(const void *key, EGLsizeiANDROID key_size,
                                            void *value, EGLsizeiANDROID value_size) {
    if (!key || key_size <= 0 || key_size > MAX_KEY || value_size < 0) return 0;
    uint64_t hash = fnv64(key, (size_t)key_size, FNV_BASIS);
    pthread_mutex_lock(&lock);
    Entry *e = find(hash, key, (uint32_t)key_size);
    if (!e) {
        // First lookup this session: read the file outside the lock.
        pthread_mutex_unlock(&lock);
        uint32_t stored = 0;
        uint8_t *data = read_entry(hash, key, (uint32_t)key_size, &stored);
        pthread_mutex_lock(&lock);
        if (!find(hash, key, (uint32_t)key_size))
            remember(hash, key, (uint32_t)key_size, data, data ? stored : 0);
        free(data);
        e = find(hash, key, (uint32_t)key_size);
        if (!e) {
            // Over the memory limit; answer from the file without caching it.
            EGLsizeiANDROID size = 0;
            pthread_mutex_unlock(&lock);
            uint8_t *again = read_entry(hash, key, (uint32_t)key_size, &stored);
            if (again) {
                size = (EGLsizeiANDROID)stored;
                if (value && value_size >= size) memcpy(value, again, stored);
                free(again);
            }
            return size;
        }
    }
    EGLsizeiANDROID size = (EGLsizeiANDROID)e->value_size;
    if (size && value && value_size >= size) memcpy(value, e->data + e->key_size, (size_t)size);
    pthread_mutex_unlock(&lock);
    return size;
}

typedef struct { char name[NAME_MAX + 1]; time_t when; off_t size; } FileInfo;

static int older_first(const void *a, const void *b) {
    const FileInfo *x = a, *y = b;
    return (x->when > y->when) - (x->when < y->when);
}

// Removes caches of other ANGLE versions, stray temp files, and the oldest
// entries beyond DISK_LIMIT.
static void tidy(const char *root, const char *keep) {
    DIR *d = opendir(root);
    if (d) {
        struct dirent *ent;
        char path[PATH_MAX];
        while ((ent = readdir(d))) {
            if (strncmp(ent->d_name, "angle-blob-", 11) || !strcmp(ent->d_name, keep)) continue;
            snprintf(path, sizeof(path), "%s/%s", root, ent->d_name);
            DIR *old = opendir(path);
            if (old) {
                struct dirent *f;
                char file[PATH_MAX];
                while ((f = readdir(old)))
                    if (f->d_name[0] != '.') {
                        snprintf(file, sizeof(file), "%s/%s", path, f->d_name);
                        unlink(file);
                    }
                closedir(old);
            }
            rmdir(path);
        }
        closedir(d);
    }
    d = opendir(dir);
    if (!d) return;
    size_t count = 0, capacity = 0;
    FileInfo *files = NULL;
    off_t total = 0;
    struct dirent *ent;
    char path[PATH_MAX];
    while ((ent = readdir(d))) {
        if (ent->d_name[0] == '.') continue;
        snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
        size_t len = strlen(ent->d_name);
        if (len > 4 && !strcmp(ent->d_name + len - 4, ".tmp")) {
            unlink(path);
            continue;
        }
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (count == capacity) {
            size_t grow = capacity ? capacity * 2 : 64;
            FileInfo *more = realloc(files, grow * sizeof(*files));
            if (!more) break;
            files = more;
            capacity = grow;
        }
        snprintf(files[count].name, sizeof(files[count].name), "%s", ent->d_name);
        files[count].when = st.st_mtime;
        files[count].size = st.st_size;
        total += st.st_size;
        ++count;
    }
    closedir(d);
    if (total > DISK_LIMIT && count) {
        qsort(files, count, sizeof(*files), older_first);
        for (size_t i = 0; i < count && total > DISK_LIMIT * 3 / 4; ++i) {
            snprintf(path, sizeof(path), "%s/%s", dir, files[i].name);
            if (unlink(path) == 0) total -= files[i].size;
        }
    }
    free(files);
}

bool gles_blob_cache_attach(EGLDisplay display, void *(*proc)(const char *)) {
    const char *root = gles_provider_cache_dir();
    // Not in the dispatch table: ask ANGLE itself, never the system EGL.
    PFNEGLQUERYSTRINGPROC query = (PFNEGLQUERYSTRINGPROC)proc("eglQueryString");
    if (!query) return false;
    const char *extensions = query(display, EGL_EXTENSIONS);
    if (!root || !root[0] || !extensions || !strstr(extensions, "EGL_ANDROID_blob_cache"))
        return false;
    PFNEGLSETBLOBCACHEFUNCSANDROIDPROC set_funcs =
        (PFNEGLSETBLOBCACHEFUNCSANDROIDPROC)proc("eglSetBlobCacheFuncsANDROID");
    if (!set_funcs) return false;
    // Entries from another ANGLE build are not reused.
    const char *version = query(display, EGL_VERSION);
    const char *vendor = query(display, EGL_VENDOR);
    uint64_t id = fnv64(version ? version : "", version ? strlen(version) : 0, FNV_BASIS);
    id = fnv64(vendor ? vendor : "", vendor ? strlen(vendor) : 0, id);
    char name[32];
    snprintf(name, sizeof(name), "angle-blob-%08x", (unsigned)(id ^ (id >> 32)));
    if (snprintf(dir, sizeof(dir), "%s/%s", root, name) >= (int)sizeof(dir)) return false;
    if (mkdir(dir, 0700) != 0 && errno != EEXIST) return false;
    tidy(root, name);
    set_funcs(display, blob_set, blob_get);
    if (eglGetError() != EGL_SUCCESS) return false;
    recomp_android_log(ANDROID_LOG_INFO, "recomp", "ANGLE shader cache: %s", dir);
    return true;
}
#endif
