#include "gles_platform.h"
#include "gles_handoff.h"
#include "gles_queue.h"
#include "gles_provider.h"
#ifdef RECOMP_PACKAGED_GPU
#include "gles_blob_cache.h"
#endif
#include "gles_extensions.h"
#include "android_perfhint.h"
#include "recomp_profile.h"
#include "recomp_diag.h"

#include <EGL/egl.h>
#include <android/log.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define LOGE(...) recomp_android_log(ANDROID_LOG_ERROR, "recomp", __VA_ARGS__)
#define LOGI(...) recomp_android_log(ANDROID_LOG_INFO, "recomp", __VA_ARGS__)

static _Atomic uint32_t submit_lock_state;

static inline void submit_lock_acquire(void) {
    uint32_t expected = 0u;
    if (__builtin_expect(atomic_compare_exchange_strong_explicit(
            &submit_lock_state, &expected, 1u, memory_order_acquire, memory_order_relaxed), 1))
        return;
    for (;;) {
        if (expected == 2u ||
            atomic_compare_exchange_strong_explicit(&submit_lock_state, &expected, 2u,
                                                    memory_order_relaxed, memory_order_relaxed))
            gles_futex_wait(&submit_lock_state, 2u);
        expected = 0u;
        if (atomic_compare_exchange_strong_explicit(&submit_lock_state, &expected, 2u,
                                                    memory_order_acquire, memory_order_relaxed))
            return;
    }
}

static inline void submit_lock_release(void) {
    if (__builtin_expect(atomic_exchange_explicit(&submit_lock_state, 0u, memory_order_release) != 1u, 0))
        gles_futex_wake(&submit_lock_state, 1);
}

static pthread_t worker;
static int worker_started;
static _Thread_local int on_worker;
static _Thread_local int submitter_tid;
static _Thread_local void *direct_command;
static _Atomic int last_submitter_tid;
static bool sync_commands;

int gles_last_submitter_tid(void) {
    return atomic_load_explicit(&last_submitter_tid, memory_order_relaxed);
}

static EGLDisplay display = EGL_NO_DISPLAY;
static EGLConfig config;
static EGLContext context = EGL_NO_CONTEXT;
static EGLSurface offscreen = EGL_NO_SURFACE;
static EGLSurface onscreen = EGL_NO_SURFACE;
static ANativeWindow *window;
static int window_requested;
static int swap_interval = -1;
static uint32_t surface_generation;
static bool onscreen_bound;
static int offscreen_width, offscreen_height;
static _Atomic uint64_t screen_size = (UINT64_C(1920) << 32) | 1080u;
static _Atomic uint64_t mobile_mode;
static _Atomic int render_scale_pct = 100;
static _Atomic bool window_attached;
static pthread_mutex_t layout_lock = PTHREAD_MUTEX_INITIALIZER;
static GlesRect display_insets;
static GlesFrame presented_frame;
static uint16_t gamma_ramp[3][256];
static bool gamma_adjusted;

static void *render_thread(void *arg) {
    (void)arg;
    pthread_setname_np(pthread_self(), "br-gles");
    recomp_perfhint_register_thread();
    on_worker = 1;
    gles_queue_consume();
    return NULL;
}

bool gles_on_render_thread(void) { return on_worker != 0; }

// Caller holds submit_lock.
static bool start_worker(void) {
    if (worker_started) return true;
    // BR_GLES_SYNC=1 (or the draw audit) waits for every command, which
    // restores the old lock-step behaviour for debugging.
    const char *sync = getenv("BR_GLES_SYNC");
    sync_commands = recomp_audit_draws || (sync && *sync && *sync != '0');
    if (pthread_create(&worker, NULL, render_thread, NULL) != 0) return false;
    worker_started = 1;
    if (sync_commands) LOGI("GL command stream: synchronous");
    return true;
}

void *gles_begin_command(size_t size) {
    if (on_worker) {
        // Commands issued by the GL thread itself (for example a resource
        // released inside a synchronous task) run in place.
        direct_command = malloc(size ? size : 1);
        return direct_command;
    }
    if (!submitter_tid) submitter_tid = gettid();
    submit_lock_acquire();
    if (atomic_load_explicit(&last_submitter_tid, memory_order_relaxed) != submitter_tid)
        atomic_store_explicit(&last_submitter_tid, submitter_tid, memory_order_relaxed);
    void *payload = start_worker() ? gles_queue_reserve(size) : NULL;
    if (!payload) submit_lock_release();
    return payload;
}

