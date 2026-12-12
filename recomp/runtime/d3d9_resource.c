#include "d3d9_internal.h"
#include "gles_extensions.h"
#include "recomp_diag.h"
#include "recomp_profile.h"

#include <android/log.h>
#include <stdlib.h>

static ComClass surface_class, volume_class, texture_class, cube_class, volume_tex_class;
static ComClass vb_class, ib_class, swap_class, query_class;

typedef struct {
    uint32_t device, priority;
    D3dImage *image;
} D3dTexture;

typedef struct {
    uint32_t device, buffers[3];
    D3dPresent params;
} D3dSwapChain;

typedef struct {
    uint32_t device, type;
    bool issued;
} D3dQuery;

typedef struct {
    uint32_t device, size;
    uint32_t code[];
} D3dShader;

D3dLevel *d3d_subresource(D3dImage *image, unsigned face, unsigned level) {
    if (!image || face >= image->faces || level >= image->levels) return NULL;
    return &image->sub[face * image->levels + level];
}

static D3dImage *new_image(uint32_t type, uint32_t width, uint32_t height, uint32_t depth,
                           uint32_t levels, uint32_t usage, const D3dFormat *format, uint32_t pool) {
    uint32_t max_dim = width > height ? width : height;
    if (depth > max_dim) max_dim = depth;
    uint32_t max_levels = 1;
    for (; max_dim > 1; max_dim >>= 1) ++max_levels;
    if (!levels) levels = max_levels;
    if (levels > max_levels) return NULL;
    unsigned faces = type == 5 ? 6 : 1;
    D3dImage *image = calloc(1, sizeof(*image) + levels * faces * sizeof(D3dLevel));
    if (!image) return NULL;
    image->refs = 1;
    image->type = type;
    image->usage = usage;
    image->pool = pool;
    image->format = format;
    image->levels = levels;
    image->faces = faces;
    image->filter = 2;
    image->target = type == 4 ? GL_TEXTURE_3D : type == 5 ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
    for (unsigned face = 0; face < faces; ++face) {
        for (unsigned mip = 0; mip < levels; ++mip) {
            D3dLevel *sub = d3d_subresource(image, face, mip);
            sub->width = width >> mip ? width >> mip : 1;
            sub->height = height >> mip ? height >> mip : 1;
            sub->depth = depth >> mip ? depth >> mip : 1;
            unsigned block = format->block;
            sub->pitch = ((sub->width + block - 1) / block) * format->bytes;
            sub->slice_pitch = sub->pitch * ((sub->height + block - 1) / block);
        }
    }
    return image;
}

static void release_image(D3dImage *image) {
    if (--image->refs) return;
    for (unsigned i = 0; i < image->faces * image->levels; ++i) {
        free(image->sub[i].shadow);
        image->sub[i].shadow = NULL;
        if (image->sub[i].locked_ptr) guest_free(image->sub[i].locked_ptr);
        image->sub[i].locked_ptr = 0;
    }
    // Recorded commands may still name the image: the GL thread deletes its
    // texture and frees it after them.
    d3d_retire_image(image);
}

static void destroy_surface(void *impl, uint32_t object) {
    (void)object;
    D3dSurface *surface = impl;
    release_image(surface->image);
    d3d_retire_memory(surface);
}

static void destroy_texture(void *impl, uint32_t object) {
    D3dTexture *texture = impl;
    if (texture->image->owner == object) texture->image->owner = 0;
    release_image(texture->image);
    free(texture);
}

static uint32_t new_view(uint32_t device, D3dImage *image, unsigned face, unsigned level,
                         bool volume) {
    if (!d3d_subresource(image, face, level)) return 0;
    D3dSurface *view = calloc(1, sizeof(*view));
    if (!view) return 0;
    *view = (D3dSurface){ device, 0, 0, image, face, level };
    uint32_t object = com_new(volume ? &volume_class : &surface_class, view);
    if (!object) free(view);
    else {
        ++image->refs;
        view->self = object;
    }
    return object;
}

D3dSurface *d3d_surface(uint32_t object) {
    return com_impl(object, &surface_class);
}

D3dImage *d3d_texture(uint32_t object) {
    if (!object) return NULL;
    const ComClass *cls = NULL;
    D3dTexture *texture = com_impl_with_class(object, &cls);
    if (!texture || (cls != &texture_class && cls != &cube_class && cls != &volume_tex_class))
        return NULL;
    return texture->image;
}

uint32_t d3d_new_surface(uint32_t device, uint32_t width, uint32_t height, uint32_t usage,
                         uint32_t format_id, uint32_t pool) {
    const D3dFormat *format = d3d_format(format_id);
    if (!format || !width || !height || width > 4096 || height > 4096 || pool > 3 ||
        (usage & D3D_USAGE_DEPTH && !format->depth) ||
        (usage & D3D_USAGE_TARGET && (format->depth || format->block != 1))) return 0;
    D3dImage *image = new_image(1, width, height, 1, 1, usage, format, pool);
    if (!image) return 0;
    uint32_t object = new_view(device, image, 0, 0, false);
    release_image(image);
    return object;
}

uint32_t d3d_new_image(uint32_t device, uint32_t type, uint32_t width, uint32_t height,
                       uint32_t depth, uint32_t levels, uint32_t usage, uint32_t format_id,
                       uint32_t pool, uint32_t out) {
    if (!out) return D3D_INVALIDCALL;
    recomp_write32(out, 0);
    const D3dFormat *format = d3d_format(format_id);
    if (!format || !width || !height || !depth || width > 4096 || height > 4096 ||
        (type == 4 && (width > 256 || height > 256 || depth > 256)) || pool > 3 ||
        (usage & D3D_USAGE_DEPTH && !format->depth) ||
        (usage & D3D_USAGE_TARGET && (format->depth || format->block != 1 || type == 4)))
        return D3D_INVALIDCALL;
    D3dTexture *texture = calloc(1, sizeof(*texture));
    if (!texture) return E_OUTOFMEMORY;
    texture->device = device;
    texture->image = new_image(type, width, height, depth, levels, usage, format, pool);
    ComClass *cls = type == 4 ? &volume_tex_class : type == 5 ? &cube_class : &texture_class;
    uint32_t object = texture->image ? com_new(cls, texture) : 0;
    if (!object) {
        if (texture->image) release_image(texture->image);
        free(texture);
        return D3D_OUTOFVIDEOMEMORY;
    }
    texture->image->owner = object;
    recomp_write32(out, object);
    return S_OK;
}

static GLenum image_face(const D3dImage *image, unsigned face) {
    return image->target == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + face :
                                                  image->target;
}

bool d3d_realize_image(D3dImage *image) {
    if (image->name) return true;
    glGenTextures(1, &image->name);
    glBindTexture(image->target, image->name);
    const D3dLevel *base = &image->sub[0];
    // Keep 3D, cubemaps and render targets on their existing layouts.
    if (gles_ext.bgra8 && image->target == GL_TEXTURE_2D && !(image->usage & D3D_USAGE_TARGET) &&
        image->format->id == D3D_A8R8G8B8) {
        glTexStorage2D(GL_TEXTURE_2D, image->levels, GL_BGRA8_EXT, base->width, base->height);
        image->bgra_storage = glGetError() == GL_NO_ERROR;
        if (!image->bgra_storage) {
            glDeleteTextures(1, &image->name);
            glGenTextures(1, &image->name);
            glBindTexture(GL_TEXTURE_2D, image->name);
        }
    }
    if (image->target == GL_TEXTURE_3D)
        glTexStorage3D(image->target, image->levels, image->format->storage,
                       base->width, base->height, base->depth);
    else if (!image->bgra_storage)
        glTexStorage2D(image->target, image->levels, image->format->storage,
                       base->width, base->height);
    glTexParameteri(image->target, GL_TEXTURE_MAX_LEVEL, image->levels - 1);
    if (image->format->id == D3D_X8R8G8B8 || image->format->id == 20 || image->format->id == 33)
        glTexParameteri(image->target, GL_TEXTURE_SWIZZLE_A, GL_ONE);
    if (glGetError() == GL_NO_ERROR) return true;
    glDeleteTextures(1, &image->name);
    image->name = 0;
    image->bgra_storage = false;
    return false;
}

