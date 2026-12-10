#include <EGL/egl.h>
const char *gles_provider_cache_dir(void);
EGLint test_eglGetError(void);
#define eglGetError test_eglGetError