static void run_noop(void *arg) { (void)arg; }

void gles_end_command(GlesCommand fn) {
    if (on_worker) {
        void *payload = direct_command;
        direct_command = NULL;
        fn(payload);
        free(payload);
        return;
    }
    gles_queue_commit(fn);
    submit_lock_release();
    if (sync_commands) gles_run(run_noop, NULL);
}

bool gles_post(GlesCommand fn, const void *payload, size_t size) {
    void *slot = gles_begin_command(size);
    if (!slot) return false;
    if (size) memcpy(slot, payload, size);
    gles_end_command(fn);
    return true;
}

typedef struct {
    void (*task)(void *);
    void *arg;
    _Atomic uint32_t done;
} SyncTask;

static void run_sync_task(void *payload) {
    SyncTask *sync;
    memcpy(&sync, payload, sizeof(sync));
    sync->task(sync->arg);
    gles_publish_phase(&sync->done, GLES_SUBMITTED);
}

int gles_run(void (*task)(void *), void *arg) {
    if (on_worker) {
        task(arg);
        return 1;
    }
    SyncTask sync = { task, arg, GLES_COMPLETE };
    SyncTask *pointer = &sync;
    void *payload = gles_begin_command(sizeof(pointer));
    if (!payload) return 0;
    memcpy(payload, &pointer, sizeof(pointer));
    // Everything submitted earlier runs first, so the task sees all of it.
    gles_queue_commit(run_sync_task);
    submit_lock_release();
    gles_await_phase(&sync.done, GLES_SUBMITTED);
    return 1;
}

void gles_finish(void) {
    gles_run(run_noop, NULL);
}

void gles_set_insets(GlesRect insets) {
    pthread_mutex_lock(&layout_lock);
    display_insets = insets;
    pthread_mutex_unlock(&layout_lock);
}

GlesRect gles_safe_rect(int width, int height) {
    pthread_mutex_lock(&layout_lock);
    GlesRect r = display_insets;
    pthread_mutex_unlock(&layout_lock);
    if (r.left < 0 || r.right < 0 || r.left + r.right >= width)
        r.left = r.right = 0;
    if (r.top < 0 || r.bottom < 0 || r.top + r.bottom >= height)
        r.top = r.bottom = 0;
    r.right = width - r.right;
    r.bottom = height - r.bottom;
    return r;
}

bool gles_set_presented_frame(GlesFrame frame) {
    pthread_mutex_lock(&layout_lock);
    bool mode_changed = frame.stretched != presented_frame.stretched;
    presented_frame = frame;
    pthread_mutex_unlock(&layout_lock);
    return mode_changed;
}

GlesFrame gles_presented_frame(void) {
    pthread_mutex_lock(&layout_lock);
    GlesFrame frame = presented_frame;
    pthread_mutex_unlock(&layout_lock);
    return frame;
}

void gles_set_gamma(const uint16_t ramp[3][256]) {
    bool identity = true;
    for (unsigned c = 0; c < 3; ++c)
        for (unsigned i = 0; i < 256; ++i) identity &= ramp[c][i] == i * 257u;
    pthread_mutex_lock(&layout_lock);
    memcpy(gamma_ramp, ramp, sizeof(gamma_ramp));
    gamma_adjusted = !identity;
    pthread_mutex_unlock(&layout_lock);
}

bool gles_get_gamma(uint16_t ramp[3][256]) {
    pthread_mutex_lock(&layout_lock);
    bool adjusted = gamma_adjusted;
    if (adjusted) memcpy(ramp, gamma_ramp, sizeof(gamma_ramp));
    pthread_mutex_unlock(&layout_lock);
    return adjusted;
}

void gles_set_render_scale(int percent) {
    // The guest binds its projection, UI and input coordinates to one mode per boot.
    if (atomic_load(&mobile_mode)) return;
    if (percent < 50 || percent > 100) percent = 100;
    atomic_store_explicit(&render_scale_pct, percent, memory_order_relaxed);
}