static uint8_t *g_tex_scratch;
static size_t g_tex_scratch_cap;

static uint8_t *tex_scratch_buf(size_t bytes) {
    if (bytes > g_tex_scratch_cap) {
        size_t next = bytes < 262144 ? 262144 : bytes;
        uint8_t *p = realloc(g_tex_scratch, next);
        if (!p) return NULL;
        g_tex_scratch = p;
        g_tex_scratch_cap = next;
    }
    return g_tex_scratch;
}

bool d3d_prepare_image(D3dImage *image) {
    if (!d3d_realize_image(image)) return false;
    glBindTexture(image->target, image->name);
    if (image->uploaded_lod != image->r_lod) {
        glTexParameteri(image->target, GL_TEXTURE_BASE_LEVEL, image->r_lod);
        image->uploaded_lod = image->r_lod;
    }
    return true;
}

// Uploads one level from data laid out like its shadow (D3D format, pitch).
void d3d_upload_level(D3dImage *image, unsigned face, unsigned level, const uint8_t *data) {
    if (!d3d_realize_image(image)) return;
    glBindTexture(image->target, image->name);
    const D3dLevel *sub = d3d_subresource(image, face, level);
    size_t slice = (size_t)sub->width * sub->height * 4;
    const uint8_t *pixels = data;
    GLenum layout = image->bgra_storage ? GL_BGRA_EXT : GL_RGBA;
    if (!image->bgra_storage && image->format->id != D3D_A8B8G8R8) {
        uint8_t *rgba = tex_scratch_buf(slice * sub->depth);
        if (!rgba) return;
        for (unsigned z = 0; z < sub->depth; ++z)
            d3d_decode(image->format, data + (size_t)sub->slice_pitch * z,
                       sub->width, sub->height, rgba + slice * z);
        pixels = rgba;
    }
    recomp_diag_note(DIAG_WORK_UPLOAD_BYTES, slice * sub->depth);
    if (image->target == GL_TEXTURE_3D)
        glTexSubImage3D(image->target, level, 0, 0, 0, sub->width, sub->height,
                        sub->depth, layout, GL_UNSIGNED_BYTE, pixels);
    else
        glTexSubImage2D(image_face(image, face), level, 0, 0, sub->width, sub->height,
                        layout, GL_UNSIGNED_BYTE, pixels);
}

// Synchronous tasks only: the guest thread is waiting, so its shadows are
// stable. Recorded commands carry copies instead (d3d_flush_image).
bool d3d_upload_image(D3dImage *image) {
    if (!d3d_prepare_image(image)) return false;
    if (image->any_dirty) {
        for (unsigned face = 0; face < image->faces; ++face) {
            for (unsigned level = 0; level < image->levels; ++level) {
                D3dLevel *sub = d3d_subresource(image, face, level);
                if (!sub->dirty || !sub->shadow || image->format->depth) continue;
                d3d_upload_level(image, face, level, sub->shadow);
                sub->dirty = false;
            }
        }
        image->any_dirty = false;
        glBindTexture(image->target, image->name);
    }
    return true;
}

void d3d_invalidate_gl_cache(D3dDevice *dev) {
    d3d_gl_forget_buffer(0);
    if (!dev) return;
    dev->gl_cache_valid = false;
    dev->gl_fbo_bound = false;
    dev->gl_read_fb_bound = false;
    dev->gl_program = 0;
    dev->gl_raster_valid = false;
    dev->gl_key_program = NULL;
    ++dev->gl_state_serial;
    memset(dev->gl_tex, 0, sizeof(dev->gl_tex));
}

// GL thread. Pending CPU writes to the target were sent before the command.
bool d3d_bind_draw_fbo(D3dDevice *dev, D3dSurface *color, D3dSurface *depth) {
    if (color && !color->image->name) {
        if (!d3d_realize_image(color->image)) return false;
        dev->gl_tex[0] = 0;
    }
    if (depth && !depth->image->name) {
        if (!d3d_realize_image(depth->image)) return false;
        dev->gl_tex[0] = 0;
    }
    GLuint c_tex = color ? color->image->name : 0;
    unsigned c_face = color ? color->face : 0;
    unsigned c_lvl = color ? color->level : 0;
    GLuint d_tex = depth ? depth->image->name : 0;
    unsigned d_lvl = depth ? depth->level : 0;
    bool stencil = depth && depth->image->format->stencil;
    if (dev->gl_fbo_bound &&
        dev->gl_fbo_color_tex == c_tex &&
        dev->gl_fbo_color_face == c_face &&
        dev->gl_fbo_color_level == c_lvl &&
        dev->gl_fbo_depth_tex == d_tex &&
        dev->gl_fbo_depth_level == d_lvl &&
        dev->gl_fbo_stencil == stencil) {
        return true;
    }
    if (!d3d_attach(GL_FRAMEBUFFER, dev->framebuffer, color, depth, false)) {
        dev->gl_fbo_bound = false;
        return false;
    }
    dev->gl_fbo_bound = true;
    dev->gl_fbo_color_tex = c_tex;
    dev->gl_fbo_color_face = c_face;
    dev->gl_fbo_color_level = c_lvl;
    dev->gl_fbo_depth_tex = d_tex;
    dev->gl_fbo_depth_level = d_lvl;
    dev->gl_fbo_stencil = stencil;
    // d3d_attach bound color->image on unit 0; clear unit 0 tex cache.
    dev->gl_tex[0] = 0;
    return true;
}

bool d3d_attach(GLenum binding, GLuint fb, D3dSurface *color, D3dSurface *depth, bool from_shadow) {
    glBindFramebuffer(binding, fb);
    if (color && !(from_shadow ? d3d_upload_image(color->image) : d3d_prepare_image(color->image)))
        return false;
    if (depth && !d3d_realize_image(depth->image)) return false;
    glFramebufferTexture2D(binding, GL_COLOR_ATTACHMENT0,
                           color ? image_face(color->image, color->face) : GL_TEXTURE_2D,
                           color ? color->image->name : 0, color ? color->level : 0);
    glFramebufferTexture2D(binding, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                           depth ? depth->image->name : 0, depth ? depth->level : 0);
    bool stencil = depth && depth->image->format->stencil;
    glFramebufferTexture2D(binding, GL_STENCIL_ATTACHMENT, GL_TEXTURE_2D,
                           stencil ? depth->image->name : 0, stencil ? depth->level : 0);
    return glCheckFramebufferStatus(binding) == GL_FRAMEBUFFER_COMPLETE;
}

void d3d_surface_changed(D3dSurface *surface) {
    D3dLevel *sub = d3d_subresource(surface->image, surface->face, surface->level);
    sub->gpu_written = true;
    sub->dirty = false;
}

uint32_t d3d_rect(uint32_t address, const D3dLevel *level, D3dRect *rect) {
    *rect = (D3dRect){ 0, 0, level->width, level->height };
    if (address) memcpy(rect, guest_ptr(address), sizeof(*rect));
    if (rect->left < 0 || rect->top < 0 || rect->right <= rect->left ||
        rect->bottom <= rect->top || (uint32_t)rect->right > level->width ||
        (uint32_t)rect->bottom > level->height) return D3D_INVALIDCALL;
    return S_OK;
}

static bool make_shadow(D3dLevel *sub) {
    if (!sub->shadow) sub->shadow = calloc(sub->depth, sub->slice_pitch);
    return sub->shadow != NULL;
}

