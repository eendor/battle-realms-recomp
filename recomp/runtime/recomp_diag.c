#include "recomp_diag.h"
#include "recomp_profile.h"
#include "gles_queue.h"
#include "guest_heap.h"

#include <android/log.h>
#include <dlfcn.h>
#include <sys/resource.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <time.h>

const char *win32_get_install_dir(void);
const char *win32_get_runtime_dir(void);
bool win32_window_active(void);
uint32_t win32_virtual_alloc_failures(void);

static pthread_mutex_t g_diag_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_renderer[128] = "unknown";
static char g_gl_version[128] = "unknown";
static char g_cache_status[2][128] = { "not yet run", "not yet run" };
static char g_stop_reason[64] = "none";
static char g_stop_detail[512] = "";

static uint64_t g_total_frames;
static uint64_t g_total_draws;
static uint64_t g_win_frames;
static uint64_t g_win_draws;
static int g_min_zoom = 100, g_max_zoom = -1;
static char g_last_zoom[24] = "n/a";
static int64_t  g_win_ns;
static uint64_t g_win_gl_idle_ns, g_win_game_wait_ns;
static double   g_last_gl_busy_ms = -1, g_last_game_wait_ms;
static int64_t  g_win_max_ns;
static int64_t  g_session_max_ns;
static double   g_last_avg_fps;
static double   g_last_min_fps;
static double   g_last_max_ms;
static double   g_last_avg_draws;
// One-ms buckets for the recent window; dt_ns above 5 s is already excluded.
static unsigned g_frame_ms[5001], g_last_p95_ms, g_last_p99_ms;
static uint64_t g_stutter_frames_33ms;
static uint64_t g_stutter_frames_50ms;
static int      g_render_w, g_render_h, g_disp_w, g_disp_h;
static int      g_fps_limit = -1, g_render_scale = 100;
static int64_t  g_last_flush_ns;

// Per-frame work counters and how many >50 ms frames coincided with each.
// A frame is "upload heavy" above 4 MiB of decoded texture data.
#define UPLOAD_HEAVY_BYTES (4u << 20)
static _Atomic uint64_t g_frame_work[DIAG_WORK_KINDS];
static uint64_t g_slow_shader, g_slow_readback, g_slow_upload, g_slow_unexplained;
// Slow frames left unexplained above, split by where the time went.
static uint64_t g_slow_disk, g_slow_game, g_slow_gpu;
static uint64_t g_total_shaders, g_total_readbacks;

static uint64_t g_live_frames;
static int64_t g_live_ns;
static _Atomic int g_live_fps_x10;

int recomp_diag_live_fps_x10(void) { return atomic_load(&g_live_fps_x10); }

void recomp_diag_note(unsigned kind, uint64_t amount) {
    if (kind < DIAG_WORK_KINDS) atomic_fetch_add(&g_frame_work[kind], amount);
}

static int64_t diag_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

typedef struct {
    char path[576], text[4608];
} DiagReport;

// Freeze watchdog: a foreground session with no frame for FREEZE_NS is
// recorded with what the GL thread and the game thread were doing, and the
// report is saved while it lasts, so a hang or a kill still leaves a trace.
#define FREEZE_NS 5000000000LL
static _Atomic int64_t g_last_frame_ns;
static uint64_t g_freezes;
static double   g_longest_freeze_s, g_freeze_s;
static bool     g_frozen;
static char     g_freeze_where[256] = "";

// A code address as library+offset (resolvable with the unstripped library).
static void describe_code(uintptr_t address, char *out, size_t size) {
    Dl_info info;
    if (!address) snprintf(out, size, "waiting for work");
    else if (dladdr((void *)address, &info) && info.dli_fname) {
        const char *name = strrchr(info.dli_fname, '/');
        snprintf(out, size, "%s+%#lx", name ? name + 1 : info.dli_fname,
                 (unsigned long)(address - (uintptr_t)info.dli_fbase));
    } else snprintf(out, size, "%#lx", (unsigned long)address);
}

// Peak resident memory of the app, from the kernel's resource accounting.
static unsigned peak_memory_mb(void) {
    struct rusage usage;
    return getrusage(RUSAGE_SELF, &usage) == 0 ? (unsigned)(usage.ru_maxrss >> 10) : 0;
}