int gles_get_render_scale(void) {
    return atomic_load_explicit(&render_scale_pct, memory_order_relaxed);
}

bool gles_mobile_display_size(uint32_t *width, uint32_t *height) {
    uint64_t size = atomic_load(&mobile_mode);
    if (size) {
        *width = size >> 32;
        *height = (uint32_t)size;
        return true;
    }
    if (!atomic_load(&window_attached)) return false;
    size = atomic_load_explicit(&screen_size, memory_order_relaxed);
    GlesRect r = gles_safe_rect((int)(size >> 32), (int)(uint32_t)size);
    uint32_t w = (uint32_t)(r.right - r.left);
    uint32_t h = (uint32_t)(r.bottom - r.top);
    if (!gles_scaled_size(&w, &h, gles_get_render_scale())) return false;
    *width = w;
    *height = h;
    return true;
}

void gles_latch_mobile_mode(void) {
    uint32_t width, height;
    if (!gles_mobile_display_size(&width, &height)) return;
    atomic_store(&mobile_mode, ((uint64_t)width << 32) | height);
    LOGI("Mobile render mode latched: %ux%u (scale=%d%%)", width, height, gles_get_render_scale());
}

void gles_display_size(uint32_t *width, uint32_t *height) {
    if (!gles_mobile_display_size(width, height)) {
        uint64_t size = atomic_load_explicit(&screen_size, memory_order_relaxed);
        *width = size >> 32;
        *height = (uint32_t)size;
    }
}

#ifdef RECOMP_PACKAGED_GPU
static void *angle_proc(const char *name) { return (void *)eglGetProcAddress(name); }
#endif

