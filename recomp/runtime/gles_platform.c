#include "gles_platform.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "recomp", __VA_ARGS__)
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "recomp", __VA_ARGS__)

static pthread_mutex_t submit_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t work_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t work_ready = PTHREAD_COND_INITIALIZER;
static pthread_cond_t work_done = PTHREAD_COND_INITIALIZER;
static void (*work)(void *);
static void *work_arg;
static pthread_t worker;
static int worker_started;
static _Thread_local int on_worker;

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

static void *render_thread(void *arg) {
    (void)arg;
    pthread_setname_np(pthread_self(), "br-gles");
    on_worker = 1;
    pthread_mutex_lock(&work_lock);
    for (;;) {
        while (!work) pthread_cond_wait(&work_ready, &work_lock);
        work(work_arg);
        work = NULL;
        pthread_cond_signal(&work_done);
    }
    return NULL;
}

int gles_run(void (*task)(void *), void *arg) {
    if (on_worker) {
        task(arg);
        return 1;
    }
    pthread_mutex_lock(&submit_lock);
    if (!worker_started) {
        if (pthread_create(&worker, NULL, render_thread, NULL) != 0) {
            pthread_mutex_unlock(&submit_lock);
            return 0;
        }
        worker_started = 1;
    }
    pthread_mutex_lock(&work_lock);
    work = task;
    work_arg = arg;
    pthread_cond_signal(&work_ready);
    while (work) pthread_cond_wait(&work_done, &work_lock);
    pthread_mutex_unlock(&work_lock);
    pthread_mutex_unlock(&submit_lock);
    return 1;
}

void gles_display_size(uint32_t *width, uint32_t *height) {
    uint64_t size = atomic_load_explicit(&screen_size, memory_order_relaxed);
    *width = size >> 32;
    *height = (uint32_t)size;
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
}

void gles_shutdown(void) {
    gles_run(release_egl, NULL);
}
