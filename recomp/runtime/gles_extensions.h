#ifndef RECOMP_GLES_EXTENSIONS_H
#define RECOMP_GLES_EXTENSIONS_H

#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#ifdef RECOMP_PACKAGED_GPU
#include "gles_provider.h"
#endif
#include <stdbool.h>

// Owned by the GL thread and reloaded for each newly created context.
typedef struct {
    PFNGLDRAWELEMENTSBASEVERTEXEXTPROC draw_elements_base_vertex;
    PFNGLCOPYIMAGESUBDATAEXTPROC copy_image;
    PFNGLINSERTEVENTMARKEREXTPROC insert_marker;
    PFNGLBUFFERSTORAGEEXTPROC buffer_storage;
    bool bgra8;
} GlesExtensions;

extern GlesExtensions gles_ext;
void gles_load_extensions(void);

#endif
