#ifndef RECOMP_GLES_PLATFORM_H
#define RECOMP_GLES_PLATFORM_H

#include <android/native_window.h>
#include <stdbool.h>
#include <stdint.h>

#include "gles_frame.h"

#include "gles_queue.h"

// All GL objects are created and used on a single host thread. Calls from
// different guest threads can therefore share textures, fences and framebuffers.
//
// gles_run runs a task there and waits for it; every command submitted
// before it runs first. The command functions below queue work without
// waiting (see gles_queue.h): begin reserves payload storage (NULL if the
// payload is too large), end publishes it. Nothing else may be submitted
// between the two calls. On the GL thread itself a command runs at once.
int gles_run(void (*task)(void *), void *arg);
void *gles_begin_command(size_t size);
void gles_end_command(GlesCommand fn);
bool gles_post(GlesCommand fn, const void *payload, size_t size);
// Waits until every command submitted so far has run.
void gles_finish(void);
bool gles_on_render_thread(void);
// Thread id of the most recent gles_run caller (0 before the first call).
int gles_last_submitter_tid(void);
int gles_initialize(void);
void gles_shutdown(void);
void gles_set_window(ANativeWindow *window);
void gles_display_size(uint32_t *width, uint32_t *height);
bool gles_mobile_display_size(uint32_t *width, uint32_t *height);
void gles_set_render_scale(int percent);
int  gles_get_render_scale(void);
void gles_latch_mobile_mode(void);
void gles_set_insets(GlesRect insets);
GlesRect gles_safe_rect(int width, int height);
// Returns true when the presented display mode changes.
bool gles_set_presented_frame(GlesFrame frame);
GlesFrame gles_presented_frame(void);
void gles_set_gamma(const uint16_t ramp[3][256]);
bool gles_get_gamma(uint16_t ramp[3][256]);
int gles_begin_present(int interval, int *width, int *height);
int gles_end_present(uint64_t frame, int width, int height);
uint32_t gles_surface_generation(void);

#endif