static DiagReport pending_report;
static pthread_cond_t report_ready = PTHREAD_COND_INITIALIZER;
static pthread_cond_t report_written = PTHREAD_COND_INITIALIZER;
static unsigned long report_version, written_version;
static bool writer_started;

static void write_report(const DiagReport *report) {
    char temp[sizeof(report->path) + 8];
    snprintf(temp, sizeof(temp), "%s.XXXXXX", report->path);
    int fd = mkstemp(temp);
    if (fd < 0) return;
    FILE *file = fdopen(fd, "w");
    bool ok = false;
    if (file) {
        ok = fputs(report->text, file) >= 0;
        if (fclose(file) != 0) ok = false;
    } else close(fd);
    if (!ok || rename(temp, report->path) != 0) unlink(temp);
}

void recomp_cpu_allow_all(void);

static void *report_writer(void *unused) {
    recomp_cpu_allow_all();   // not on the big cores the render threads are pinned to
    (void)unused;
    pthread_mutex_lock(&g_diag_lock);
    for (;;) {
        while (written_version == report_version) pthread_cond_wait(&report_ready, &g_diag_lock);
        DiagReport snapshot = pending_report;
        unsigned long version = report_version;
        pthread_mutex_unlock(&g_diag_lock);
        write_report(&snapshot);
        pthread_mutex_lock(&g_diag_lock);
        written_version = version;
        pthread_cond_broadcast(&report_written);
    }
    return NULL;
}

// Keep slow flash storage off the render thread. A newer report can replace a
// pending one; explicit flushes still wait until their version (or later) is saved.
static void publish_locked(bool wait) {
    const char *dir = win32_get_runtime_dir();
    if (!dir || !dir[0]) dir = win32_get_install_dir();
    if (!dir || !dir[0]) return;
    snprintf(pending_report.path, sizeof(pending_report.path), "%s/diagnostics.txt", dir);
    char pacing[32];
    if (g_fps_limit > 0) snprintf(pacing, sizeof(pacing), "Capped (%d)", g_fps_limit);
    else snprintf(pacing, sizeof(pacing), "%s", g_fps_limit == 0 ? "VSync" : "Unlimited");
    double session_max_ms = (double)g_session_max_ns / 1e6;
    double avg_draws_all = g_total_frames ? (double)g_total_draws / (double)g_total_frames : 0.0;
    GuestHeapUsage heap;
    guest_heap_usage(&heap);
    unsigned peak_mb = peak_memory_mb();
    char freeze[400];
    if (!g_freezes) snprintf(freeze, sizeof(freeze), "none");
    else snprintf(freeze, sizeof(freeze), "%" PRIu64 ", longest %.1f s; %s %.1f s: %s",
                  g_freezes, g_longest_freeze_s,
                  g_frozen ? "FROZEN NOW for" : "last one recovered after",
                  g_freeze_s, g_freeze_where);
    snprintf(pending_report.text, sizeof(pending_report.text),
            "=== Battle Realms Android Recomp Diagnostics ===\n"
            "GPU Renderer: %s\n"
            "GLES Version: %s\n"
            "Render Scale: %d%% (%dx%d -> display %dx%d)\n"
            "FPS Limit: %s\n"
            "--- Performance Metrics ---\n"
            "Total Frames: %" PRIu64 "\n"
            "Recent Avg FPS: %.1f\n"
            "Recent P95 Frame: %u ms\n"
            "Recent P99 Frame: %u ms\n"
            "Recent Worst Frame: %.1f ms (%.1f FPS)\n"
            "Session Worst Frame: %.1f ms\n"
            "Stutter Frames (>33ms / >50ms): %" PRIu64 " / %" PRIu64 "\n"
            "Avg Draw Calls/Frame: %.1f (recent %.1f)\n"
            "Recent frame split: GL thread busy %.1f ms, game thread waiting for GL %.1f ms\n"
            "Recent gameplay zoom (100%% = farthest): %s\n"
            "Slow (>50ms) frames with shader compile / GPU readback / >4MiB upload: "
            "%" PRIu64 " / %" PRIu64 " / %" PRIu64 "\n"
            "Other slow frames by wait (file reads / game thread / GPU / other): "
            "%" PRIu64 " / %" PRIu64 " / %" PRIu64 " / %" PRIu64 "\n"
            "Shader programs built: %" PRIu64 ", GPU readbacks: %" PRIu64 "\n"
            "--- Memory ---\n"
            "Game heap: %u / %u MiB, extra heap: %u / %u MiB\n"
            "Failed game allocations: %u (largest %u KiB), failed VirtualAlloc: %u\n"
            "App memory peak: %u MiB\n"
            "Freezes (no frame for 5 s): %s\n"
            "--- Cache Status ---\n"
            "workbook.cache: %s\n"
            "scriptcmd.cache: %s\n"
            "--- Session Status ---\n"
            "Stop Reason: %s\n"
            "Detail: %s\n",
            g_renderer, g_gl_version,
            g_render_scale, g_render_w, g_render_h, g_disp_w, g_disp_h,
            pacing,
            g_total_frames,
            g_last_avg_fps, g_last_p95_ms, g_last_p99_ms,
            g_last_max_ms, g_last_min_fps,
            session_max_ms,
            g_stutter_frames_33ms, g_stutter_frames_50ms,
            avg_draws_all, g_last_avg_draws, g_last_gl_busy_ms, g_last_game_wait_ms, g_last_zoom,
            g_slow_shader, g_slow_readback, g_slow_upload,
            g_slow_disk, g_slow_game, g_slow_gpu, g_slow_unexplained,
            g_total_shaders, g_total_readbacks,
            heap.main_used >> 20, heap.main_capacity >> 20,
            heap.extra_used >> 20, heap.extra_capacity >> 20,
            heap.failures, heap.largest_failure >> 10, win32_virtual_alloc_failures(),
            peak_mb, freeze,
            g_cache_status[0], g_cache_status[1],
            g_stop_reason, g_stop_detail[0] ? g_stop_detail : "(running / clean exit)");
    if (!writer_started) {
        pthread_t thread;
        if (pthread_create(&thread, NULL, report_writer, NULL) != 0) {
            if (wait) write_report(&pending_report);
            return;
        }
        pthread_detach(thread);
        writer_started = true;
    }
    unsigned long version = ++report_version;
    pthread_cond_signal(&report_ready);
    while (wait && written_version < version) pthread_cond_wait(&report_written, &g_diag_lock);
}