static int initialize_display(EGLDisplay new_display, GpuProvider provider) {
    EGLContext new_context = EGL_NO_CONTEXT;
    EGLSurface new_surface = EGL_NO_SURFACE, new_window = EGL_NO_SURFACE;
    EGLConfig new_config;
    uint32_t width, height;
    gles_display_size(&width, &height);
    const EGLint config_attrs[] = {
        EGL_MIN_SWAP_INTERVAL, 0,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    const EGLint context_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    const EGLint surface_attrs[] = { EGL_WIDTH, width, EGL_HEIGHT, height, EGL_NONE };
    EGLint count;
    if (new_display == EGL_NO_DISPLAY || !eglInitialize(new_display, NULL, NULL) ||
        !eglBindAPI(EGL_OPENGL_ES_API)) goto fail;
#ifdef RECOMP_PACKAGED_GPU
    // Android already caches shaders for its own EGL; ANGLE needs ours.
    if (provider == GPU_ANGLE) gles_blob_cache_attach(new_display, angle_proc);
#endif
    // EGL silently clamps a requested interval to the config's limits. Prefer
    // a window that accepts immediate swaps; keep vsync-only devices working.
    if (!eglChooseConfig(new_display, config_attrs, &new_config, 1, &count) || !count) {
        if (!eglChooseConfig(new_display, config_attrs + 2, &new_config, 1, &count) || !count)
            goto fail;
    }
    new_context = eglCreateContext(new_display, new_config, EGL_NO_CONTEXT, context_attrs);
    if (new_context == EGL_NO_CONTEXT) goto fail;
    new_surface = eglCreatePbufferSurface(new_display, new_config, surface_attrs);
    if (new_surface == EGL_NO_SURFACE ||
        !eglMakeCurrent(new_display, new_surface, new_surface, new_context)) goto fail;

#ifdef RECOMP_PACKAGED_GPU
    if (!gles_provider_bind(provider)) goto fail;
    // Verify the Android window before creating guest GL resources. A backend
    // can support pbuffers but fail at WSI or its first swap.
    if (window) {
        new_window = eglCreateWindowSurface(new_display, new_config, window, NULL);
        if (!new_window || !eglMakeCurrent(new_display, new_window, new_window, new_context)) goto fail;
        const GLfloat black[] = {0, 0, 0, 1};
        glClearBufferfv(GL_COLOR, 0, black);
        if (!eglSwapBuffers(new_display, new_window)) goto fail;
    }
    LOGI("Graphics backend: %s", gles_provider_name(provider));
#else
    (void)provider;
#endif
    onscreen = new_window;
    onscreen_bound = new_window != EGL_NO_SURFACE;
    display = new_display;
    config = new_config;
    context = new_context;
    offscreen = new_surface;
    offscreen_width = (int)width;
    offscreen_height = (int)height;
    gles_load_extensions();
    LOGI("GLES paths: base vertex=%s, surface copy=%s, BGRA8 uploads=%s, markers=%s",
         gles_ext.draw_elements_base_vertex ? "GPU" : "rebase",
         gles_ext.copy_image ? "copy image" : "framebuffer blit",
         gles_ext.bgra8 ? "direct" : "convert", gles_ext.insert_marker ? "EXT" : "off");
    LOGI("GLES renderer: %s (%s)", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    return 1;

fail:
    LOGE("EGL could not initialize GLES3: %#x", eglGetError());
    if (new_display != EGL_NO_DISPLAY) {
        eglMakeCurrent(new_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (new_window != EGL_NO_SURFACE) eglDestroySurface(new_display, new_window);
        if (new_surface != EGL_NO_SURFACE) eglDestroySurface(new_display, new_surface);
        if (new_context != EGL_NO_CONTEXT) eglDestroyContext(new_display, new_context);
        eglTerminate(new_display);
        eglReleaseThread();
    }
    return 0;
}

int gles_initialize(void) {
    if (context != EGL_NO_CONTEXT) return 1;
#ifdef RECOMP_PACKAGED_GPU
    GpuProvider order[3];
    unsigned count = gles_provider_order(order);
    for (unsigned i = 0; i < count; ++i) {
        GpuProvider provider = order[i];
        if (gles_provider_open(provider) && initialize_display(gles_provider_display(provider), provider))
            return 1;
        LOGI("Graphics backend unavailable: %s", gles_provider_name(provider));
        gles_provider_finish_trial();
        gles_provider_restore_env();
    }
    return 0;
#else
    return initialize_display(eglGetDisplay(EGL_DEFAULT_DISPLAY), GPU_SYSTEM);
#endif
}

static void detach_surface(void) {
    onscreen_bound = false;
    if (onscreen == EGL_NO_SURFACE) return;
    eglMakeCurrent(display, offscreen, offscreen, context);
    eglDestroySurface(display, onscreen);
    onscreen = EGL_NO_SURFACE;
    swap_interval = -1;
}

static void replace_window(void *arg) {
    ANativeWindow *next = arg;
    window_requested = 1;
    if (next) {
        int width = ANativeWindow_getWidth(next), height = ANativeWindow_getHeight(next);
        if (width > 0 && height > 0)
            atomic_store_explicit(&screen_size, ((uint64_t)width << 32) | (uint32_t)height,
                                  memory_order_relaxed);
    }
    if (!next && !window) return;
    // Always detach the old EGLSurface on resume/surface replacement — even when
    // Android hands back the same ANativeWindow* after lock/unlock or app switch,
    // its underlying swapchain/buffer queue may have been invalidated (#38).
    if (next) ANativeWindow_acquire(next);
    detach_surface();
    if (window) ANativeWindow_release(window);
    window = next;
    ++surface_generation;
    atomic_store(&window_attached, next != NULL);
    gles_set_presented_frame((GlesFrame){0});
}

uint32_t gles_surface_generation(void) {
    return surface_generation;
}

void gles_set_window(ANativeWindow *next) {
    gles_run(replace_window, next);
}

int gles_begin_present(int interval, int *width, int *height) {
    if (window && onscreen == EGL_NO_SURFACE) {
        onscreen = eglCreateWindowSurface(display, config, window, NULL);
        if (onscreen == EGL_NO_SURFACE ||
            !eglMakeCurrent(display, onscreen, onscreen, context)) {
            LOGE("EGL could not attach the Android surface: %#x", eglGetError());
            detach_surface();
            return 0;
        }
        onscreen_bound = true;
        ++surface_generation;
    }
    if (onscreen == EGL_NO_SURFACE) {
        if (window_requested) return 0;
        *width = offscreen_width;
        *height = offscreen_height;
        return 1;
    }
    if (!onscreen_bound) {
        if (!eglMakeCurrent(display, onscreen, onscreen, context)) {
            LOGE("EGL could not rebind the Android surface: %#x", eglGetError());
            detach_surface();
            return 0;
        }
        onscreen_bound = true;
        ++surface_generation;
    }
    if (interval != swap_interval && eglSwapInterval(display, interval))
        swap_interval = interval;
    if (!eglQuerySurface(display, onscreen, EGL_WIDTH, width) ||
        !eglQuerySurface(display, onscreen, EGL_HEIGHT, height))
        return 0;
    if ((*width <= 0 || *height <= 0) && window) {
        *width = ANativeWindow_getWidth(window);
        *height = ANativeWindow_getHeight(window);
    }
    return *width > 0 && *height > 0;
}

static void dump_frame(uint64_t frame, int width, int height) {
    const char *path = getenv("BR_FRAME_DUMP");
    if (!path) return;
    const char *interval_text = getenv("BR_FRAME_INTERVAL");
    unsigned long interval = interval_text ? strtoul(interval_text, NULL, 10) : 120;
    if (frame != 1 && (!interval || frame % interval)) return;
    uint8_t *rgba = malloc((size_t)width * height * 4);
    uint8_t *rgb = malloc((size_t)width * 3);
    FILE *file = rgba && rgb ? fopen(path, "wb") : NULL;
    if (file) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        fprintf(file, "P6\n%d %d\n255\n", width, height);
        for (int y = height - 1; y >= 0; --y) {
            const uint8_t *row = rgba + (size_t)y * width * 4;
            for (int x = 0; x < width; ++x) {
                rgb[x * 3] = row[x * 4];
                rgb[x * 3 + 1] = row[x * 4 + 1];
                rgb[x * 3 + 2] = row[x * 4 + 2];
            }
            fwrite(rgb, 3, width, file);
        }
        fclose(file);
    }
    free(rgb);
    free(rgba);
}

int gles_end_present(uint64_t frame, int width, int height) {
    if (recomp_audit_draws && gles_ext.insert_marker) gles_ext.insert_marker(0, "Battle Realms: present");
    dump_frame(frame, width, height);
    if (onscreen == EGL_NO_SURFACE) {
        glFlush();
        return 1;
    }
    struct timespec swap_from, swap_to;
    clock_gettime(CLOCK_MONOTONIC, &swap_from);
    EGLBoolean swapped = eglSwapBuffers(display, onscreen);
    clock_gettime(CLOCK_MONOTONIC, &swap_to);
    recomp_diag_note(DIAG_WORK_SWAP_NS, (uint64_t)((swap_to.tv_sec - swap_from.tv_sec) * 1000000000LL +
                                                   (swap_to.tv_nsec - swap_from.tv_nsec)));
    if (swapped) {
#ifdef RECOMP_PACKAGED_GPU
        if (frame == 1) gles_provider_finish_trial();
#endif
        return 1;
    }
    LOGE("eglSwapBuffers: %#x", eglGetError());
    detach_surface();
    return 0;
}

static void release_egl(void *unused) {
    (void)unused;
    if (display != EGL_NO_DISPLAY) {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (onscreen != EGL_NO_SURFACE) eglDestroySurface(display, onscreen);
        if (offscreen != EGL_NO_SURFACE) eglDestroySurface(display, offscreen);
        eglDestroyContext(display, context);
        eglTerminate(display);
        eglReleaseThread();
#ifdef RECOMP_PACKAGED_GPU
        gles_provider_finish_trial();
        gles_provider_restore_env();
#endif
        onscreen = offscreen = EGL_NO_SURFACE;
        onscreen_bound = false;
        context = EGL_NO_CONTEXT;
        gles_ext = (GlesExtensions){0};
        display = EGL_NO_DISPLAY;
        swap_interval = -1;
    }
    if (window) ANativeWindow_release(window);
    window = NULL;
    atomic_store(&window_attached, false);
    atomic_store(&mobile_mode, 0);
    gles_set_presented_frame((GlesFrame){0});
    pthread_mutex_lock(&layout_lock);
    gamma_adjusted = false;
    pthread_mutex_unlock(&layout_lock);
}

void gles_shutdown(void) {
    gles_run(release_egl, NULL);
}
