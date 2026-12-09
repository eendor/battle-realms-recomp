#ifndef RECOMP_GLES_PROVIDER_H
#define RECOMP_GLES_PROVIDER_H

#include <EGL/egl.h>
#include <GLES3/gl32.h>
#include <stdbool.h>

typedef enum { GPU_AUTO, GPU_SYSTEM, GPU_ANGLE, GPU_ZINK } GpuProvider;

#ifdef RECOMP_PACKAGED_GPU
// All entry points, including optional ones, must come from the same EGL
// implementation. Android's system GLES stubs cannot see a Mesa/ANGLE context.
typedef struct {
#define BR_EGL(fn) __typeof__(&fn) fn;
#define BR_GL(fn)  __typeof__(&fn) fn;
#include "gles_calls.inc"
#undef BR_GL
#undef BR_EGL
} GlesDispatch;

extern GlesDispatch br_gpu;
void gles_provider_configure(int preference, const char *libs, const char *cache);
unsigned gles_provider_order(GpuProvider order[3]);
bool gles_provider_open(GpuProvider provider);
EGLDisplay gles_provider_display(GpuProvider provider);
bool gles_provider_bind(GpuProvider provider);
void *gles_provider_proc(const char *name);
const char *gles_provider_name(GpuProvider provider);
void gles_provider_finish_trial(void);
void gles_provider_restore_env(void);
const char *gles_provider_cache_dir(void);
#ifndef RECOMP_DEFINE_DISPATCH
#include "gles_redirect.h"
#endif
#endif
#endif