void recomp_diag_set_gpu(const char *renderer, const char *version) {
    pthread_mutex_lock(&g_diag_lock);
    if (renderer) snprintf(g_renderer, sizeof(g_renderer), "%s", renderer);
    if (version) snprintf(g_gl_version, sizeof(g_gl_version), "%s", version);
    pthread_mutex_unlock(&g_diag_lock);
}

void recomp_diag_record_cache(unsigned slot, bool hit, uint64_t ms, const char *detail) {
    if (slot >= 2) return;
    pthread_mutex_lock(&g_diag_lock);
    snprintf(g_cache_status[slot], sizeof(g_cache_status[slot]),
             "%s (%" PRIu64 " ms)%s%s",
             hit ? "HIT" : "MISS", ms,
             (detail && detail[0]) ? " — " : "",
             (detail && detail[0]) ? detail : "");
    publish_locked(true);
    pthread_mutex_unlock(&g_diag_lock);
}

static void *freeze_watchdog(void *unused);
static void start_watchdog(void) {
    pthread_t thread;
    if (pthread_create(&thread, NULL, freeze_watchdog, NULL) == 0) pthread_detach(thread);
}

static const char *const kGameWaits[] = {
    [GLES_WAIT_NONE] = "running game code",
    [GLES_WAIT_SYNC] = "waiting for a GL thread task",
    [GLES_WAIT_FRAME] = "waiting for the GPU to finish a frame",
    [GLES_WAIT_SPACE] = "waiting for room in the GL command queue",
};

