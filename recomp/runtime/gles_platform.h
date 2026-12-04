#ifndef RECOMP_GLES_PLATFORM_H
#define RECOMP_GLES_PLATFORM_H

#include <android/native_window.h>
#include <stdint.h>

// All GL objects are created and used on a single host thread. Calls from
// different guest threads can therefore share textures, fences and framebuffers.
int gles_run(void (*task)(void *), void *arg);
int gles_initialize(void);
void gles_shutdown(void);
void gles_set_window(ANativeWindow *window);
void gles_display_size(uint32_t *width, uint32_t *height);
int gles_begin_present(int interval, int *width, int *height);
int gles_end_present(uint64_t frame, int width, int height);

#endif
