#include "gles_platform.h"
#include "android_perfhint.h"
#include "recomp_profile.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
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

static pthread_mutex_t submit_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t work_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t work_ready = PTHREAD_COND_INITIALIZER;
static pthread_cond_t work_done = PTHREAD_COND_INITIALIZER;
// Handoff to the GL thread. Every draw, clear and present is a synchronous
// call, hundreds per frame, so a condition-variable sleep/wake per call
// dominated frame time. Both sides now spin briefly on sequence numbers and
// only fall back to the condition variables when the other side is slow
// (vsync, long draws) or idle (between frames). The waiting flags pair with
// the sequence numbers in a Dekker pattern; all accesses are seq_cst.
static void (*work)(void *);
static void *work_arg;
static _Atomic uint32_t submit_seq, done_seq;
static _Atomic bool worker_waiting, submitter_waiting;
#define SPIN_NS 200000ull  // ~0.2 ms: covers the gap between draw calls in a frame

static uint64_t monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

// Spins until *seq == want or about SPIN_NS passes. Returns true on success.
static bool spin_until(_Atomic uint32_t *seq, uint32_t want) {
    uint64_t deadline = 0;
    for (unsigned i = 0;; ++i) {
        if (atomic_load(seq) == want) return true;
        if ((i & 63) == 63) {
            uint64_t now = monotonic_ns();
            if (!deadline) deadline = now + SPIN_NS;
            else if (now >= deadline) return false;
        }
#if defined(__aarch64__)
        __asm__ volatile("yield");
#endif
    }
}
static pthread_t worker;
static int worker_started;
static _Thread_local int on_worker;
static _Thread_local int submitter_tid;
static _Atomic int last_submitter_tid;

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
    uint32_t seen = 0;
    for (;;) {
        if (!spin_until(&submit_seq, seen + 1)) {
            pthread_mutex_lock(&work_lock);
            atomic_store(&worker_waiting, true);
            while (atomic_load(&submit_seq) != seen + 1)
                pthread_cond_wait(&work_ready, &work_lock);
            atomic_store(&worker_waiting, false);
            pthread_mutex_unlock(&work_lock);
        }
        seen++;
        work(work_arg);
        atomic_store(&done_seq, seen);
        if (atomic_load(&submitter_waiting)) {
            pthread_mutex_lock(&work_lock);
            pthread_cond_signal(&work_done);
            pthread_mutex_unlock(&work_lock);
        }
    }
    return NULL;
}

int gles_run(void (*task)(void *), void *arg) {
    if (on_worker) {
        task(arg);
        return 1;
    }
    if (!submitter_tid) submitter_tid = gettid();
    pthread_mutex_lock(&submit_lock);
    // Published by the seq_cst store below, so the task can read it.
    atomic_store_explicit(&last_submitter_tid, submitter_tid, memory_order_relaxed);
    if (!worker_started) {
        if (pthread_create(&worker, NULL, render_thread, NULL) != 0) {
            pthread_mutex_unlock(&submit_lock);
            return 0;
        }
        worker_started = 1;
    }
    // submit_lock serializes submitters, so only this thread advances submit_seq.
    const uint32_t seq = atomic_load(&submit_seq) + 1;
    work = task;
    work_arg = arg;
    atomic_store(&submit_seq, seq);  // seq_cst: publishes work/work_arg
    if (atomic_load(&worker_waiting)) {
        pthread_mutex_lock(&work_lock);
        pthread_cond_signal(&work_ready);
        pthread_mutex_unlock(&work_lock);
    }
    if (!spin_until(&done_seq, seq)) {
        pthread_mutex_lock(&work_lock);
        atomic_store(&submitter_waiting, true);
        while (atomic_load(&done_seq) != seq) pthread_cond_wait(&work_done, &work_lock);
        atomic_store(&submitter_waiting, false);
        pthread_mutex_unlock(&work_lock);
    }
    pthread_mutex_unlock(&submit_lock);
    return 1;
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
    (void)percent;
    atomic_store_explicit(&render_scale_pct, 100, memory_order_relaxed);
}

