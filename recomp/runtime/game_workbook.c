// Compact, portable on-device snapshot cache for Battle Realms.xlsx loaders:
//   slot 0: fn_00606bb3 (main game workbook, ~69s -> ~15ms)
//   slot 1: fn_005bf055 (Data_ScriptCommands sheet, ~40s -> <1ms)
//
// Keyed by size + CRC32 of Battle Realms.xlsx and Battle_Realms_F.exe so
// pre-built caches can be bundled directly in the APK for fast FIRST boot on
// any device, while still invalidating automatically if a user mods the game.
#include "recomp_runtime.h"
#if RECOMP_GAME_LEGACY_1601
#include "recomp_diag.h"
#include "recomp_profile.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static uint64_t wb_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

#ifdef __ANDROID__
#include <android/log.h>
#define WB_LOGI(...) recomp_android_log(ANDROID_LOG_INFO, "recomp", __VA_ARGS__)
#define WB_LOGE(...) recomp_android_log(ANDROID_LOG_ERROR, "recomp", __VA_ARGS__)
#else
#define WB_LOGI(...) do { fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)
#define WB_LOGE(...) do { fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)
#endif

const char *win32_get_install_dir(void);
const char *win32_get_runtime_dir(void);
const char *win32_get_mod_cache_dir(void);
int         win32_translate_path(const char *guest, char *out, size_t out_size);

void guest_heap_main_range(uint32_t *base, uint32_t *end);
void guest_heap_snap_bounds(unsigned slot, uint32_t *base, uint32_t *limit);
void guest_heap_snap_begin(unsigned slot);
void guest_heap_snap_end(unsigned slot, uint32_t *out_base, uint32_t *out_end,
                         uint32_t *out_committed, uint32_t *out_foreign_ops,
                         uint32_t *out_live_blocks, uint32_t *out_live_bytes);
int  guest_heap_snap_write_compact(unsigned slot, int fd, uint32_t *out_span_count,
                                   uint64_t *out_data_bytes);
int  guest_heap_snap_read_compact(unsigned slot, int fd, uint32_t base, uint32_t heap_end,
                                  uint32_t committed_end, uint32_t span_count);

// Writable EXE sections (.data + .fptable): 0x007d6000 .. 0x009c9000.
#define EXE_DATA_BASE 0x007d6000u
#define EXE_DATA_SIZE 0x001f3000u

#define WB_CACHE_MAGIC   0x3430425752425242ull  // "BRBRWB04"
#define WB_CACHE_VERSION 4u

typedef struct {
    uint64_t magic;
    uint32_t version;
    uint32_t saved_eax;
    uint64_t xlsx_size;
    uint32_t xlsx_crc32;
    uint32_t exe_crc32;
    uint64_t exe_size;
    uint32_t pre_main_end;
    uint32_t wb_base;
    uint32_t wb_end;
    uint32_t wb_committed;
    uint32_t patch_count;
    uint32_t patch_data_size;
    uint32_t main_heap_patch_count;
    uint32_t slot;
    uint32_t arena_span_count;
    uint32_t reserved;
    uint64_t arena_data_bytes;
} WbCacheHeader;

typedef struct {
    uint32_t addr;
    uint32_t len;
} WbPatchSpan;

typedef struct {
    WbPatchSpan *spans;
    uint32_t     count;
    uint32_t     cap;
    uint8_t     *bytes;
    uint32_t     bytes_len;
    uint32_t     bytes_cap;
} PatchList;

typedef struct {
    bool     valid;
    uint64_t xlsx_size;
    uint32_t xlsx_crc32;
    uint64_t exe_size;
    uint32_t exe_crc32;
} FileFingerprints;

static FileFingerprints g_fingerprints;

static uint32_t crc32_table[256];
static bool crc32_ready = false;

static void crc32_init(void) {
    if (crc32_ready) return;
    for (uint32_t i = 0; i < 256u; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc32_table[i] = c;
    }
    crc32_ready = true;
}

static bool file_crc32(const char *path, uint64_t *out_size, uint32_t *out_crc) {
    crc32_init();
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    uint8_t buf[65536];
    uint32_t crc = 0xFFFFFFFFu;
    uint64_t total = 0;
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        if (n == 0) break;
        total += (uint64_t)n;
        for (ssize_t i = 0; i < n; ++i) {
            crc = crc32_table[(crc ^ buf[i]) & 0xFFu] ^ (crc >> 8);
        }
    }
    close(fd);
    *out_size = total;
    *out_crc = crc ^ 0xFFFFFFFFu;
    return true;
}