static bool read_shadow(D3dSurface *view) {
    D3dLevel *sub = d3d_subresource(view->image, view->face, view->level);
    if (!make_shadow(sub)) return false;
    if (!sub->gpu_written) return true;
    if (view->image->format->block != 1 || view->image->format->depth) return false;
    recomp_diag_note(DIAG_WORK_READBACK, 1);
    uint8_t *pixels = malloc((size_t)sub->width * sub->height * 4);
    if (!pixels) return false;
    GLuint fbo;
    glGenFramebuffers(1, &fbo);
    bool ok = d3d_attach(GL_READ_FRAMEBUFFER, fbo, view, NULL, true);
    if (ok) {
        glReadPixels(0, 0, sub->width, sub->height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        ok = glGetError() == GL_NO_ERROR;
    }
    if (ok) {
        d3d_encode(view->image->format, pixels, sub->width, sub->height, sub->shadow);
        sub->gpu_written = false;
    }
    glDeleteFramebuffers(1, &fbo);
    free(pixels);
    return ok;
}

typedef struct {
    D3dSurface *view;
    bool result;
} ReadShadow;

static void read_shadow_task(void *arg) {
    ReadShadow *readback = arg;
    readback->result = read_shadow(readback->view);
}

static bool block_rect(const D3dRect *rect, const D3dLevel *sub, unsigned block) {
    return rect->left % block == 0 && rect->top % block == 0 &&
           (rect->right % block == 0 || (unsigned)rect->right == sub->width) &&
           (rect->bottom % block == 0 || (unsigned)rect->bottom == sub->height);
}

static uint32_t lock_oom(const D3dLevel *sub, const char *allocation, uint64_t bytes) {
    // All lock_image callers hold d3d_lock. Avoid flooding logcat on retries.
    static unsigned reports;
    if (reports < 8) {
        ++reports;
        recomp_android_log(ANDROID_LOG_WARN, "recomp", "D3D image lock %ux%ux%u: %s, %llu bytes",
                           sub->width, sub->height, sub->depth, allocation, (unsigned long long)bytes);
    }
    return E_OUTOFMEMORY;
}

static uint32_t lock_image(D3dSurface *view, uint32_t rect_arg, uint32_t box_arg,
                            uint32_t out, uint32_t flags) {
    if (!out) return D3D_INVALIDCALL;
    D3dImage *image = view->image;
    D3dLevel *sub = d3d_subresource(image, view->face, view->level);
    if (sub->locked_ptr || image->format->depth) return D3D_INVALIDCALL;
    D3dRect rect;
    uint32_t front = 0, back = sub->depth;
    uint32_t hr = d3d_rect(rect_arg ? rect_arg : box_arg, sub, &rect);
    if (box_arg) {
        front = recomp_read32(box_arg + 16);
        back = recomp_read32(box_arg + 20);
    }
    unsigned block = image->format->block;
    if (hr || front >= back || back > sub->depth || !block_rect(&rect, sub, block))
        return D3D_INVALIDCALL;
    bool discard_all = (flags & D3D_LOCK_DISCARD) && !rect_arg && !box_arg;
    if (sub->gpu_written && !discard_all) {
        ReadShadow readback = { view, false };
        if (!gles_run(read_shadow_task, &readback) || !readback.result)
            return D3D_INVALIDCALL;
    } else if (!make_shadow(sub)) {
        return lock_oom(sub, "host shadow allocation failed", (uint64_t)sub->slice_pitch * sub->depth);
    }

    unsigned bytes = ((rect.right - rect.left + block - 1) / block) * image->format->bytes;
    unsigned rows = (rect.bottom - rect.top + block - 1) / block;
    unsigned slices = back - front;
    uint64_t total = (uint64_t)bytes * rows * slices;
    if (total > UINT32_MAX) return lock_oom(sub, "guest staging request too large", total);
    uint32_t memory = guest_alloc_zeroed((uint32_t)total);
    if (!memory) return lock_oom(sub, "guest staging allocation failed", total);
    sub->locked_ptr = memory;
    sub->lock_flags = flags;
    sub->lock_x = (rect.left / block) * image->format->bytes;
    sub->lock_y = rect.top / block;
    sub->lock_z = front;
    sub->lock_bytes = bytes;
    sub->lock_rows = rows;
    sub->lock_slices = slices;
    if (!discard_all) {
        uint8_t *dest = guest_ptr(memory);
        for (unsigned z = 0; z < slices; ++z) {
            const uint8_t *src = sub->shadow + (size_t)(z + front) * sub->slice_pitch +
                                 (size_t)sub->lock_y * sub->pitch + sub->lock_x;
            for (unsigned row = 0; row < rows; ++row, dest += bytes, src += sub->pitch)
                memcpy(dest, src, bytes);
        }
    }
    recomp_write32(out, bytes);
    if (image->type == 4) {
        recomp_write32(out + 4, bytes * rows);
        recomp_write32(out + 8, memory);
    } else recomp_write32(out + 4, memory);
    return S_OK;
}

static uint32_t unlock_image(D3dImage *image, unsigned face, unsigned level) {
    D3dLevel *sub = d3d_subresource(image, face, level);
    if (!sub || !sub->locked_ptr) return D3D_INVALIDCALL;
    if (!(sub->lock_flags & D3D_LOCK_READONLY)) {
        const uint8_t *src = guest_ptr(sub->locked_ptr);
        for (unsigned z = 0; z < sub->lock_slices; ++z) {
            uint8_t *dest = sub->shadow + (size_t)(z + sub->lock_z) * sub->slice_pitch +
                            (size_t)sub->lock_y * sub->pitch + sub->lock_x;
            for (unsigned row = 0; row < sub->lock_rows; ++row) {
                memcpy(dest, src, sub->lock_bytes);
                src += sub->lock_bytes;
                dest += sub->pitch;
            }
        }
        sub->dirty = true;
        sub->gpu_written = false;
        image->any_dirty = true;
    }
    guest_free(sub->locked_ptr);
    sub->locked_ptr = 0;
    return S_OK;
}

static bool copy_args_valid(const D3dSurface *src, const D3dRect *src_rect,
                            const D3dSurface *dst, const D3dRect *dst_rect) {
    D3dLevel *s = d3d_subresource(src->image, src->face, src->level);
    D3dLevel *d = d3d_subresource(dst->image, dst->face, dst->level);
    const D3dFormat *format = src->image->format;
    return s != d && !s->locked_ptr && !d->locked_ptr && !format->depth &&
           !dst->image->format->depth && block_rect(src_rect, s, format->block) &&
           block_rect(dst_rect, d, dst->image->format->block);
}

static bool same_extent(const D3dRect *a, const D3dRect *b) {
    return a->right - a->left == b->right - b->left && a->bottom - a->top == b->bottom - b->top;
}

// Copies texels between shadows. Both shadows exist and are current.
static void copy_shadow_rect(D3dSurface *src, const D3dRect *src_rect,
                             D3dSurface *dst, const D3dRect *dst_rect) {
    D3dLevel *s = d3d_subresource(src->image, src->face, src->level);
    D3dLevel *d = d3d_subresource(dst->image, dst->face, dst->level);
    const D3dFormat *format = src->image->format;
    unsigned width = src_rect->right - src_rect->left, height = src_rect->bottom - src_rect->top;
    unsigned block = format->block;
    unsigned rows = (height + block - 1) / block;
    unsigned bytes = ((width + block - 1) / block) * format->bytes;
    const uint8_t *p = s->shadow + s->pitch * (src_rect->top / block) +
                       (src_rect->left / block) * format->bytes;
    uint8_t *q = d->shadow + d->pitch * (dst_rect->top / block) +
                 (dst_rect->left / block) * format->bytes;
    if (s->pitch == bytes && d->pitch == bytes)
        memcpy(q, p, (size_t)rows * bytes);
    else
        for (unsigned i = 0; i < rows; ++i, p += s->pitch, q += d->pitch)
            memcpy(q, p, bytes);
    d->gpu_written = false;
    d->dirty = true;
    dst->image->any_dirty = true;
}

// Guest thread. A same-size, same-format copy whose source was written by
// the CPU only touches shadows, which the guest owns; the destination is
// uploaded with its next use like any locked texture. Returns false when the
// copy reads GPU data and must run through d3d_copy_surface on the GL thread.
bool d3d_try_copy_shadow(D3dSurface *src, const D3dRect *src_rect,
                         D3dSurface *dst, const D3dRect *dst_rect, uint32_t *hr) {
    if (!copy_args_valid(src, src_rect, dst, dst_rect)) {
        *hr = D3D_INVALIDCALL;
        return true;
    }
    D3dLevel *s = d3d_subresource(src->image, src->face, src->level);
    D3dLevel *d = d3d_subresource(dst->image, dst->face, dst->level);
    bool full_dst = !dst_rect->left && !dst_rect->top &&
                    (unsigned)(dst_rect->right - dst_rect->left) == d->width &&
                    (unsigned)(dst_rect->bottom - dst_rect->top) == d->height;
    if (!same_extent(src_rect, dst_rect) || src->image->format != dst->image->format ||
        s->gpu_written || (d->gpu_written && !full_dst))
        return false;
    if (!make_shadow(s) || !make_shadow(d)) {
        *hr = E_OUTOFMEMORY;
        return true;
    }
    copy_shadow_rect(src, src_rect, dst, dst_rect);
    *hr = S_OK;
    return true;
}

uint32_t d3d_copy_surface(D3dSurface *src, const D3dRect *src_rect,
                          D3dSurface *dst, const D3dRect *dst_rect, bool linear, bool readback) {
    D3dLevel *s = d3d_subresource(src->image, src->face, src->level);
    D3dLevel *d = d3d_subresource(dst->image, dst->face, dst->level);
    const D3dFormat *format = src->image->format;
    if (!copy_args_valid(src, src_rect, dst, dst_rect)) return D3D_INVALIDCALL;
    unsigned width = src_rect->right - src_rect->left, height = src_rect->bottom - src_rect->top;
    bool same = same_extent(src_rect, dst_rect);
    if (same && format == dst->image->format && !s->gpu_written) {
        if (!make_shadow(s) || !make_shadow(d)) return E_OUTOFMEMORY;
        bool full_dst = !dst_rect->left && !dst_rect->top && width == d->width && height == d->height;
        if (d->gpu_written && !full_dst && !read_shadow(dst)) return D3D_INVALIDCALL;
        copy_shadow_rect(src, src_rect, dst, dst_rect);
        return S_OK;
    }
    if (dst->image->format->block != 1) return D3D_INVALIDCALL;
    if (gles_ext.copy_image && s->gpu_written && same && format == dst->image->format &&
        src->image->target != GL_TEXTURE_3D && dst->image->target != GL_TEXTURE_3D &&
        d3d_upload_image(dst->image) && src->image->bgra_storage == dst->image->bgra_storage) {
        // Copy texels as-is. Scaling and format conversion still go through the blitter.
        gles_ext.copy_image(src->image->name, src->image->target, src->level,
                            src_rect->left, src_rect->top, src->face,
                            dst->image->name, dst->image->target, dst->level,
                            dst_rect->left, dst_rect->top, dst->face, width, height, 1);
        if (glGetError() == GL_NO_ERROR) {
            d3d_surface_changed(dst);
            return !readback || read_shadow(dst) ? S_OK : D3D_INVALIDCALL;
        }
    }
    GLuint fb[2];
    glGenFramebuffers(2, fb);
    bool ok = d3d_attach(GL_READ_FRAMEBUFFER, fb[0], src, NULL, true) &&
              d3d_attach(GL_DRAW_FRAMEBUFFER, fb[1], dst, NULL, true);
    if (ok) {
        glDisable(GL_SCISSOR_TEST);
        glBlitFramebuffer(src_rect->left, src_rect->top, src_rect->right, src_rect->bottom,
                          dst_rect->left, dst_rect->top, dst_rect->right, dst_rect->bottom,
                          GL_COLOR_BUFFER_BIT, linear ? GL_LINEAR : GL_NEAREST);
        ok = glGetError() == GL_NO_ERROR;
        if (ok) d3d_surface_changed(dst);
    }
    glDeleteFramebuffers(2, fb);
    if (ok && readback) ok = read_shadow(dst);
    return ok ? S_OK : D3D_INVALIDCALL;
}

uint32_t d3d_update_texture(D3dImage *src, D3dImage *dst) {
    if (!src || !dst || src == dst || src->type != dst->type || src->format != dst->format ||
        src->format->depth || src->levels < dst->levels) return D3D_INVALIDCALL;
    unsigned offset = 0;
    while (offset < src->levels && (src->sub[offset].width != dst->sub[0].width ||
           src->sub[offset].height != dst->sub[0].height || src->sub[offset].depth != dst->sub[0].depth))
        ++offset;
    unsigned copy_levels = dst->usage & D3D_USAGE_AUTOGEN ? 1 : dst->levels;
    if (copy_levels > src->levels - offset) return D3D_INVALIDCALL;
    for (unsigned f = 0; f < dst->faces; ++f)
        for (unsigned i = 0; i < copy_levels; ++i) {
            D3dLevel *from = d3d_subresource(src, f, i + offset);
            D3dLevel *to = d3d_subresource(dst, f, i);
            if (from->locked_ptr || to->locked_ptr || from->gpu_written) return D3D_INVALIDCALL;
            if (!make_shadow(to)) return E_OUTOFMEMORY;
        }
    for (unsigned f = 0; f < dst->faces; ++f)
        for (unsigned i = 0; i < copy_levels; ++i) {
            D3dLevel *from = d3d_subresource(src, f, i + offset);
            D3dLevel *to = d3d_subresource(dst, f, i);
            size_t size = (size_t)to->slice_pitch * to->depth;
            if (from->shadow) memcpy(to->shadow, from->shadow, size);
            else memset(to->shadow, 0, size);
            to->dirty = true;
            to->gpu_written = false;
            dst->any_dirty = true;
        }
    // The caller regenerates AUTOGEN mipmaps through the command stream.
    return S_OK;
}

uint32_t d3d_fill_surface(D3dSurface *dst, const D3dRect *rect, uint32_t color) {
    if (dst->image->format->block != 1 || dst->image->format->depth) return D3D_INVALIDCALL;
    GLuint fb;
    glGenFramebuffers(1, &fb);
    bool ok = d3d_attach(GL_DRAW_FRAMEBUFFER, fb, dst, NULL, true);
    if (ok) {
        float rgba[4];
        d3d_argb(color, rgba);
        if (dst->image->format->id == D3D_X8R8G8B8) rgba[3] = 1.0f;
        glEnable(GL_SCISSOR_TEST);
        glScissor(rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearBufferfv(GL_COLOR, 0, rgba);
        d3d_surface_changed(dst);
    }
    glDeleteFramebuffers(1, &fb);
    return ok ? S_OK : D3D_INVALIDCALL;
}

static uint32_t image_desc(D3dImage *image, unsigned face, unsigned level,
                            uint32_t out, bool volume) {
    D3dLevel *sub = d3d_subresource(image, face, level);
    if (!sub || !out) return D3D_INVALIDCALL;
    uint32_t words[] = { image->format->id, 1, image->usage, image->pool,
                         0, 0, sub->width, sub->height };
    if (volume) {
        words[1] = 2;
        words[4] = sub->width;
        words[5] = sub->height;
        words[6] = sub->depth;
    }
    memcpy(guest_ptr(out), words, volume ? 28 : 32);
    return S_OK;
}

static uint32_t container(D3dSurface *view, uint32_t iid, uint32_t out) {
    if (!out) return E_POINTER;
    recomp_write32(out, 0);
    const ComClass *cls = com_class_of(view->image->owner);
    if (!cls) return E_NOINTERFACE;
    static const ComGuid unknown = {0, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
    if (com_guid_equals(iid, &unknown)) return d3d_write_ref(out, view->image->owner);
    for (unsigned i = 0; cls->iids && cls->iids[i]; ++i)
        if (com_guid_equals(iid, cls->iids[i])) return d3d_write_ref(out, view->image->owner);
    return E_NOINTERFACE;
}

D3D_UNSUPPORTED(Resource, SetPrivateData, 5)
D3D_UNSUPPORTED(Resource, GetPrivateData, 4)
D3D_UNSUPPORTED(Resource, FreePrivateData, 2)

D3D_METHOD(Surface, GetDevice) {
    return_stdcall(cpu, d3d_write_ref(ARG32(1), d3d_surface(ARG32(0))->device), 2);
}
D3D_METHOD(Surface, SetPriority) {
    D3dSurface *s = d3d_surface(ARG32(0));
    uint32_t old = s->priority;
    s->priority = ARG32(1);
    return_stdcall(cpu, old, 2);
}
D3D_METHOD(Surface, GetPriority) {
    return_stdcall(cpu, d3d_surface(ARG32(0))->priority, 1);
}
D3D_METHOD(Surface, PreLoad) { return_stdcall_void(cpu, 1); }
D3D_METHOD(Surface, GetType) { return_stdcall(cpu, 1, 1); }
D3D_METHOD(Surface, GetContainer) {
    return_stdcall(cpu, container(d3d_surface(ARG32(0)), ARG32(1), ARG32(2)), 3);
}
D3D_METHOD(Surface, GetDesc) {
    D3dSurface *s = d3d_surface(ARG32(0));
    return_stdcall(cpu, image_desc(s->image, s->face, s->level, ARG32(1), false), 2);
}
D3D_METHOD(Surface, LockRect) {
    return_stdcall(cpu, lock_image(d3d_surface(ARG32(0)), ARG32(2), 0, ARG32(1), ARG32(3)), 4);
}
D3D_METHOD(Surface, UnlockRect) {
    D3dSurface *s = d3d_surface(ARG32(0));
    return_stdcall(cpu, unlock_image(s->image, s->face, s->level), 1);
}
D3D_UNSUPPORTED(Surface, GetDC, 2)
D3D_UNSUPPORTED(Surface, ReleaseDC, 2)

D3D_METHOD(Volume, GetDevice) {
    D3dSurface *s = com_impl(ARG32(0), &volume_class);
    return_stdcall(cpu, d3d_write_ref(ARG32(1), s->device), 2);
}
D3D_METHOD(Volume, GetContainer) {
    return_stdcall(cpu, container(com_impl(ARG32(0), &volume_class), ARG32(1), ARG32(2)), 3);
}
D3D_METHOD(Volume, GetDesc) {
    D3dSurface *s = com_impl(ARG32(0), &volume_class);
    return_stdcall(cpu, image_desc(s->image, 0, s->level, ARG32(1), true), 2);
}
D3D_METHOD(Volume, LockBox) {
    return_stdcall(cpu, lock_image(com_impl(ARG32(0), &volume_class), 0, ARG32(2),
                                   ARG32(1), ARG32(3)), 4);
}
D3D_METHOD(Volume, UnlockBox) {
    D3dSurface *s = com_impl(ARG32(0), &volume_class);
    return_stdcall(cpu, unlock_image(s->image, 0, s->level), 1);
}

D3D_METHOD(Texture, GetDevice) {
    D3dTexture *t = com_impl(ARG32(0), NULL);
    return_stdcall(cpu, d3d_write_ref(ARG32(1), t->device), 2);
}
D3D_METHOD(Texture, SetPriority) {
    D3dTexture *t = com_impl(ARG32(0), NULL);
    uint32_t old = t->priority;
    t->priority = ARG32(1);
    return_stdcall(cpu, old, 2);
}
D3D_METHOD(Texture, GetPriority) {
    D3dTexture *t = com_impl(ARG32(0), NULL);
    return_stdcall(cpu, t->priority, 1);
}
D3D_METHOD(Texture, PreLoad) {
    d3d_flush_image(d3d_texture(ARG32(0)));
    return_stdcall_void(cpu, 1);
}
D3D_METHOD(Texture, GetType) { return_stdcall(cpu, d3d_texture(ARG32(0))->type, 1); }
D3D_METHOD(Texture, SetLOD) {
    D3dImage *image = d3d_texture(ARG32(0));
    uint32_t old = image->lod, lod = ARG32(1);
    if (image->pool == 1) image->lod = lod < image->levels ? lod : image->levels - 1;
    if (image->lod != old) d3d_record_lod(image);
    return_stdcall(cpu, old, 2);
}
D3D_METHOD(Texture, GetLOD) { return_stdcall(cpu, d3d_texture(ARG32(0))->lod, 1); }
D3D_METHOD(Texture, GetLevelCount) {
    D3dImage *t = d3d_texture(ARG32(0));
    return_stdcall(cpu, t->usage & D3D_USAGE_AUTOGEN ? 1 : t->levels, 1);
}
D3D_METHOD(Texture, SetAutoGenFilterType) {
    uint32_t filter = ARG32(1);
    D3dImage *t = d3d_texture(ARG32(0));
    if ((t->usage & D3D_USAGE_AUTOGEN) && (filter == 1 || filter == 2)) {
        t->filter = filter;
        return_stdcall(cpu, S_OK, 2);
    } else return_stdcall(cpu, D3D_INVALIDCALL, 2);
}
D3D_METHOD(Texture, GetAutoGenFilterType) {
    return_stdcall(cpu, d3d_texture(ARG32(0))->filter, 1);
}
D3D_METHOD(Texture, GenerateMipSubLevels) {
    D3dImage *t = d3d_texture(ARG32(0));
    if (t->usage & D3D_USAGE_AUTOGEN) d3d_record_mipmaps(t);
    return_stdcall_void(cpu, 1);
}
D3D_METHOD(Texture, GetLevelDesc) {
    D3dImage *t = d3d_texture(ARG32(0));
    return_stdcall(cpu, image_desc(t, 0, ARG32(1), ARG32(2), t->type == 4), 3);
}

static uint32_t get_view(D3dTexture *t, unsigned face, unsigned level, uint32_t out) {
    if (!out || !d3d_subresource(t->image, face, level)) return D3D_INVALIDCALL;
    uint32_t object = new_view(t->device, t->image, face, level, t->image->type == 4);
    recomp_write32(out, object);
    return object ? S_OK : E_OUTOFMEMORY;
}

D3D_METHOD(Texture, GetSurfaceLevel) {
    return_stdcall(cpu, get_view(com_impl(ARG32(0), NULL), 0, ARG32(1), ARG32(2)), 3);
}
D3D_METHOD(Cube, GetCubeMapSurface) {
    return_stdcall(cpu, get_view(com_impl(ARG32(0), NULL), ARG32(1), ARG32(2), ARG32(3)), 4);
}

static uint32_t lock_texture(D3dTexture *t, unsigned face, unsigned level, uint32_t out,
                              uint32_t region, uint32_t flags) {
    if (!d3d_subresource(t->image, face, level)) return D3D_INVALIDCALL;
    D3dSurface view = { t->device, 0, 0, t->image, face, level };
    return lock_image(&view, t->image->type == 4 ? 0 : region,
                      t->image->type == 4 ? region : 0, out, flags);
}

D3D_METHOD(Texture, LockRect) {
    return_stdcall(cpu, lock_texture(com_impl(ARG32(0), NULL), 0, ARG32(1), ARG32(2),
                                     ARG32(3), ARG32(4)), 5);
}
D3D_METHOD(Cube, LockRect) {
    return_stdcall(cpu, lock_texture(com_impl(ARG32(0), NULL), ARG32(1), ARG32(2), ARG32(3),
                                     ARG32(4), ARG32(5)), 6);
}
D3D_METHOD(Texture, UnlockRect) {
    return_stdcall(cpu, unlock_image(d3d_texture(ARG32(0)), 0, ARG32(1)), 2);
}
D3D_METHOD(Cube, UnlockRect) {
    return_stdcall(cpu, unlock_image(d3d_texture(ARG32(0)), ARG32(1), ARG32(2)), 3);
}
D3D_METHOD(Texture, AddDirtyRect) { return_stdcall(cpu, S_OK, 2); }
D3D_METHOD(Cube, AddDirtyRect) {
    return_stdcall(cpu, ARG32(1) < 6 ? S_OK : D3D_INVALIDCALL, 3);
}

static void destroy_buffer(void *impl, uint32_t object) {
    (void)object;
    D3dBuffer *buffer = impl;
    guest_free(buffer->data);
    buffer->data = 0;
    d3d_retire_buffer(buffer);
}

D3dBuffer *d3d_buffer(uint32_t object, bool index) {
    return com_impl(object, index ? &ib_class : &vb_class);
}

uint32_t d3d_new_buffer(uint32_t device, bool index, uint32_t length, uint32_t usage,
                        uint32_t format, uint32_t pool, uint32_t out) {
    if (!out) return D3D_INVALIDCALL;
    recomp_write32(out, 0);
    if (!length || pool > 3 || (index && format != 101 && format != 102))
        return D3D_INVALIDCALL;
    D3dBuffer *buffer = calloc(1, sizeof(*buffer));
    if (!buffer) return E_OUTOFMEMORY;
    buffer->device = device;
    buffer->length = length;
    buffer->type = index ? 7 : 6;
    buffer->format = index ? format : 100;
    buffer->fvf = index ? 0 : format;
    buffer->usage = usage;
    buffer->pool = pool;
    buffer->data = guest_alloc_zeroed(length);
    uint32_t object = buffer->data ? com_new(index ? &ib_class : &vb_class, buffer) : 0;
    if (!object) {
        if (buffer->data) guest_free(buffer->data);
        free(buffer);
        return D3D_OUTOFVIDEOMEMORY;
    }
    recomp_write32(out, object);
    return S_OK;
}

static GLuint g_bound_vbo, g_bound_ibo;

void d3d_gl_bind_buffer(GLenum target, GLuint name) {
    GLuint *slot = (target == GL_ELEMENT_ARRAY_BUFFER) ? &g_bound_ibo : &g_bound_vbo;
    if (*slot == name) return;
    glBindBuffer(target, name);
    *slot = name;
}

void d3d_gl_forget_buffer(GLuint name) {
    if (!name || g_bound_vbo == name) g_bound_vbo = 0;
    if (!name || g_bound_ibo == name) g_bound_ibo = 0;
}

// GL thread. Dirty ranges arrive as upload commands (d3d9_stream.c).
void d3d_upload_buffer(D3dBuffer *buffer, bool discard, uint32_t offset, uint32_t size,
                       const void *data) {
    GLenum target = buffer->type == 7 ? GL_ELEMENT_ARRAY_BUFFER : GL_ARRAY_BUFFER;
    bool initial = !buffer->name;
    bool dynamic = (buffer->usage & D3D_USAGE_DYNAMIC) != 0;
    if (initial) glGenBuffers(1, &buffer->name);
    d3d_gl_bind_buffer(target, buffer->name);
    if (initial || discard) {
        glBufferData(target, buffer->length, NULL, dynamic ? GL_STREAM_DRAW : GL_STATIC_DRAW);
        if (initial && glGetError() != GL_NO_ERROR) {
            d3d_gl_forget_buffer(buffer->name);
            glDeleteBuffers(1, &buffer->name);
            buffer->name = 0;
            return;
        }
    }
    if (size) glBufferSubData(target, offset, size, data);
}

bool d3d_bind_buffer(D3dBuffer *buffer) {
    if (!buffer) return false;
    if (!buffer->name) {
        d3d_upload_buffer(buffer, false, 0, 0, NULL);
        return buffer->name != 0;
    }
    d3d_gl_bind_buffer(buffer->type == 7 ? GL_ELEMENT_ARRAY_BUFFER : GL_ARRAY_BUFFER, buffer->name);
    return true;
}

D3D_METHOD(Buffer, GetDevice) {
    D3dBuffer *b = com_impl(ARG32(0), NULL);
    return_stdcall(cpu, d3d_write_ref(ARG32(1), b->device), 2);
}
D3D_METHOD(Buffer, SetPriority) {
    D3dBuffer *b = com_impl(ARG32(0), NULL);
    uint32_t old = b->priority;
    b->priority = ARG32(1);
    return_stdcall(cpu, old, 2);
}
D3D_METHOD(Buffer, GetPriority) {
    D3dBuffer *b = com_impl(ARG32(0), NULL);
    return_stdcall(cpu, b->priority, 1);
}
D3D_METHOD(Buffer, PreLoad) { return_stdcall_void(cpu, 1); }
D3D_METHOD(Buffer, GetType) {
    D3dBuffer *b = com_impl(ARG32(0), NULL);
    return_stdcall(cpu, b->type, 1);
}
D3D_METHOD(Buffer, Lock) {
    D3dBuffer *b = com_impl(ARG32(0), NULL);
    uint32_t offset = ARG32(1), size = ARG32(2), out = ARG32(3), flags = ARG32(4);
    if (b->locked || !out || offset >= b->length || size > b->length - offset) {
        return_stdcall(cpu, D3D_INVALIDCALL, 5);
        return;
    }
    if (!size) size = b->length - offset;
    b->locked = true;
    b->lock_offset = offset;
    b->lock_size = size;
    b->lock_flags = flags;
    recomp_write32(out, b->data + offset);
    return_stdcall(cpu, S_OK, 5);
}
D3D_METHOD(Buffer, Unlock) {
    D3dBuffer *b = com_impl(ARG32(0), NULL);
    if (!b->locked) {
        return_stdcall(cpu, D3D_INVALIDCALL, 1);
        return;
    }
    b->locked = false;
    if (!(b->lock_flags & D3D_LOCK_READONLY)) {
        if (b->lock_flags & D3D_LOCK_DISCARD) {
            b->discard = true;
            b->nooverwrite = false;
            b->dirty_begin = b->dirty_end = 0;
        } else if (b->lock_flags & D3D_LOCK_NOOVERWRITE) {
            if (!b->dirty_end) b->nooverwrite = true;
        } else {
            b->nooverwrite = false;
        }
        if (!b->dirty_end || b->lock_offset < b->dirty_begin) b->dirty_begin = b->lock_offset;
        uint32_t end = b->lock_offset + b->lock_size;
        if (end > b->dirty_end) b->dirty_end = end;
    }
    return_stdcall(cpu, S_OK, 1);
}
D3D_METHOD(Buffer, GetDesc) {
    D3dBuffer *b = com_impl(ARG32(0), NULL);
    uint32_t out = ARG32(1);
    uint32_t words[] = { b->format, b->type, b->usage, b->pool, b->length, b->fvf };
    if (out) memcpy(guest_ptr(out), words, b->type == 7 ? 20 : 24);
    return_stdcall(cpu, out ? S_OK : D3D_INVALIDCALL, 2);
}

static void destroy_swapchain(void *impl, uint32_t object) {
    D3dSwapChain *chain = impl;
    for (unsigned i = 0; i < chain->params.count; ++i) {
        D3dSurface *s = d3d_surface(chain->buffers[i]);
        if (s && s->image->owner == object) s->image->owner = 0;
        com_release(chain->buffers[i]);
    }
    free(chain);
}

uint32_t d3d_new_swapchain(uint32_t device, const D3dPresent *params) {
    D3dSwapChain *chain = calloc(1, sizeof(*chain));
    if (!chain) return 0;
    chain->device = device;
    chain->params = *params;
    for (unsigned i = 0; i < params->count; ++i) {
        chain->buffers[i] = d3d_new_surface(device, params->width, params->height,
                                            D3D_USAGE_TARGET, params->format, D3D_POOL_DEFAULT);
        if (!chain->buffers[i]) {
            destroy_swapchain(chain, 0);
            return 0;
        }
    }
    uint32_t object = com_new(&swap_class, chain);
    if (!object) destroy_swapchain(chain, 0);
    else for (unsigned i = 0; i < params->count; ++i)
        d3d_surface(chain->buffers[i])->image->owner = object;
    return object;
}

uint32_t d3d_backbuffer(uint32_t object, uint32_t index) {
    D3dSwapChain *chain = com_impl(object, &swap_class);
    return chain && index < chain->params.count ? chain->buffers[index] : 0;
}

const D3dPresent *d3d_swapchain_params(uint32_t object) {
    D3dSwapChain *chain = com_impl(object, &swap_class);
    return chain ? &chain->params : NULL;
}

D3D_METHOD(Swap, Present) {
    D3dSwapChain *chain = com_impl(ARG32(0), &swap_class);
    return_stdcall(cpu, d3d_record_present(d3d_device(chain->device), ARG32(0), ARG32(1), ARG32(2)), 6);
}
D3D_GPU_METHOD(Swap, GetFrontBufferData, 2) {
    D3dSurface *from = d3d_surface(d3d_backbuffer(ARG32(0), 0));
    D3dSurface *to = d3d_surface(ARG32(1));
    uint32_t hr = D3D_INVALIDCALL;
    if (from && to) {
        D3dRect r, d;
        d3d_rect(0, d3d_subresource(from->image, 0, 0), &r);
        d3d_rect(0, d3d_subresource(to->image, to->face, to->level), &d);
        hr = d3d_copy_surface(from, &r, to, &d, false, true);
    }
    return_stdcall(cpu, hr, 2);
}
D3D_METHOD(Swap, GetBackBuffer) {
    return_stdcall(cpu, d3d_write_ref(ARG32(3), ARG32(2) ? 0 :
                                     d3d_backbuffer(ARG32(0), ARG32(1))), 4);
}
D3D_METHOD(Swap, GetRasterStatus) {
    uint32_t out = ARG32(1);
    if (out) memset(guest_ptr(out), 0, 8);
    return_stdcall(cpu, out ? S_OK : D3D_INVALIDCALL, 2);
}
D3D_METHOD(Swap, GetDisplayMode) {
    const D3dPresent *p = d3d_swapchain_params(ARG32(0));
    d3d_mode(ARG32(1), p->width, p->height, p->format, false);
    return_stdcall(cpu, ARG32(1) ? S_OK : D3D_INVALIDCALL, 2);
}
D3D_METHOD(Swap, GetDevice) {
    D3dSwapChain *chain = com_impl(ARG32(0), &swap_class);
    return_stdcall(cpu, d3d_write_ref(ARG32(1), chain->device), 2);
}
D3D_METHOD(Swap, GetPresentParameters) {
    uint32_t out = ARG32(1);
    if (out) memcpy(guest_ptr(out), d3d_swapchain_params(ARG32(0)), sizeof(D3dPresent));
    return_stdcall(cpu, out ? S_OK : D3D_INVALIDCALL, 2);
}
D3D_METHOD(Swap, GetLastPresentCount) {
    D3dSwapChain *chain = com_impl(ARG32(0), &swap_class);
    D3dDevice *dev = d3d_device(chain->device);
    uint32_t out = ARG32(1);
    if (dev && out) recomp_write32(out, dev->presents);
    return_stdcall(cpu, dev && out ? S_OK : D3D_INVALIDCALL, 2);
}
D3D_UNSUPPORTED(Swap, GetPresentStats, 2)
D3D_METHOD(Swap, GetDisplayModeEx) {
    const D3dPresent *p = d3d_swapchain_params(ARG32(0));
    if (ARG32(2)) recomp_write32(ARG32(2), 1);
    d3d_mode(ARG32(1), p->width, p->height, p->format, true);
    return_stdcall(cpu, ARG32(1) ? S_OK : D3D_INVALIDCALL, 3);
}

static void destroy_query(void *impl, uint32_t object) {
    (void)object;
    free(impl);
}

uint32_t d3d_new_query(uint32_t device, uint32_t type, uint32_t out) {
    if (out) recomp_write32(out, 0);
    if (type != 8) return D3D_NOTAVAILABLE;
    if (!out) return S_OK;
    D3dQuery *q = calloc(1, sizeof(*q));
    if (!q) return E_OUTOFMEMORY;
    q->device = device;
    q->type = type;
    uint32_t object = com_new(&query_class, q);
    if (!object) free(q);
    recomp_write32(out, object);
    return object ? S_OK : E_OUTOFMEMORY;
}

D3D_METHOD(Query, GetDevice) {
    D3dQuery *q = com_impl(ARG32(0), &query_class);
    return_stdcall(cpu, d3d_write_ref(ARG32(1), q->device), 2);
}
D3D_METHOD(Query, GetType) { return_stdcall(cpu, 8, 1); }
D3D_METHOD(Query, GetDataSize) { return_stdcall(cpu, 4, 1); }
// Event queries let a game wait for the GPU. Presents already bound how far
// the guest runs ahead of the GL thread, so an issued event reports done at
// once instead of stalling the command stream.
D3D_METHOD(Query, Issue) {
    D3dQuery *q = com_impl(ARG32(0), &query_class);
    if (ARG32(1) != 1) {
        return_stdcall(cpu, D3D_INVALIDCALL, 2);
        return;
    }
    q->issued = true;
    return_stdcall(cpu, S_OK, 2);
}
D3D_METHOD(Query, GetData) {
    D3dQuery *q = com_impl(ARG32(0), &query_class);
    uint32_t out = ARG32(1), size = ARG32(2);
    (void)q;
    if ((out && size < 4) || (!out && size)) {
        return_stdcall(cpu, D3D_INVALIDCALL, 4);
        return;
    }
    if (out) recomp_write32(out, 1);
    return_stdcall(cpu, S_OK, 4);
}

static void destroy_plain(void *impl, uint32_t object) { (void)object; free(impl); }
// Recorded draws may still read a declaration.
static void destroy_declaration(void *impl, uint32_t object) { (void)object; d3d_retire_memory(impl); }

uint32_t d3d_new_declaration(uint32_t device, uint32_t elements, uint32_t out) {
    if (!elements || !out) return D3D_INVALIDCALL;
    recomp_write32(out, 0);
    D3dDeclaration *d = calloc(1, sizeof(*d));
    if (!d) return E_OUTOFMEMORY;
    d->device = device;
    for (unsigned i = 0; i < ARRAY_COUNT(d->elements); ++i) {
        D3dElement *e = &d->elements[i];
        memcpy(e, guest_ptr(elements + i * sizeof(*e)), sizeof(*e));
        if (e->stream == 0xff && e->type == 17) {
            d->count = i + 1;
            break;
        }
        if (e->stream >= D3D_STREAMS || e->type >= 17 || e->method) break;
    }
    if (d->count < 2) {
        free(d);
        return D3D_INVALIDCALL;
    }
    uint32_t object = com_new(&d3d_decl_class, d);
    if (!object) free(d);
    recomp_write32(out, object);
    return object ? S_OK : E_OUTOFMEMORY;
}

D3D_METHOD(Declaration, GetDevice) {
    D3dDeclaration *d = com_impl(ARG32(0), &d3d_decl_class);
    return_stdcall(cpu, d3d_write_ref(ARG32(1), d->device), 2);
}
D3D_METHOD(Declaration, GetDeclaration) {
    D3dDeclaration *d = com_impl(ARG32(0), &d3d_decl_class);
    uint32_t out = ARG32(1), count = ARG32(2), hr = D3D_INVALIDCALL;
    if (count) {
        unsigned capacity = recomp_read32(count);
        recomp_write32(count, d->count);
        if (!out || capacity >= d->count) {
            if (out) memcpy(guest_ptr(out), d->elements, d->count * sizeof(D3dElement));
            hr = S_OK;
        }
    }
    return_stdcall(cpu, hr, 3);
}

uint32_t d3d_new_shader(uint32_t device, bool pixel, uint32_t code, uint32_t out) {
    if (!code || !out) return D3D_INVALIDCALL;
    recomp_write32(out, 0);
    uint32_t version = recomp_read32(code);
    unsigned major = (version >> 8) & 255;
    if ((version >> 16) != (pixel ? 0xffffu : 0xfffeu) || major < 2 || major > 3)
        return D3D_NOTAVAILABLE;
    unsigned words = 1;
    while (words < 65536) {
        uint32_t token = recomp_read32(code + words++ * 4);
        if ((token & 0xffff) == 0xffff) break;
        words += (token & 0xffff) == 0xfffe ? (token >> 16) & 0x7fff : (token >> 24) & 15;
    }
    if (words >= 65536) return D3D_INVALIDCALL;
    D3dShader *s = malloc(sizeof(*s) + words * 4);
    if (!s) return E_OUTOFMEMORY;
    s->device = device;
    s->size = words * 4;
    memcpy(s->code, guest_ptr(code), s->size);
    uint32_t object = com_new(pixel ? &d3d_ps_class : &d3d_vs_class, s);
    if (!object) free(s);
    recomp_write32(out, object);
    return object ? S_OK : E_OUTOFMEMORY;
}

D3D_METHOD(Shader, GetDevice) {
    D3dShader *s = com_impl(ARG32(0), NULL);
    return_stdcall(cpu, d3d_write_ref(ARG32(1), s->device), 2);
}
D3D_METHOD(Shader, GetFunction) {
    D3dShader *s = com_impl(ARG32(0), NULL);
    uint32_t out = ARG32(1), size = ARG32(2), hr = D3D_INVALIDCALL;
    if (size) {
        unsigned capacity = recomp_read32(size);
        recomp_write32(size, s->size);
        if (!out || capacity >= s->size) {
            if (out) memcpy(guest_ptr(out), s->code, s->size);
            hr = S_OK;
        }
    }
    return_stdcall(cpu, hr, 3);
}

GUID_D3D(iid_resource, 0x05eec05d, 0x8f7d, 0x4362, 0xb9,0x99,0xd1,0xba,0xf3,0x57,0xc7,0x04);
GUID_D3D(iid_surface, 0x0cfbaf3a, 0x9ff6, 0x429a, 0x99,0xb3,0xa2,0x79,0x6a,0xf8,0xb8,0x9b);
GUID_D3D(iid_volume, 0x24f416e6, 0x1f67, 0x4aa7, 0xb8,0x8e,0xd3,0x3f,0x6f,0x31,0x28,0xa1);
GUID_D3D(iid_base_tex, 0x580ca87e, 0x1d3c, 0x4d54, 0x99,0x1d,0xb7,0xd3,0xe3,0xc2,0x98,0xce);
GUID_D3D(iid_texture, 0x85c31227, 0x3de5, 0x4f00, 0x9b,0x3a,0xf1,0x1a,0xc3,0x8c,0x18,0xb5);
GUID_D3D(iid_cube, 0xfff32f81, 0xd953, 0x473a, 0x92,0x23,0x93,0xd6,0x52,0xab,0xa9,0x3f);
GUID_D3D(iid_volume_tex, 0x2518526c, 0xe789, 0x4111, 0xa7,0xb9,0x47,0xef,0x32,0x8d,0x13,0xe6);
GUID_D3D(iid_vb, 0xb64bb1b5, 0xfd70, 0x4df6, 0xbf,0x91,0x19,0xd0,0xa1,0x24,0x55,0xe3);
GUID_D3D(iid_ib, 0x7c9dd65e, 0xd3f7, 0x4529, 0xac,0xee,0x78,0x58,0x30,0xac,0xde,0x35);
GUID_D3D(iid_swap, 0x794950f2, 0xadfc, 0x458a, 0x90,0x5e,0x10,0xa1,0x0b,0x0b,0x50,0x3b);
GUID_D3D(iid_swap_ex, 0x91886caf, 0x1c3d, 0x4d2e, 0xa0,0xab,0x3e,0x4c,0x7d,0x8d,0x33,0x03);
GUID_D3D(iid_query, 0xd9771460, 0xa695, 0x4f26, 0xbb,0xd3,0x27,0xb8,0x40,0xb5,0x41,0xcc);
GUID_D3D(iid_decl, 0xdd13c59c, 0x36fa, 0x4098, 0xa8,0xfb,0xc7,0xed,0x39,0xdc,0x85,0x46);
GUID_D3D(iid_vs, 0xefc5557e, 0x6265, 0x4613, 0x8a,0x94,0x43,0x85,0x78,0x89,0xeb,0x36);
GUID_D3D(iid_ps, 0x6d3bdbdc, 0x5b02, 0x4415, 0xb8,0x52,0xce,0x5e,0x8b,0xcc,0xb2,0x89);

#define PRIVATE_SLOTS Resource_SetPrivateData, Resource_GetPrivateData, Resource_FreePrivateData
#define RESOURCE_SLOTS(iface) D3D_IUNKNOWN, iface##_GetDevice, PRIVATE_SLOTS, \
    iface##_SetPriority, iface##_GetPriority, iface##_PreLoad, iface##_GetType
#define BASE_TEXTURE_SLOTS RESOURCE_SLOTS(Texture), Texture_SetLOD, Texture_GetLOD, \
    Texture_GetLevelCount, Texture_SetAutoGenFilterType, Texture_GetAutoGenFilterType, \
    Texture_GenerateMipSubLevels, Texture_GetLevelDesc

static const RecompFn surface_slots[] = {
    RESOURCE_SLOTS(Surface), Surface_GetContainer, Surface_GetDesc, Surface_LockRect,
    Surface_UnlockRect, Surface_GetDC, Surface_ReleaseDC
};
static const RecompFn volume_slots[] = {
    D3D_IUNKNOWN, Volume_GetDevice, PRIVATE_SLOTS, Volume_GetContainer, Volume_GetDesc,
    Volume_LockBox, Volume_UnlockBox
};
static const RecompFn texture_slots[] = {
    BASE_TEXTURE_SLOTS, Texture_GetSurfaceLevel, Texture_LockRect, Texture_UnlockRect,
    Texture_AddDirtyRect
};
static const RecompFn cube_slots[] = {
    BASE_TEXTURE_SLOTS, Cube_GetCubeMapSurface, Cube_LockRect, Cube_UnlockRect, Cube_AddDirtyRect
};
static const RecompFn buffer_slots[] = {
    RESOURCE_SLOTS(Buffer), Buffer_Lock, Buffer_Unlock, Buffer_GetDesc
};
static const RecompFn swap_slots[] = {
    D3D_IUNKNOWN, Swap_Present, Swap_GetFrontBufferData, Swap_GetBackBuffer, Swap_GetRasterStatus,
    Swap_GetDisplayMode, Swap_GetDevice, Swap_GetPresentParameters, Swap_GetLastPresentCount,
    Swap_GetPresentStats, Swap_GetDisplayModeEx
};
static const RecompFn query_slots[] = {
    D3D_IUNKNOWN, Query_GetDevice, Query_GetType, Query_GetDataSize, Query_Issue, Query_GetData
};
static const RecompFn declaration_slots[] = {
    D3D_IUNKNOWN, Declaration_GetDevice, Declaration_GetDeclaration
};
static const RecompFn shader_slots[] = { D3D_IUNKNOWN, Shader_GetDevice, Shader_GetFunction };

#define CLASS_INIT(name, slots, destroy, ...) \
    { name, slots, ARRAY_COUNT(slots), (const ComGuid *const[]){ __VA_ARGS__, NULL }, destroy, 0 }
static ComClass surface_class = CLASS_INIT("IDirect3DSurface9", surface_slots, destroy_surface,
                                           &iid_surface, &iid_resource);
static ComClass volume_class = CLASS_INIT("IDirect3DVolume9", volume_slots, destroy_surface, &iid_volume);
static ComClass texture_class = CLASS_INIT("IDirect3DTexture9", texture_slots, destroy_texture,
                                           &iid_texture, &iid_base_tex, &iid_resource);
static ComClass cube_class = CLASS_INIT("IDirect3DCubeTexture9", cube_slots, destroy_texture,
                                        &iid_cube, &iid_base_tex, &iid_resource);
static ComClass volume_tex_class = CLASS_INIT("IDirect3DVolumeTexture9", texture_slots, destroy_texture,
                                              &iid_volume_tex, &iid_base_tex, &iid_resource);
static ComClass vb_class = CLASS_INIT("IDirect3DVertexBuffer9", buffer_slots, destroy_buffer,
                                      &iid_vb, &iid_resource);
static ComClass ib_class = CLASS_INIT("IDirect3DIndexBuffer9", buffer_slots, destroy_buffer,
                                      &iid_ib, &iid_resource);
static ComClass swap_class = CLASS_INIT("IDirect3DSwapChain9Ex", swap_slots, destroy_swapchain,
                                        &iid_swap, &iid_swap_ex);
static ComClass query_class = CLASS_INIT("IDirect3DQuery9", query_slots, destroy_query, &iid_query);
ComClass d3d_decl_class = CLASS_INIT("IDirect3DVertexDeclaration9", declaration_slots,
                                     destroy_declaration, &iid_decl);
ComClass d3d_vs_class = CLASS_INIT("IDirect3DVertexShader9", shader_slots, destroy_plain, &iid_vs);
ComClass d3d_ps_class = CLASS_INIT("IDirect3DPixelShader9", shader_slots, destroy_plain, &iid_ps);
