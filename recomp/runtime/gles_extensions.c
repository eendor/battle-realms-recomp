#include "gles_extensions.h"
#include <EGL/egl.h>
#include <GLES3/gl32.h>
#include <string.h>

GlesExtensions gles_ext;

static bool has_extension(const char *extension) {
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; ++i) {
        const char *name = (const char *)glGetStringi(GL_EXTENSIONS, (GLuint)i);
        if (name && !strcmp(name, extension)) return true;
    }
    return false;
}

static __eglMustCastToProperFunctionPointerType extension_proc(const char *extension,
                                                              const char *entry) {
    return has_extension(extension) ? eglGetProcAddress(entry) : NULL;
}

// Older revisions of EXT_texture_format_BGRA8888 expose BGRA uploads but
// not necessarily BGRA8 immutable storage. Probe the actual 2D layout once,
// before the application has installed any GL bindings or pixel-store state.
static bool supports_bgra8(void) {
    if (!has_extension("GL_EXT_texture_format_BGRA8888")) return false;
    const GLubyte bgra[] = {23, 89, 167, 211};
    GLubyte rgba[4] = {0};
    GLuint texture = 0, fbo = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_BGRA8_EXT, 1, 1);
    if (glGetError() == GL_NO_ERROR) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_BGRA_EXT, GL_UNSIGNED_BYTE, bgra);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        if (fbo && glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    }
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &texture);
    return glGetError() == GL_NO_ERROR &&
           rgba[0] == bgra[2] && rgba[1] == bgra[1] && rgba[2] == bgra[0] && rgba[3] == bgra[3];
}

void gles_load_extensions(void) {
    GLint major = 0, minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    GlesExtensions caps = {0};
    if (major > 3 || (major == 3 && minor >= 2)) {
#ifdef RECOMP_PACKAGED_GPU
        caps.draw_elements_base_vertex = (PFNGLDRAWELEMENTSBASEVERTEXEXTPROC)
            gles_provider_proc("glDrawElementsBaseVertex");
        caps.copy_image = (PFNGLCOPYIMAGESUBDATAEXTPROC)gles_provider_proc("glCopyImageSubData");
#else
        caps.draw_elements_base_vertex = glDrawElementsBaseVertex;
        caps.copy_image = glCopyImageSubData;
#endif
    } else {
        caps.draw_elements_base_vertex = (PFNGLDRAWELEMENTSBASEVERTEXEXTPROC)
            extension_proc("GL_EXT_draw_elements_base_vertex", "glDrawElementsBaseVertexEXT");
        if (!caps.draw_elements_base_vertex)
            caps.draw_elements_base_vertex = (PFNGLDRAWELEMENTSBASEVERTEXEXTPROC)
                extension_proc("GL_OES_draw_elements_base_vertex", "glDrawElementsBaseVertexOES");
        caps.copy_image = (PFNGLCOPYIMAGESUBDATAEXTPROC)
            extension_proc("GL_EXT_copy_image", "glCopyImageSubDataEXT");
        if (!caps.copy_image)
            caps.copy_image = (PFNGLCOPYIMAGESUBDATAEXTPROC)
                extension_proc("GL_OES_copy_image", "glCopyImageSubDataOES");
    }
    caps.insert_marker = (PFNGLINSERTEVENTMARKEREXTPROC)
        extension_proc("GL_EXT_debug_marker", "glInsertEventMarkerEXT");
    caps.buffer_storage = (PFNGLBUFFERSTORAGEEXTPROC)
        extension_proc("GL_EXT_buffer_storage", "glBufferStorageEXT");
    caps.bgra8 = supports_bgra8();
    gles_ext = caps;
}