static bool ensure_fingerprints(const char *dir) {
    if (g_fingerprints.valid) return true;
    char path[1024];
    // Key both snapshots against the mounted install root, even if the guest
    // changed working directory before opening the workbook.
    if (!win32_translate_path("/Battle Realms.xlsx", path, sizeof(path))) {
        if (snprintf(path, sizeof(path), "%s/Battle Realms.xlsx", dir) >= (int)sizeof(path)) return false;
    }
    if (!file_crc32(path, &g_fingerprints.xlsx_size, &g_fingerprints.xlsx_crc32)) return false;
    if (!win32_translate_path("/Battle_Realms_F.exe", path, sizeof(path))) {
        if (snprintf(path, sizeof(path), "%s/Battle_Realms_F.exe", dir) >= (int)sizeof(path)) return false;
    }
    if (!file_crc32(path, &g_fingerprints.exe_size, &g_fingerprints.exe_crc32)) return false;
    g_fingerprints.valid = true;
    return true;
}

static void patch_list_free(PatchList *pl) {
    free(pl->spans);
    free(pl->bytes);
    memset(pl, 0, sizeof(*pl));
}

static bool patch_list_append(PatchList *pl, uint32_t addr, const uint8_t *data, uint32_t len) {
    if (pl->count == pl->cap) {
        uint32_t ncap = pl->cap ? pl->cap * 2u : 256u;
        WbPatchSpan *ns = (WbPatchSpan *)realloc(pl->spans, (size_t)ncap * sizeof(WbPatchSpan));
        if (!ns) return false;
        pl->spans = ns;
        pl->cap = ncap;
    }
    if (pl->bytes_len + len > pl->bytes_cap) {
        uint32_t ncap = pl->bytes_cap ? pl->bytes_cap * 2u : 4096u;
        while (ncap < pl->bytes_len + len) ncap *= 2u;
        uint8_t *nb = (uint8_t *)realloc(pl->bytes, ncap);
        if (!nb) return false;
        pl->bytes = nb;
        pl->bytes_cap = ncap;
    }
    pl->spans[pl->count++] = (WbPatchSpan){ .addr = addr, .len = len };
    memcpy(pl->bytes + pl->bytes_len, data, len);
    pl->bytes_len += len;
    return true;
}

static bool collect_diffs(PatchList *pl, uint32_t base_addr, const uint8_t *before,
                          const uint8_t *after, uint32_t size) {
    uint32_t i = 0;
    while (i < size) {
        if (before[i] == after[i]) {
            ++i;
            continue;
        }
        uint32_t start = i;
        while (i < size) {
            if (before[i] != after[i]) {
                ++i;
                continue;
            }
            uint32_t gap = i;
            while (gap < size && gap - i < 16u && before[gap] == after[gap]) ++gap;
            if (gap < size && gap - i < 16u) {
                i = gap;
            } else {
                break;
            }
        }
        if (!patch_list_append(pl, base_addr + start, after + start, i - start)) return false;
    }
    return true;
}

static int read_all(int fd, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    while (len > 0) {
        ssize_t n = read(fd, p, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        p += (size_t)n;
        len -= (size_t)n;
    }
    return 0;
}

static int write_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        p += (size_t)n;
        len -= (size_t)n;
    }
    return 0;
}

