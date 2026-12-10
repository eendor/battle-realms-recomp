#ifndef RECOMP_GLES_BLOB_CACHE_H
#define RECOMP_GLES_BLOB_CACHE_H

#include <EGL/egl.h>
#include <stdbool.h>

// Gives the packaged ANGLE a persistent shader and pipeline cache. Call once
// after eglInitialize and before the first context. `proc` resolves entry
// points from the same EGL library as the display.
bool gles_blob_cache_attach(EGLDisplay display, void *(*proc)(const char *));

#endif