static void *freeze_watchdog(void *unused) {
    (void)unused;
    recomp_cpu_allow_all();   // not on the big cores the render threads are pinned to
    int64_t resumed_ns = 0;
    bool was_active = true;
    uint64_t sequence_at_start = 0;
    int64_t saved_ns = 0;
    for (;;) {
        sleep(1);
        int64_t now = diag_now_ns();
        bool active = win32_window_active();
        if (active && !was_active) resumed_ns = now;   // time in the background is not a freeze
        was_active = active;
        int64_t last = atomic_load_explicit(&g_last_frame_ns, memory_order_relaxed);
        if (resumed_ns > last) last = resumed_ns;
        GlesQueueState gl;
        gles_queue_state(&gl);
        pthread_mutex_lock(&g_diag_lock);
        if (!active || now - last < FREEZE_NS) {
            if (g_frozen) {
                g_frozen = false;
                publish_locked(false);
            }
            pthread_mutex_unlock(&g_diag_lock);
            continue;
        }
        if (!g_frozen) {
            g_frozen = true;
            ++g_freezes;
            sequence_at_start = gl.sequence;
            saved_ns = 0;
        }
        g_freeze_s = (double)(now - last) / 1e9;
        if (g_freeze_s > g_longest_freeze_s) g_longest_freeze_s = g_freeze_s;
        char command[96], task[96] = "";
        describe_code(gl.command, command, sizeof(command));
        if (gl.task) {
            char name[88];
            describe_code(gl.task, name, sizeof(name));
            snprintf(task, sizeof(task), " task %s", name);
        }
        snprintf(g_freeze_where, sizeof(g_freeze_where),
                 "game thread %s; GL thread %s%s%s, %" PRIu64 " KiB of GL commands since it began",
                 gl.game_wait < sizeof(kGameWaits) / sizeof(kGameWaits[0]) ? kGameWaits[gl.game_wait] : "?",
                 gl.command ? "in " : "", command, task, (gl.sequence - sequence_at_start) >> 10);
        // Saved straight away and then every 5 s while it lasts.
        if (!saved_ns || now - saved_ns >= FREEZE_NS) {
            saved_ns = now;
            recomp_android_log(ANDROID_LOG_WARN, "recomp", "Freeze %.0f s: %s", g_freeze_s, g_freeze_where);
            publish_locked(false);
        }
        pthread_mutex_unlock(&g_diag_lock);
    }
    return NULL;
}