static bool try_restore_cache(unsigned slot, const char *cache_name, uint32_t pop_bytes,
                              Cpu *cpu, const char *dir) {
    char path[768];
    if (snprintf(path, sizeof(path), "%s/%s", dir, cache_name) >= (int)sizeof(path)) return false;

    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;

    WbCacheHeader hdr;
    if (read_all(fd, &hdr, sizeof(hdr)) != 0) {
        close(fd);
        return false;
    }

    uint32_t expected_base = 0, expected_limit = 0;
    guest_heap_snap_bounds(slot, &expected_base, &expected_limit);
    uint32_t main_base = 0, main_end = 0;
    guest_heap_main_range(&main_base, &main_end);

    if (hdr.magic != WB_CACHE_MAGIC || hdr.version != WB_CACHE_VERSION ||
        hdr.slot != slot ||
        hdr.xlsx_size != g_fingerprints.xlsx_size ||
        hdr.xlsx_crc32 != g_fingerprints.xlsx_crc32 ||
        hdr.exe_size != g_fingerprints.exe_size ||
        hdr.exe_crc32 != g_fingerprints.exe_crc32 ||
        hdr.wb_base != expected_base ||
        hdr.wb_end < hdr.wb_base ||
        hdr.wb_committed < hdr.wb_end ||
        hdr.wb_committed > expected_limit ||
        (hdr.main_heap_patch_count > 0 && hdr.pre_main_end != main_end)) {
        WB_LOGI("%s mismatch (ver=%u main_end=%#x vs %#x, main_patches=%u); rebuilding",
                cache_name, hdr.version, main_end, hdr.pre_main_end, hdr.main_heap_patch_count);
        close(fd);
        return false;
    }

    size_t spans_bytes = (size_t)hdr.patch_count * sizeof(WbPatchSpan);
    WbPatchSpan *spans = spans_bytes ? (WbPatchSpan *)malloc(spans_bytes) : NULL;
    uint8_t *pdata = hdr.patch_data_size ? (uint8_t *)malloc(hdr.patch_data_size) : NULL;
    if ((spans_bytes && !spans) || (hdr.patch_data_size && !pdata)) {
        free(spans);
        free(pdata);
        close(fd);
        return false;
    }
    if ((spans_bytes && read_all(fd, spans, spans_bytes) != 0) ||
        (hdr.patch_data_size && read_all(fd, pdata, hdr.patch_data_size) != 0)) {
        free(spans);
        free(pdata);
        close(fd);
        return false;
    }

    if (guest_heap_snap_read_compact(slot, fd, hdr.wb_base, hdr.wb_end,
                                     hdr.wb_committed, hdr.arena_span_count) != 0) {
        WB_LOGE("%s compact read failed: %s", cache_name, strerror(errno));
        free(spans);
        free(pdata);
        close(fd);
        return false;
    }
    close(fd);

    uint32_t off = 0;
    for (uint32_t i = 0; i < hdr.patch_count; ++i) {
        if (off + spans[i].len > hdr.patch_data_size) break;
        memcpy(recomp_ptr(spans[i].addr), pdata + off, spans[i].len);
        off += spans[i].len;
    }
    free(spans);
    free(pdata);

    cpu->eax = hdr.saved_eax;
    cpu->esp += pop_bytes;
    WB_LOGI("%s HIT: loaded %.2f MiB (%u spans) into %.1f MiB arena, %u patches (%u B), eax=%u",
            cache_name, (double)hdr.arena_data_bytes / (1024.0 * 1024.0),
            hdr.arena_span_count,
            (double)(hdr.wb_committed - hdr.wb_base) / (1024.0 * 1024.0),
            hdr.patch_count, hdr.patch_data_size, hdr.saved_eax);
    return true;
}