int gles_get_render_scale(void) {
    return atomic_load_explicit(&render_scale_pct, memory_order_relaxed);
}

static void apply_render_scale(uint32_t *width, uint32_t *height) {
    int pct = atomic_load_explicit(&render_scale_pct, memory_order_relaxed);
    uint32_t w = *width, h = *height;
    if (pct < 100 && w > 0 && h > 0) {
        w = (uint32_t)(((uint64_t)w * (uint64_t)pct + 50u) / 100u);
        h = (uint32_t)(((uint64_t)h * (uint64_t)pct + 50u) / 100u);
    }
    uint32_t max = w > h ? w : h;
    if (max > 4096) {
        w = (uint32_t)((uint64_t)w * 4096u / max);
        h = (uint32_t)((uint64_t)h * 4096u / max);
    }
    if (h < 600 && w * 600u <= 4096u * h) {
        w = (w * 600u + h / 2u) / h;
        h = 600;
    }
    *width = w & ~1u;
    *height = h & ~1u;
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
    apply_render_scale(&w, &h);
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

int gles_initialize(void) {
    if (context != EGL_NO_CONTEXT) return 1;
    EGLDisplay new_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLContext new_context = EGL_NO_CONTEXT;
    EGLSurface new_surface = EGL_NO_SURFACE;
    EGLConfig new_config;
    uint32_t width, height;
    gles_display_size(&width, &height);
    const EGLint config_attrs[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    const EGLint context_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    const EGLint surface_attrs[] = { EGL_WIDTH, width, EGL_HEIGHT, height, EGL_NONE };
    EGLint count;
    if (new_display == EGL_NO_DISPLAY || !eglInitialize(new_display, NULL, NULL) ||
        !eglBindAPI(EGL_OPENGL_ES_API) ||
        !eglChooseConfig(new_display, config_attrs, &new_config, 1, &count) || count == 0)
        goto fail;
    new_context = eglCreateContext(new_display, new_config, EGL_NO_CONTEXT, context_attrs);
    if (new_context == EGL_NO_CONTEXT) goto fail;
    new_surface = eglCreatePbufferSurface(new_display, new_config, surface_attrs);
    if (new_surface == EGL_NO_SURFACE ||
        !eglMakeCurrent(new_display, new_surface, new_surface, new_context)) goto fail;

    display = new_display;
    config = new_config;
    context = new_context;
    offscreen = new_surface;
    offscreen_width = (int)width;
    offscreen_height = (int)height;
    LOGI("GLES renderer: %s (%s)", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    return 1;

fail:
    LOGE("EGL could not initialize GLES3: %#x", eglGetError());
    if (new_display != EGL_NO_DISPLAY) {
        if (new_surface != EGL_NO_SURFACE) eglDestroySurface(new_display, new_surface);
        if (new_context != EGL_NO_CONTEXT) eglDestroyContext(new_display, new_context);
        eglTerminate(new_display);
    }
    return 0;
}

static void detach_surface(void) {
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
    if (next == window) return;
    if (next) ANativeWindow_acquire(next);
    detach_surface();
    if (window) ANativeWindow_release(window);
    window = next;
    atomic_store(&window_attached, next != NULL);
    gles_set_presented_frame((GlesFrame){0});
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
    }
    if (onscreen == EGL_NO_SURFACE) {
        if (window_requested) return 0;
        *width = offscreen_width;
        *height = offscreen_height;
        return 1;
    }
    if (interval != swap_interval && eglSwapInterval(display, interval))
        swap_interval = interval;
    return eglQuerySurface(display, onscreen, EGL_WIDTH, width) &&
           eglQuerySurface(display, onscreen, EGL_HEIGHT, height);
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
    dump_frame(frame, width, height);
    if (onscreen == EGL_NO_SURFACE) {
        glFlush();
        return 1;
    }
    if (eglSwapBuffers(display, onscreen)) return 1;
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
        onscreen = offscreen = EGL_NO_SURFACE;
        context = EGL_NO_CONTEXT;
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