void recomp_diag_record_frame(int64_t dt_ns, uint32_t draws, int render_w, int render_h,
                              int display_w, int display_h, int fps_limit, int render_scale) {
    uint64_t work[DIAG_WORK_KINDS];
    for (unsigned i = 0; i < DIAG_WORK_KINDS; ++i) work[i] = atomic_exchange(&g_frame_work[i], 0);
    atomic_store_explicit(&g_last_frame_ns, diag_now_ns(), memory_order_relaxed);
    static pthread_once_t watchdog_once = PTHREAD_ONCE_INIT;
    pthread_once(&watchdog_once, start_watchdog);
    if (dt_ns <= 0 || dt_ns > 5000000000LL) return;
    pthread_mutex_lock(&g_diag_lock);
    g_total_shaders += work[DIAG_WORK_SHADER];
    g_total_readbacks += work[DIAG_WORK_READBACK];
    if (dt_ns > 50000000LL) {
        bool explained = false;
        if (work[DIAG_WORK_SHADER]) { ++g_slow_shader; explained = true; }
        if (work[DIAG_WORK_READBACK]) { ++g_slow_readback; explained = true; }
        if (work[DIAG_WORK_UPLOAD_BYTES] > UPLOAD_HEAVY_BYTES) { ++g_slow_upload; explained = true; }
        if (!explained) {
            uint64_t dt = (uint64_t)dt_ns;
            if (work[DIAG_WORK_DISK_NS] * 4 > dt) ++g_slow_disk;          // a quarter of it reading files
            else if (work[DIAG_WORK_IDLE_NS] * 2 > dt) ++g_slow_game;     // GL thread mostly waiting for the game
            else if (work[DIAG_WORK_SWAP_NS] * 2 > dt) ++g_slow_gpu;      // mostly waiting for the GPU
            else ++g_slow_unexplained;
        }
    }
    // Short window for the on-screen FPS counter.
    ++g_live_frames;
    g_live_ns += dt_ns;
    if (g_live_ns >= 500000000LL) {
        atomic_store(&g_live_fps_x10, (int)((double)g_live_frames * 1e10 / (double)g_live_ns));
        g_live_frames = 0;
        g_live_ns = 0;
    }
    ++g_total_frames;
    g_total_draws += draws;
    ++g_win_frames;
    int zoom = recomp_world_zoom_percent();
    if (zoom >= 0) {
        if (zoom < g_min_zoom) g_min_zoom = zoom;
        if (zoom > g_max_zoom) g_max_zoom = zoom;
    }
    ++g_frame_ms[(dt_ns + 999999) / 1000000];
    g_win_draws += draws;
    g_win_ns += dt_ns;
    g_win_gl_idle_ns += work[DIAG_WORK_IDLE_NS];
    g_win_game_wait_ns += work[DIAG_WORK_GAME_WAIT_NS];
    if (dt_ns > g_win_max_ns) g_win_max_ns = dt_ns;
    if (dt_ns > g_session_max_ns) g_session_max_ns = dt_ns;
    if (dt_ns > 33333333LL) ++g_stutter_frames_33ms;
    if (dt_ns > 50000000LL) ++g_stutter_frames_50ms;
    g_render_w = render_w;
    g_render_h = render_h;
    g_disp_w = display_w;
    g_disp_h = display_h;
    g_fps_limit = fps_limit;
    g_render_scale = render_scale;

    int64_t now = diag_now_ns();
    if (g_last_flush_ns == 0) g_last_flush_ns = now;
    if (now - g_last_flush_ns >= 5000000000LL && g_win_frames > 0 && g_win_ns > 0) {
        if (g_max_zoom < 0) strcpy(g_last_zoom, "n/a");
        else snprintf(g_last_zoom, sizeof(g_last_zoom), "%d..%d%%", g_min_zoom, g_max_zoom);
        g_min_zoom = 100;
        g_max_zoom = -1;
        g_last_avg_fps = (double)g_win_frames * 1e9 / (double)g_win_ns;
        g_last_max_ms = (double)g_win_max_ns / 1e6;
        g_last_min_fps = g_win_max_ns > 0 ? (1e9 / (double)g_win_max_ns) : 0.0;
        g_last_avg_draws = (double)g_win_draws / (double)g_win_frames;
        double idle = g_win_gl_idle_ns < (uint64_t)g_win_ns ? (double)g_win_gl_idle_ns : (double)g_win_ns;
        g_last_gl_busy_ms = ((double)g_win_ns - idle) / 1e6 / (double)g_win_frames;
        g_last_game_wait_ms = (double)g_win_game_wait_ns / 1e6 / (double)g_win_frames;
        recomp_android_log(ANDROID_LOG_INFO, "recomp",
                           "Perf: avg=%.1f FPS, worst=%.1f ms, draws=%.0f/f, res=%dx%d (%d%%), world_zoom=%s",
                           g_last_avg_fps, g_last_max_ms, g_last_avg_draws,
                           g_render_w, g_render_h, g_render_scale, g_last_zoom);
        uint64_t rank95 = (95 * g_win_frames + 99) / 100;
        uint64_t rank99 = (99 * g_win_frames + 99) / 100;
        uint64_t count = 0;
        for (unsigned ms = 1; ms <= 5000; ++ms) {
            uint64_t previous = count;
            count += g_frame_ms[ms];
            if (previous < rank95 && count >= rank95) g_last_p95_ms = ms;
            if (count >= rank99) { g_last_p99_ms = ms; break; }
        }
        memset(g_frame_ms, 0, sizeof(g_frame_ms));
        publish_locked(false);
        g_win_frames = 0;
        g_win_draws = 0;
        g_win_ns = 0;
        g_win_gl_idle_ns = g_win_game_wait_ns = 0;
        g_win_max_ns = 0;
        g_last_flush_ns = now;
    }
    pthread_mutex_unlock(&g_diag_lock);
}

void recomp_diag_record_stop(const char *reason, const char *detail) {
    pthread_mutex_lock(&g_diag_lock);
    if (reason) snprintf(g_stop_reason, sizeof(g_stop_reason), "%s", reason);
    if (detail) snprintf(g_stop_detail, sizeof(g_stop_detail), "%s", detail);
    publish_locked(true);
    pthread_mutex_unlock(&g_diag_lock);
}

void recomp_diag_flush(void) {
    pthread_mutex_lock(&g_diag_lock);
    publish_locked(true);
    pthread_mutex_unlock(&g_diag_lock);
}