static bool snapshot_load_or_run(unsigned slot, const char *cache_name, RecompFn fn,
                                 uint32_t ret_addr, uint32_t pop_bytes,
                                 bool capture_main_heap, Cpu *cpu) {
    const char *dir = win32_get_install_dir();
    const char *rdir = win32_get_runtime_dir();
    const char *cache_dir = win32_get_mod_cache_dir();
    if (!*cache_dir) cache_dir = (rdir && rdir[0]) ? rdir : dir;
    bool have_fp = ensure_fingerprints(dir);

    uint64_t t0 = wb_now_ms();
    if (have_fp) {
        if (try_restore_cache(slot, cache_name, pop_bytes, cpu, cache_dir)) {
            recomp_diag_record_cache(slot, true, wb_now_ms() - t0, "restored from session cache directory");
            return true;
        }
        if (cache_dir != dir && try_restore_cache(slot, cache_name, pop_bytes, cpu, dir)) {
            recomp_diag_record_cache(slot, true, wb_now_ms() - t0, "restored from installDir");
            return true;
        }
    }
    uint64_t miss_t0 = wb_now_ms();

    uint32_t main_base = 0, pre_main_end = 0;
    guest_heap_main_range(&main_base, &pre_main_end);
    uint32_t pre_main_size = capture_main_heap ? (pre_main_end - main_base) : 0u;

    uint8_t *pre_data = have_fp ? (uint8_t *)malloc(EXE_DATA_SIZE) : NULL;
    uint8_t *pre_main = (have_fp && pre_main_size) ? (uint8_t *)malloc(pre_main_size) : NULL;
    if (pre_data) memcpy(pre_data, recomp_ptr(EXE_DATA_BASE), EXE_DATA_SIZE);
    if (pre_main) memcpy(pre_main, recomp_ptr(main_base), pre_main_size);

    guest_heap_snap_begin(slot);

    cpu->esp -= 4u;
    recomp_write32(cpu->esp, ret_addr);
    fn(cpu);
    uint32_t saved_eax = cpu->eax;

    uint32_t wb_base = 0, wb_end = 0, wb_committed = 0;
    uint32_t foreign_ops = 0, live_blocks = 0, live_bytes = 0;
    guest_heap_snap_end(slot, &wb_base, &wb_end, &wb_committed,
                        &foreign_ops, &live_blocks, &live_bytes);

    if (!have_fp || !pre_data || saved_eax == 0) {
        WB_LOGI("%s skipped (fp=%d eax=%u foreign_ops=%u)",
                cache_name, (int)have_fp, saved_eax, foreign_ops);
        free(pre_data);
        free(pre_main);
        return true;
    }

    PatchList patches = {0};
    bool ok = collect_diffs(&patches, EXE_DATA_BASE, pre_data,
                            (const uint8_t *)recomp_ptr(EXE_DATA_BASE), EXE_DATA_SIZE);
    uint32_t data_patch_count = patches.count;
    if (ok && pre_main) {
        ok = collect_diffs(&patches, main_base, pre_main,
                           (const uint8_t *)recomp_ptr(main_base), pre_main_size);
    }
    uint32_t main_patch_count = patches.count - data_patch_count;
    free(pre_data);
    free(pre_main);

    if (!ok) {
        WB_LOGE("%s: diff collection OOM", cache_name);
        patch_list_free(&patches);
        return true;
    }

    char tmp_path[768], final_path[768];
    snprintf(tmp_path, sizeof(tmp_path), "%s/%s.tmp", cache_dir, cache_name);
    snprintf(final_path, sizeof(final_path), "%s/%s", cache_dir, cache_name);
    unlink(tmp_path);

    int fd = open(tmp_path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd >= 0) {
        WbCacheHeader hdr = {
            .magic = WB_CACHE_MAGIC,
            .version = WB_CACHE_VERSION,
            .saved_eax = saved_eax,
            .xlsx_size = g_fingerprints.xlsx_size,
            .xlsx_crc32 = g_fingerprints.xlsx_crc32,
            .exe_crc32 = g_fingerprints.exe_crc32,
            .exe_size = g_fingerprints.exe_size,
            .pre_main_end = pre_main_end,
            .wb_base = wb_base,
            .wb_end = wb_end,
            .wb_committed = wb_committed,
            .patch_count = patches.count,
            .patch_data_size = patches.bytes_len,
            .main_heap_patch_count = main_patch_count,
            .slot = slot,
        };

        uint32_t arena_spans = 0;
        uint64_t arena_bytes = 0;
        bool wrote = write_all(fd, &hdr, sizeof(hdr)) == 0 &&
                     (patches.count == 0 ||
                      write_all(fd, patches.spans,
                                (size_t)patches.count * sizeof(WbPatchSpan)) == 0) &&
                     (patches.bytes_len == 0 ||
                      write_all(fd, patches.bytes, patches.bytes_len) == 0) &&
                     guest_heap_snap_write_compact(slot, fd, &arena_spans, &arena_bytes) == 0;
        if (wrote) {
            hdr.arena_span_count = arena_spans;
            hdr.arena_data_bytes = arena_bytes;
            wrote = (lseek(fd, 0, SEEK_SET) == 0 && write_all(fd, &hdr, sizeof(hdr)) == 0);
        }
        close(fd);
        if (wrote && rename(tmp_path, final_path) == 0) {
            WB_LOGI("%s SAVED (compact): %.2f MiB (%u spans, live=%.2f MiB, %u blocks), "
                    "patches=%u (%u data + %u main_heap, %u B, foreign_ops=%u)",
                    cache_name,
                    (double)arena_bytes / (1024.0 * 1024.0), arena_spans,
                    (double)live_bytes / (1024.0 * 1024.0), live_blocks,
                    patches.count, data_patch_count, main_patch_count,
                    patches.bytes_len, foreign_ops);
            recomp_diag_record_cache(slot, false, wb_now_ms() - miss_t0, "rebuilt & saved");
        } else {
            WB_LOGE("%s save failed: %s", cache_name, strerror(errno));
            recomp_diag_record_cache(slot, false, wb_now_ms() - miss_t0, "rebuilt (save failed)");
            unlink(tmp_path);
        }
    } else {
        recomp_diag_record_cache(slot, false, wb_now_ms() - miss_t0, "rebuilt (open failed)");
    }
    patch_list_free(&patches);
    return true;
}

bool recomp_workbook_load_or_run(Cpu *cpu) {
    return snapshot_load_or_run(0u, "workbook.cache", fn_00606bb3, 0x4c1351u, 4u, true, cpu);
}

bool recomp_scriptcmd_load_or_run(Cpu *cpu) {
    return snapshot_load_or_run(1u, "scriptcmd.cache", fn_005bf055, 0x4c187bu, 0u, false, cpu);
}
#endif // the 1.60.1 cache layout is not valid for other images
