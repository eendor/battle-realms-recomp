#include "d3d9_internal.h"
#include "gles_extensions.h"
#include "gles_handoff.h"
#include "android_perfhint.h"
#include "game_native.h"
#include "recomp_profile.h"

#include <android/log.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <time.h>

_Atomic uint32_t d3d_lock_state;

void d3d_lock_slow(void) {
    uint32_t expected = 0u;
    if (atomic_compare_exchange_strong_explicit(&d3d_lock_state, &expected, 1u,
                                                memory_order_acquire, memory_order_relaxed))
        return;
    for (;;) {
        if (expected == 2u ||
            atomic_compare_exchange_strong_explicit(&d3d_lock_state, &expected, 2u,
                                                    memory_order_relaxed, memory_order_relaxed))
            gles_futex_wait(&d3d_lock_state, 2u);
        expected = 0u;
        if (atomic_compare_exchange_strong_explicit(&d3d_lock_state, &expected, 2u,
                                                    memory_order_acquire, memory_order_relaxed))
            return;
    }
}

void d3d_unlock_slow(void) {
    gles_futex_wake(&d3d_lock_state, 1);
}

typedef struct {
    uint32_t device;
    uint8_t selected[sizeof(D3dState)];
    D3dState values;
} D3dBlock;

static ComClass block_class;

uint32_t d3d_release_object(uint32_t object) {
    d3d_lock_acquire();
    uint32_t count = com_release(object);
    d3d_lock_release();
    return count;
}

void d3d_release(Cpu *cpu) {
    return_stdcall(cpu, d3d_release_object(ARG32(0)), 1);
}

uint32_t d3d_write_ref(uint32_t out, uint32_t object) {
    if (!out) return D3D_INVALIDCALL;
    if (object && !com_add_ref(object)) object = 0;
    recomp_write32(out, object);
    return object ? S_OK : D3D_INVALIDCALL;
}

static uint32_t write_binding(uint32_t out, uint32_t object) {
    if (!out) return D3D_INVALIDCALL;
    recomp_write32(out, object);
    if (object) com_add_ref(object);
    return S_OK;
}

void d3d_replace_ref(uint32_t *binding, uint32_t object) {
    if (*binding == object) return;
    uint32_t old = *binding;
    if (object) com_add_ref(object);
    *binding = object;
    if (old) com_release(old);
}

// Nearly every call names the same device. The cache is only touched under
// d3d_lock (or by a synchronous task while its caller holds it) and is
// cleared when that device is destroyed.
static uint32_t cached_device;
static D3dDevice *cached_impl;

D3dDevice *d3d_device(uint32_t object) {
    if (object && object == cached_device) return cached_impl;
    D3dDevice *dev = com_impl(object, &d3d_device_class);
    if (dev) {
        cached_device = object;
        cached_impl = dev;
    }
    return dev;
}

static void identity(float m[16]) {
    memset(m, 0, 16 * sizeof(float));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

static void state_refs(D3dState *dst, const D3dState *src, const uint8_t *selected) {
#define REPLACE(member) do { \
    if (!selected || selected[(const uint8_t *)&dst->member - (const uint8_t *)dst]) \
        d3d_replace_ref(&dst->member, src ? src->member : 0); \
} while (0)
    REPLACE(indices);
    REPLACE(declaration);
    REPLACE(vs);
    REPLACE(ps);
    for (unsigned i = 0; i < D3D_STAGES; ++i) REPLACE(textures[i]);
    for (unsigned i = 0; i < D3D_STREAMS; ++i) REPLACE(streams[i].object);
#undef REPLACE
}

static void copy_selected(D3dState *dst, const D3dState *src, const uint8_t *selected) {
    state_refs(dst, src, selected);
    uint8_t *write = (uint8_t *)dst;
    const uint8_t *read = (const uint8_t *)src;
    // Eight bytes at a time; selection bytes are 0 or 1 (see d3d_mark_selected).
    size_t i = 0;
    for (; i + 8 <= sizeof(*dst); i += 8) {
        uint64_t m, a, b;
        memcpy(&m, selected + i, 8);
        if (!m) continue;
        m *= 0xffu;
        memcpy(&a, write + i, 8);
        memcpy(&b, read + i, 8);
        a = (a & ~m) | (b & m);
        memcpy(write + i, &a, 8);
    }
    for (; i < sizeof(*dst); ++i) if (selected[i]) write[i] = read[i];
}

// Every write to dev->state goes through here or d3d_mark_*, so unmarked
// chunks always match the GL thread's copy.
static void *state_edit(D3dDevice *dev, void *member, size_t size) {
    if (!dev->recording) {
        d3d_mark_state(dev, member, size);
        return member;
    }
    D3dBlock *block = com_impl(dev->recording, &block_class);
    if (!block) return member;
    size_t offset = (uint8_t *)member - (uint8_t *)&dev->state;
    memset(block->selected + offset, 1, size);
    return (uint8_t *)&block->values + offset;
}

#define EDIT(member) ((__typeof__(&dev->state.member)) \
    state_edit(dev, &dev->state.member, sizeof(dev->state.member)))
#define DEV D3dDevice *dev = d3d_device(ARG32(0))
#define RETURN(value, argc) return_stdcall(cpu, (value), (argc))

static void bump_all_epochs(D3dDevice *dev) {
    ++dev->ep.world;
    ++dev->ep.view;
    ++dev->ep.proj;
    ++dev->ep.texmat;
    ++dev->ep.viewport;
    ++dev->ep.material;
    ++dev->ep.lights;
    ++dev->ep.fog;
    ++dev->ep.rs_misc;
    ++dev->ep.clip;
    ++dev->ep.tss_const;
    ++dev->ep.sampler_misc;
}

static void bump_transform_epoch(D3dDevice *dev, unsigned i) {
    if (dev->recording) return;
    if (i == 256) ++dev->ep.world;
    else if (i == 2) ++dev->ep.view;
    else if (i == 3) ++dev->ep.proj;
    else if (i >= 16 && i < 24) ++dev->ep.texmat;
}

static void default_state(D3dDevice *dev) {
    D3dState *s = &dev->state;
    state_refs(s, NULL, NULL);
    memset(s, 0, sizeof(*s));
    s->viewport = (D3dViewport){ 0, 0, dev->params.width, dev->params.height, 0.0f, 1.0f };
    s->scissor = (D3dRect){ 0, 0, dev->params.width, dev->params.height };
    for (unsigned i = 0; i < D3D_TRANSFORMS; ++i) identity(s->transforms[i]);
    for (unsigned i = 0; i < 4; ++i) s->material.diffuse[i] = s->material.ambient[i] = 1.0f;
    s->rs[7] = dev->params.auto_depth;  // ZENABLE
    s->rs[8] = 3;                      // FILLMODE: solid
    s->rs[9] = 2;                      // SHADEMODE: Gouraud
    s->rs[14] = s->rs[16] = 1;          // ZWRITEENABLE, LASTPIXEL
    s->rs[19] = 2; s->rs[20] = 1;       // SRCBLEND, DESTBLEND
    s->rs[22] = 3; s->rs[23] = 4;       // CULLMODE, ZFUNC
    s->rs[25] = 8;                      // ALPHAFUNC: always
    s->rs[37] = s->rs[38] = 0x3f800000; // FOGEND, FOGDENSITY
    s->rs[53] = s->rs[54] = s->rs[55] = 1;
    s->rs[56] = 8;
    s->rs[58] = s->rs[59] = s->rs[60] = UINT32_MAX;
    s->rs[136] = s->rs[137] = s->rs[141] = 1; // CLIPPING, LIGHTING, COLORVERTEX
    s->rs[145] = 1; s->rs[146] = 2;
    s->rs[154] = s->rs[155] = s->rs[158] = 0x3f800000;
    s->rs[161] = 1; s->rs[162] = UINT32_MAX;
    s->rs[168] = 15; s->rs[171] = 1;
    s->rs[172] = 3; s->rs[173] = 1;
    s->rs[178] = 0x42800000;
    s->rs[186] = s->rs[187] = s->rs[188] = 1; s->rs[189] = 8;
    s->rs[193] = UINT32_MAX;
    s->rs[207] = 2; s->rs[208] = 1; s->rs[209] = 1;
    s->software_vp = (dev->creation.flags & 0x20u) != 0;
    bump_all_epochs(dev);
    d3d_mark_state_all(dev);
    for (unsigned i = 0; i < D3D_STREAMS; ++i) s->streams[i].frequency = 1;
    for (unsigned i = 0; i < D3D_STAGES; ++i) {
        uint32_t *t = s->tss[i], *sampler = s->sampler[i];
        t[1] = i == 0 ? 4 : 1;   // COLOROP: MODULATE on stage 0, DISABLE otherwise
        t[4] = i == 0 ? 2 : 1;   // ALPHAOP: SELECTARG1 on stage 0
        t[2] = t[5] = 2;         // ARG1: TEXTURE
        t[3] = t[6] = 1;         // ARG2: CURRENT
        t[11] = i;
        t[28] = 1;               // RESULTARG: CURRENT
        sampler[1] = sampler[2] = sampler[3] = 1;
        sampler[5] = sampler[6] = sampler[10] = 1;
    }
}

static void destroy_gl_device(void *arg) {
    D3dDevice *dev = arg;
    d3d_track_device(dev, false);
    d3d_ffp_destroy(dev);
    d3d_present_destroy(dev);
    glDeleteVertexArrays(1, &dev->vao);
    GLuint fb[] = {dev->framebuffer, dev->read_fb, dev->draw_fb};
    glDeleteFramebuffers(ARRAY_COUNT(fb), fb);
    d3d_destroy_upload_stream(&dev->up_vb);
    d3d_destroy_upload_stream(&dev->up_ib);
    glDeleteSamplers(D3D_STAGES, dev->samplers);
}

static void destroy_device(void *impl, uint32_t object) {
    D3dDevice *dev = impl;
    if (cached_device == object || cached_impl == dev) {
        cached_device = 0;
        cached_impl = NULL;
    }
    state_refs(&dev->state, NULL, NULL);
    com_release(dev->recording);
    com_release(dev->target);
    com_release(dev->depth);
    com_release(dev->swapchain);
    com_release(dev->parent);
    // Also waits for every recorded command that names this device.
    gles_run(destroy_gl_device, dev);
    free(dev);
}

uint32_t d3d_read_present(uint32_t address, D3dPresent *p) {
    if (!address) return D3D_INVALIDCALL;
    memcpy(p, guest_ptr(address), sizeof(*p));
    uint32_t width, height;
    gles_display_size(&width, &height);
    if (!p->width) p->width = width;
    if (!p->height) p->height = height;
    if (!p->format) p->format = D3D_X8R8G8B8;
    if (!p->count) p->count = 1;
    const D3dFormat *color = d3d_format(p->format);
    const D3dFormat *depth = d3d_format(p->depth_format);
    if (p->width > 4096 || p->height > 4096 || p->count > 3 || p->samples ||
        !color || color->depth || color->block != 1 ||
        (p->auto_depth && (!depth || !depth->depth))) return D3D_INVALIDCALL;
    return S_OK;
}

static uint32_t reset_device(D3dDevice *dev, uint32_t address, bool reset_state) {
    D3dPresent p;
    uint32_t hr = d3d_read_present(address, &p);
    if (hr || dev->scene || dev->recording) return hr ? hr : D3D_INVALIDCALL;
    uint32_t swap = d3d_new_swapchain(dev->self, &p);
    if (!swap) return D3D_OUTOFVIDEOMEMORY;
    uint32_t depth = p.auto_depth ? d3d_new_surface(dev->self, p.width, p.height,
        D3D_USAGE_DEPTH, p.depth_format, D3D_POOL_DEFAULT) : 0;
    if (p.auto_depth && !depth) {
        com_release(swap);
        return D3D_OUTOFVIDEOMEMORY;
    }
    uint32_t target = d3d_backbuffer(swap, 0);
    d3d_invalidate_gl_cache(dev);
    if (!d3d_bind_draw_fbo(dev, d3d_surface(target), d3d_surface(depth))) {
        com_release(depth);
        com_release(swap);
        return D3D_NOTAVAILABLE;
    }
    d3d_replace_ref(&dev->target, target);
    com_release(dev->swapchain);
    com_release(dev->depth);
    dev->swapchain = swap;
    dev->depth = depth;
    dev->bindings_dirty = true;
    dev->params = p;
    if (reset_state) default_state(dev);
    else {
        dev->state.viewport = (D3dViewport){ 0, 0, p.width, p.height, 0, 1 };
        ++dev->ep.viewport;
        dev->state.scissor = (D3dRect){ 0, 0, p.width, p.height };
        d3d_mark_state(dev, &dev->state.viewport, sizeof(dev->state.viewport));
        d3d_mark_state(dev, &dev->state.scissor, sizeof(dev->state.scissor));
    }
    memcpy(guest_ptr(address), &p, sizeof(p));
    return S_OK;
}

uint32_t d3d_create_device(uint32_t parent, const D3dCreation *creation,
                           uint32_t present, uint32_t out) {
    if (!out) return D3D_INVALIDCALL;
    recomp_write32(out, 0);
    if (creation->adapter || creation->device_type != 1) return D3D_NOTAVAILABLE;
    if (!gles_initialize()) return D3D_NOTAVAILABLE;
    recomp_perfhint_register_thread();
    D3dDevice *dev = calloc(1, sizeof(*dev));
    if (!dev) return E_OUTOFMEMORY;
    dev->self = com_new(&d3d_device_class, dev);
    if (!dev->self) {
        free(dev);
        return E_OUTOFMEMORY;
    }
    dev->parent = parent;
    com_add_ref(parent);
    dev->creation = *creation;
    d3d_track_device(dev, true);
    glGenVertexArrays(1, &dev->vao);
    glGenFramebuffers(1, &dev->framebuffer);
    glGenFramebuffers(1, &dev->read_fb);
    glGenFramebuffers(1, &dev->draw_fb);
    glGenBuffers(1, &dev->up_vb.name);
    glGenBuffers(1, &dev->up_ib.name);
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    if (renderer && ((strstr(renderer, "ANGLE") && strstr(renderer, "Vulkan")) ||
                     strstr(renderer, "zink"))) {
        dev->up_vb.capacity = dev->up_vb.next = 4u << 20;
        dev->up_ib.capacity = dev->up_ib.next = 1u << 20;
    }
    glGenSamplers(D3D_STAGES, dev->samplers);
    uint32_t hr = reset_device(dev, present, true);
    if (hr) com_release(dev->self);
    else {
        recomp_write32(out, dev->self);
        recomp_android_log(ANDROID_LOG_INFO, "recomp", "D3D9Ex device: %ux%u, %u backbuffers, UP uploads: %s",
                            dev->params.width, dev->params.height, dev->params.count,
                            dev->up_vb.capacity ? (gles_ext.buffer_storage ? "coherent/append" : "append") : "direct");
    }
    return hr;
}

D3D_METHOD(Device, TestCooperativeLevel) { RETURN(S_OK, 1); }
D3D_METHOD(Device, GetAvailableTextureMem) { RETURN(256 * 1024 * 1024, 1); }
D3D_METHOD(Device, EvictManagedResources) { RETURN(S_OK, 1); }
D3D_METHOD(Device, GetDirect3D) { DEV; RETURN(d3d_write_ref(ARG32(1), dev->parent), 2); }
D3D_METHOD(Device, GetDeviceCaps) {
    d3d_caps(ARG32(1));
    RETURN(ARG32(1) ? S_OK : D3D_INVALIDCALL, 2);
}
D3D_METHOD(Device, GetDisplayMode) {
    DEV;
    if (!ARG32(1)) d3d_mode(ARG32(2), dev->params.width, dev->params.height, dev->params.format, false);
    RETURN(!ARG32(1) && ARG32(2) ? S_OK : D3D_INVALIDCALL, 3);
}
D3D_METHOD(Device, GetCreationParameters) {
    DEV;
    uint32_t out = ARG32(1);
    if (out) memcpy(guest_ptr(out), &dev->creation, sizeof(dev->creation));
    RETURN(out ? S_OK : D3D_INVALIDCALL, 2);
}
D3D_METHOD(Device, SetCursorProperties) { RETURN(S_OK, 4); }
D3D_METHOD(Device, SetCursorPosition) { return_stdcall_void(cpu, 4); }
D3D_METHOD(Device, ShowCursor) { RETURN(0, 2); }
D3D_METHOD(Device, CreateAdditionalSwapChain) {
    D3dPresent params;
    uint32_t address = ARG32(1), out = ARG32(2);
    uint32_t result = out ? d3d_read_present(address, &params) : D3D_INVALIDCALL;
    if (!result) {
        uint32_t object = d3d_new_swapchain(ARG32(0), &params);
        recomp_write32(out, object);
        if (object) memcpy(guest_ptr(address), &params, sizeof(params));
        else result = D3D_OUTOFVIDEOMEMORY;
    }
    RETURN(result, 3);
}
D3D_METHOD(Device, GetSwapChain) {
    DEV; RETURN(d3d_write_ref(ARG32(2), ARG32(1) == 0 ? dev->swapchain : 0), 3);
}
D3D_METHOD(Device, GetNumberOfSwapChains) { RETURN(1, 1); }
D3D_GPU_METHOD(Device, Reset, 2) { DEV; RETURN(reset_device(dev, ARG32(1), true), 2); }
D3D_METHOD(Device, Present) {
    DEV; RETURN(d3d_record_present(dev, dev->swapchain, ARG32(1), ARG32(2)), 5);
}
D3D_METHOD(Device, GetBackBuffer) {
    DEV;
    uint32_t buffer = ARG32(1) || ARG32(3) ? 0 : d3d_backbuffer(dev->swapchain, ARG32(2));
    RETURN(d3d_write_ref(ARG32(4), buffer), 5);
}
D3D_METHOD(Device, GetRasterStatus) {
    uint32_t out = ARG32(2);
    if (out && !ARG32(1)) memset(guest_ptr(out), 0, 8);
    RETURN(out && !ARG32(1) ? S_OK : D3D_INVALIDCALL, 3);
}
D3D_METHOD(Device, SetDialogBoxMode) { RETURN(S_OK, 2); }
D3D_METHOD(Device, SetGammaRamp) {
    if (!ARG32(1) && ARG32(3)) gles_set_gamma(guest_ptr(ARG32(3)));
    return_stdcall_void(cpu, 4);
}
D3D_METHOD(Device, GetGammaRamp) {
    if (!ARG32(1) && ARG32(2)) {
        uint16_t ramp[3][256];
        if (!gles_get_gamma(ramp))
            for (unsigned c = 0; c < 3; ++c)
                for (unsigned i = 0; i < 256; ++i) ramp[c][i] = i * 257u;
        memcpy(guest_ptr(ARG32(2)), ramp, sizeof(ramp));
    }
    return_stdcall_void(cpu, 3);
}
D3D_METHOD(Device, CreateTexture) {
    RETURN(d3d_new_image(ARG32(0), 3, ARG32(1), ARG32(2), 1, ARG32(3), ARG32(4),
                         ARG32(5), ARG32(6), ARG32(7)), 9);
}
D3D_METHOD(Device, CreateVolumeTexture) {
    RETURN(d3d_new_image(ARG32(0), 4, ARG32(1), ARG32(2), ARG32(3), ARG32(4), ARG32(5),
                         ARG32(6), ARG32(7), ARG32(8)), 10);
}
D3D_METHOD(Device, CreateCubeTexture) {
    RETURN(d3d_new_image(ARG32(0), 5, ARG32(1), ARG32(1), 1, ARG32(2), ARG32(3),
                         ARG32(4), ARG32(5), ARG32(6)), 8);
}
D3D_METHOD(Device, CreateVertexBuffer) {
    RETURN(d3d_new_buffer(ARG32(0), false, ARG32(1), ARG32(2), ARG32(3), ARG32(4), ARG32(5)), 7);
}
D3D_METHOD(Device, CreateIndexBuffer) {
    RETURN(d3d_new_buffer(ARG32(0), true, ARG32(1), ARG32(2), ARG32(3), ARG32(4), ARG32(5)), 7);
}

static uint32_t create_surface(Cpu *cpu, uint32_t out, uint32_t usage,
                               uint32_t pool, uint32_t multisample) {
    if (!out) return D3D_INVALIDCALL;
    recomp_write32(out, 0);
    if (multisample) return D3D_NOTAVAILABLE;
    uint32_t surface = d3d_new_surface(ARG32(0), ARG32(1), ARG32(2), usage, ARG32(3), pool);
    recomp_write32(out, surface);
    return surface ? S_OK : D3D_INVALIDCALL;
}

D3D_METHOD(Device, CreateRenderTarget) {
    RETURN(create_surface(cpu, ARG32(7), D3D_USAGE_TARGET, D3D_POOL_DEFAULT, ARG32(4)), 9);
}
D3D_METHOD(Device, CreateDepthStencilSurface) {
    RETURN(create_surface(cpu, ARG32(7), D3D_USAGE_DEPTH, D3D_POOL_DEFAULT, ARG32(4)), 9);
}
D3D_METHOD(Device, CreateOffscreenPlainSurface) {
    RETURN(create_surface(cpu, ARG32(5), 0, ARG32(4), 0), 7);
}

typedef struct {
    D3dDevice *dev;
    D3dSurface *src, *dst;
    D3dRect from, to;
    uint32_t result;
} SurfaceCopy;

static void run_surface_copy(void *arg) {
    SurfaceCopy *c = arg;
    c->result = d3d_copy_surface(c->src, &c->from, c->dst, &c->to, false, false);
    d3d_invalidate_gl_cache(c->dev);
}

// The game refreshes its fog-of-war and minimap textures with a system-memory
// texture and UpdateSurface, once per unit in a fight. Those copies only touch
// shadows, so they run here without waiting for the GL thread; copies that
// read GPU data still go through gles_run.
D3D_METHOD(Device, UpdateSurface) {
    DEV;
    D3dSurface *src = d3d_surface(ARG32(1)), *dst = d3d_surface(ARG32(3));
    uint32_t result = D3D_INVALIDCALL;
    if (dev && src && dst) {
        D3dRect from, to;
        D3dLevel *s = d3d_subresource(src->image, src->face, src->level);
        D3dLevel *d = d3d_subresource(dst->image, dst->face, dst->level);
        result = d3d_rect(ARG32(2), s, &from);
        uint32_t point = ARG32(4);
        int32_t x = point ? (int32_t)recomp_read32(point) : 0;
        int32_t y = point ? (int32_t)recomp_read32(point + 4) : 0;
        int64_t right = (int64_t)x + from.right - from.left;
        int64_t bottom = (int64_t)y + from.bottom - from.top;
        if (!result && x >= 0 && y >= 0 && right <= d->width && bottom <= d->height) {
            to = (D3dRect){ x, y, (int32_t)right, (int32_t)bottom };
            if (!d3d_try_copy_shadow(src, &from, dst, &to, &result)) {
                SurfaceCopy copy = { dev, src, dst, from, to, D3D_INVALIDCALL };
                result = gles_run(run_surface_copy, &copy) ? copy.result : E_OUTOFMEMORY;
            }
        } else result = D3D_INVALIDCALL;
    }
    RETURN(result, 5);
}
// A CPU copy between texture shadows: the new contents reach the GL thread
// like any other texture write, without waiting for it.
D3D_METHOD(Device, UpdateTexture) {
    D3dImage *dst = d3d_texture(ARG32(2));
    uint32_t hr = d3d_update_texture(d3d_texture(ARG32(1)), dst);
    if (!hr && (dst->usage & D3D_USAGE_AUTOGEN)) d3d_record_mipmaps(dst);
    RETURN(hr, 3);
}

static uint32_t copy_surfaces(uint32_t from, uint32_t from_rect, uint32_t to, uint32_t to_rect,
                               bool linear, bool readback) {
    D3dSurface *src = d3d_surface(from), *dst = d3d_surface(to);
    if (!src || !dst) return D3D_INVALIDCALL;
    D3dRect a, b;
    if (d3d_rect(from_rect, d3d_subresource(src->image, src->face, src->level), &a) ||
        d3d_rect(to_rect, d3d_subresource(dst->image, dst->face, dst->level), &b))
        return D3D_INVALIDCALL;
    return d3d_copy_surface(src, &a, dst, &b, linear, readback);
}

D3D_GPU_METHOD(Device, GetRenderTargetData, 3) {
    DEV;
    uint32_t hr = copy_surfaces(ARG32(1), 0, ARG32(2), 0, false, true);
    d3d_invalidate_gl_cache(dev);
    RETURN(hr, 3);
}
D3D_GPU_METHOD(Device, GetFrontBufferData, 3) {
    DEV;
    uint32_t hr = ARG32(1) ? D3D_INVALIDCALL :
           copy_surfaces(d3d_backbuffer(dev->swapchain, 0), 0, ARG32(2), 0, false, true);
    d3d_invalidate_gl_cache(dev);
    RETURN(hr, 3);
}
D3D_GPU_METHOD(Device, StretchRect, 6) {
    DEV;
    uint32_t hr = copy_surfaces(ARG32(1), ARG32(2), ARG32(3), ARG32(4), ARG32(5) == 2, false);
    d3d_invalidate_gl_cache(dev);
    RETURN(hr, 6);
}
D3D_GPU_METHOD(Device, ColorFill, 4) {
    DEV;
    D3dSurface *s = d3d_surface(ARG32(1));
    D3dRect rect;
    uint32_t hr = s ? d3d_rect(ARG32(2), d3d_subresource(s->image, s->face, s->level), &rect) :
                       D3D_INVALIDCALL;
    if (!hr) {
        hr = d3d_fill_surface(s, &rect, ARG32(3));
        d3d_invalidate_gl_cache(dev);
    }
    RETURN(hr, 4);
}
D3D_METHOD(Device, SetRenderTarget) {
    DEV;
    D3dSurface *s = d3d_surface(ARG32(2));
    if (ARG32(1) || !s || !(s->image->usage & D3D_USAGE_TARGET)) {
        RETURN(D3D_INVALIDCALL, 3);
        return;
    }
    d3d_replace_ref(&dev->target, ARG32(2));
    dev->bindings_dirty = true;
    D3dLevel *level = d3d_subresource(s->image, s->face, s->level);
    dev->state.viewport = (D3dViewport){ 0, 0, level->width, level->height, 0, 1 };
    d3d_mark_state(dev, &dev->state.viewport, sizeof(dev->state.viewport));
    ++dev->ep.viewport;
    RETURN(S_OK, 3);
}
D3D_METHOD(Device, GetRenderTarget) {
    DEV; RETURN(d3d_write_ref(ARG32(2), ARG32(1) ? 0 : dev->target), 3);
}
D3D_METHOD(Device, SetDepthStencilSurface) {
    DEV;
    uint32_t object = ARG32(1);
    D3dSurface *s = d3d_surface(object);
    if (object && (!s || !s->image->format->depth)) {
        RETURN(D3D_INVALIDCALL, 2);
        return;
    }
    d3d_replace_ref(&dev->depth, object);
    dev->bindings_dirty = true;
    RETURN(S_OK, 2);
}
D3D_METHOD(Device, GetDepthStencilSurface) {
    DEV; RETURN(d3d_write_ref(ARG32(1), dev->depth), 2);
}
D3D_METHOD(Device, BeginScene) {
    DEV; RETURN(dev->scene ? D3D_INVALIDCALL : (dev->scene = true, S_OK), 1);
}
D3D_METHOD(Device, EndScene) {
    DEV; RETURN(dev->scene ? (dev->scene = false, S_OK) : D3D_INVALIDCALL, 1);
}

D3D_METHOD(Device, Clear) {
    DEV;
    RETURN(d3d_record_clear(dev, ARG32(1), ARG32(2), ARG32(3), ARG32(4), argf32(cpu, 5), ARG32(6)), 7);
}

static bool valid_transform(uint32_t i) { return i == 2 || i == 3 || (i >= 16 && i < 24) ||
                                               (i >= 256 && i < D3D_TRANSFORMS); }
D3D_METHOD(Device, SetTransform) {
    DEV;
    unsigned i = ARG32(1);
    uint32_t addr = ARG32(2);
    if (valid_transform(i) && addr) {
        const void *src = guest_ptr(addr);
        if (!dev->recording && memcmp(dev->state.transforms[i], src, 64) == 0) {
            RETURN(S_OK, 3);
            return;
        }
        memcpy(*EDIT(transforms[i]), src, 64);
        bump_transform_epoch(dev, i);
        RETURN(S_OK, 3);
    } else RETURN(D3D_INVALIDCALL, 3);
}
D3D_METHOD(Device, GetTransform) {
    DEV;
    unsigned i = ARG32(1);
    uint32_t addr = ARG32(2);
    if (valid_transform(i) && addr) {
        memcpy(guest_ptr(addr), dev->state.transforms[i], 64);
        RETURN(S_OK, 3);
    } else RETURN(D3D_INVALIDCALL, 3);
}
D3D_METHOD(Device, MultiplyTransform) {
    DEV;
    unsigned index = ARG32(1);
    uint32_t addr = ARG32(2);
    if (!valid_transform(index) || !addr) {
        RETURN(D3D_INVALIDCALL, 3);
        return;
    }
    float a[16], result[16];
    float *b = *EDIT(transforms[index]);
    memcpy(a, guest_ptr(addr), sizeof(a));
    for (unsigned r = 0; r < 4; ++r)
        for (unsigned c = 0; c < 4; ++c) {
            float value = 0;
            for (unsigned k = 0; k < 4; ++k) value += a[r * 4 + k] * b[k * 4 + c];
            result[r * 4 + c] = value;
        }
    memcpy(b, result, sizeof(result));
    bump_transform_epoch(dev, index);
    RETURN(S_OK, 3);
}
D3D_METHOD(Device, SetViewport) {
    DEV;
    D3dSurface *target = d3d_surface(dev->target);
    D3dViewport v;
    if (!ARG32(1) || !target) { RETURN(D3D_INVALIDCALL, 2); return; }
    memcpy(&v, guest_ptr(ARG32(1)), sizeof(v));
    const D3dLevel *s = d3d_subresource(target->image, target->face, target->level);
    if (!v.width || !v.height || (uint64_t)v.x + v.width > s->width ||
        (uint64_t)v.y + v.height > s->height) { RETURN(D3D_INVALIDCALL, 2); return; }
    *EDIT(viewport) = v;
    if (!dev->recording) ++dev->ep.viewport;
    RETURN(S_OK, 2);
}

#define STRUCT_GET(method, member) \
    D3D_METHOD(Device, method) { DEV; uint32_t addr = ARG32(1); \
        if (addr) memcpy(guest_ptr(addr), &dev->state.member, sizeof(dev->state.member)); \
        RETURN(addr ? S_OK : D3D_INVALIDCALL, 2); }
#define STRUCT_SET(method, member) \
    D3D_METHOD(Device, method) { DEV; uint32_t addr = ARG32(1); \
        if (addr) memcpy(EDIT(member), guest_ptr(addr), sizeof(dev->state.member)); \
        RETURN(addr ? S_OK : D3D_INVALIDCALL, 2); }
STRUCT_GET(GetViewport, viewport)
D3D_METHOD(Device, SetMaterial) {
    DEV; uint32_t addr = ARG32(1);
    if (addr) {
        const void *src = guest_ptr(addr);
        if (!dev->recording && memcmp(&dev->state.material, src, sizeof(dev->state.material)) == 0) {
            RETURN(S_OK, 2);
            return;
        }
        memcpy(EDIT(material), src, sizeof(dev->state.material));
        if (!dev->recording) ++dev->ep.material;
    }
    RETURN(addr ? S_OK : D3D_INVALIDCALL, 2);
}
STRUCT_GET(GetMaterial, material)
STRUCT_SET(SetClipStatus, clip_status)
STRUCT_GET(GetClipStatus, clip_status)
STRUCT_SET(SetScissorRect, scissor)
STRUCT_GET(GetScissorRect, scissor)

D3D_METHOD(Device, SetLight) {
    DEV;
    unsigned i = ARG32(1);
    if (i >= D3D_LIGHTS || !ARG32(2)) { RETURN(D3D_INVALIDCALL, 3); return; }
    memcpy(EDIT(lights[i]), guest_ptr(ARG32(2)), sizeof(D3dLight));
    *EDIT(light_set[i]) = true;
    if (!dev->recording) ++dev->ep.lights;
    RETURN(S_OK, 3);
}
D3D_METHOD(Device, GetLight) {
    DEV;
    unsigned i = ARG32(1);
    if (i >= D3D_LIGHTS || !ARG32(2) || !dev->state.light_set[i]) { RETURN(D3D_INVALIDCALL, 3); return; }
    memcpy(guest_ptr(ARG32(2)), &dev->state.lights[i], sizeof(D3dLight));
    RETURN(S_OK, 3);
}
D3D_METHOD(Device, LightEnable) {
    DEV;
    unsigned i = ARG32(1);
    if (i >= D3D_LIGHTS) { RETURN(D3D_INVALIDCALL, 3); return; }
    D3dLight *light = EDIT(lights[i]);
    bool *set = EDIT(light_set[i]);
    if (!*set) {
        *light = (D3dLight){ .type = 3, .diffuse = {1, 1, 1, 0}, .direction = {0, 0, 1} };
        *set = true;
    }
    *EDIT(light_enabled[i]) = ARG32(2) != 0;
    if (!dev->recording) ++dev->ep.lights;
    RETURN(S_OK, 3);
}
D3D_METHOD(Device, GetLightEnable) {
    DEV;
    unsigned i = ARG32(1);
    if (i >= D3D_LIGHTS || !ARG32(2) || !dev->state.light_set[i]) { RETURN(D3D_INVALIDCALL, 3); return; }
    recomp_write32(ARG32(2), dev->state.light_enabled[i] ? 128 : 0);
    RETURN(S_OK, 3);
}
D3D_METHOD(Device, SetClipPlane) {
    DEV;
    unsigned i = ARG32(1);
    if (i >= ARRAY_COUNT(dev->state.clip) || !ARG32(2)) { RETURN(D3D_INVALIDCALL, 3); return; }
    memcpy(EDIT(clip[i]), guest_ptr(ARG32(2)), 16);
    if (!dev->recording) ++dev->ep.clip;
    RETURN(S_OK, 3);
}
D3D_METHOD(Device, GetClipPlane) {
    DEV;
    unsigned i = ARG32(1);
    if (i >= ARRAY_COUNT(dev->state.clip) || !ARG32(2)) { RETURN(D3D_INVALIDCALL, 3); return; }
    memcpy(guest_ptr(ARG32(2)), dev->state.clip[i], 16);
    RETURN(S_OK, 3);
}
D3D_METHOD(Device, SetRenderState) {
    DEV;
    unsigned i = ARG32(1);
    if (i >= ARRAY_COUNT(dev->state.rs)) { RETURN(D3D_INVALIDCALL, 3); return; }
    uint32_t val = ARG32(2);
    if (!dev->recording && dev->state.rs[i] == val) { RETURN(S_OK, 3); return; }
    uint32_t *slot = EDIT(rs[i]);
    if (*slot != val) {
        *slot = val;
        if (!dev->recording) {
            if (i == 34 || i == 36 || i == 37 || i == 38) ++dev->ep.fog;
            else if (i == 24 || i == 60 || i == 139 || i == 154) ++dev->ep.rs_misc;
        }
    }
    RETURN(S_OK, 3);
}
D3D_METHOD(Device, GetRenderState) {
    DEV;
    unsigned i = ARG32(1);
    if (i >= ARRAY_COUNT(dev->state.rs) || !ARG32(2)) { RETURN(D3D_INVALIDCALL, 3); return; }
    recomp_write32(ARG32(2), dev->state.rs[i]);
    RETURN(S_OK, 3);
}

static void destroy_block(void *arg, uint32_t object) {
    D3dBlock *block = arg;
    (void)object;
    state_refs(&block->values, NULL, NULL);
    free(block);
}

static uint32_t create_block(D3dDevice *dev, unsigned type) {
    D3dBlock *block = calloc(1, sizeof(*block));
    if (!block) return 0;
    block->device = dev->self;
    state_refs(&block->values, &dev->state, NULL);
    block->values = dev->state;
    if (type == 1) memset(block->selected, 1, sizeof(block->selected));
#define SELECT(field) memset(block->selected + offsetof(D3dState, field), 1, sizeof(block->values.field))
    if (type == 2) {
        SELECT(rs); SELECT(tss); SELECT(sampler); SELECT(textures);
        SELECT(ps); SELECT(pf); SELECT(pi); SELECT(pb);
    }
    if (type == 3) {
        SELECT(rs); SELECT(fvf); SELECT(declaration); SELECT(streams); SELECT(indices);
        SELECT(transforms); SELECT(viewport); SELECT(material); SELECT(lights);
        SELECT(light_set); SELECT(light_enabled); SELECT(clip); SELECT(clip_status);
        SELECT(vs); SELECT(vf); SELECT(vi); SELECT(vb);
    }
#undef SELECT
    uint32_t object = com_new(&block_class, block);
    if (!object) destroy_block(block, 0);
    return object;
}

D3D_METHOD(Device, CreateStateBlock) {
    DEV;
    uint32_t type = ARG32(1), out = ARG32(2);
    if (dev->recording || !out || !type || type > 3) { RETURN(D3D_INVALIDCALL, 3); return; }
    uint32_t object = create_block(dev, type);
    recomp_write32(out, object);
    RETURN(object ? S_OK : E_OUTOFMEMORY, 3);
}
D3D_METHOD(Device, BeginStateBlock) {
    DEV;
    if (dev->recording) { RETURN(D3D_INVALIDCALL, 1); return; }
    dev->recording = create_block(dev, 0);
    RETURN(dev->recording ? S_OK : E_OUTOFMEMORY, 1);
}
D3D_METHOD(Device, EndStateBlock) {
    DEV;
    uint32_t out = ARG32(1);
    if (!dev->recording || !out) { RETURN(D3D_INVALIDCALL, 2); return; }
    recomp_write32(out, dev->recording);
    dev->recording = 0;
    RETURN(S_OK, 2);
}
D3D_METHOD(StateBlock, GetDevice) {
    D3dBlock *block = com_impl(ARG32(0), &block_class);
    RETURN(d3d_write_ref(ARG32(1), block->device), 2);
}
D3D_METHOD(StateBlock, Capture) {
    D3dBlock *block = com_impl(ARG32(0), &block_class);
    D3dDevice *dev = d3d_device(block->device);
    if (dev && !dev->recording) copy_selected(&block->values, &dev->state, block->selected);
    RETURN(dev && !dev->recording ? S_OK : D3D_INVALIDCALL, 1);
}
D3D_METHOD(StateBlock, Apply) {
    D3dBlock *block = com_impl(ARG32(0), &block_class);
    D3dDevice *dev = d3d_device(block->device);
    if (dev && !dev->recording) {
        d3d_mark_selected(dev, &block->values, block->selected);
        copy_selected(&dev->state, &block->values, block->selected);
        bump_all_epochs(dev);
    }
    RETURN(dev && !dev->recording ? S_OK : D3D_INVALIDCALL, 1);
}

D3D_METHOD(Device, GetTexture) {
    DEV;
    uint32_t i = ARG32(1);
    RETURN(i < D3D_STAGES ? write_binding(ARG32(2), dev->state.textures[i]) : D3D_INVALIDCALL, 3);
}
D3D_METHOD(Device, SetTexture) {
    DEV;
    unsigned i = ARG32(1);
    uint32_t object = ARG32(2);
    if (i >= D3D_STAGES) { RETURN(D3D_INVALIDCALL, 3); return; }
    if (!dev->recording && dev->state.textures[i] == object) { RETURN(S_OK, 3); return; }
    if (object && !d3d_texture(object)) { RETURN(D3D_INVALIDCALL, 3); return; }
    d3d_replace_ref(EDIT(textures[i]), object);
    RETURN(S_OK, 3);
}

#define STAGE_ACCESSOR(method, member, limit, setter, epoch_field, watch_cond) \
    D3D_METHOD(Device, method) { \
        DEV; unsigned i = ARG32(1), j = ARG32(2); uint32_t value = ARG32(3); \
        if (i >= D3D_STAGES || j >= (limit) || (!(setter) && !value)) { \
            RETURN(D3D_INVALIDCALL, 4); return; \
        } \
        if (setter) { \
            if (!dev->recording && dev->state.member[i][j] == value) { RETURN(S_OK, 4); return; } \
            uint32_t *slot = EDIT(member[i][j]); \
            if (*slot != value) { \
                *slot = value; \
                if (!dev->recording && (watch_cond)) ++dev->epoch_field; \
            } \
        } else recomp_write32(value, dev->state.member[i][j]); \
        RETURN(S_OK, 4); \
    }
STAGE_ACCESSOR(GetTextureStageState, tss, 33, false, ep.tss_const, false)
STAGE_ACCESSOR(SetTextureStageState, tss, 33, true, ep.tss_const, j == 32u)
STAGE_ACCESSOR(GetSamplerState, sampler, 14, false, ep.sampler_misc, false)
STAGE_ACCESSOR(SetSamplerState, sampler, 14, true, ep.sampler_misc, j == 4u || j == 8u)

// The guest clears its unused stages on every mesh. Check the live D3D
// state once under its normal lock. Recording and custom vtables still need
// the actual calls even if the values currently match.
bool recomp_native_stage_idle(uint32_t device, uint32_t stage) {
    if (!device || stage >= D3D_STAGES || recomp_trace_imports) return false;
    static uint32_t cached_set_tex_thunk;
    static uint32_t cached_set_tss_thunk;
    d3d_lock_acquire();
    uint32_t table = recomp_read32(device);
    D3dDevice *dev = (table && table == d3d_device_class.vtable) ? d3d_device(device) : NULL;
    bool idle = false;
    if (dev && !dev->recording && !dev->state.textures[stage] &&
        dev->state.tss[stage][1] == 1 && dev->state.tss[stage][4] == 1) {
        uint32_t t65 = recomp_read32(table + 65 * 4);
        uint32_t t67 = recomp_read32(table + 67 * 4);
        if (__builtin_expect(t65 == cached_set_tex_thunk && t67 == cached_set_tss_thunk && t65 != 0, 1)) {
            idle = true;
        } else if (recomp_host_lookup(t65) == Device_SetTexture &&
                   recomp_host_lookup(t67) == Device_SetTextureStageState) {
            cached_set_tex_thunk = t65;
            cached_set_tss_thunk = t67;
            idle = true;
        }
    }
    d3d_lock_release();
    return idle;
}

D3D_METHOD(Device, ValidateDevice) {
    uint32_t out = ARG32(1);
    if (out) recomp_write32(out, 1);
    RETURN(out ? S_OK : D3D_INVALIDCALL, 2);
}
D3D_UNSUPPORTED(Device, SetPaletteEntries, 3)
D3D_UNSUPPORTED(Device, GetPaletteEntries, 3)
D3D_METHOD(Device, SetCurrentTexturePalette) { DEV; *EDIT(palette) = ARG32(1); RETURN(S_OK, 2); }
D3D_METHOD(Device, GetCurrentTexturePalette) {
    DEV;
    if (ARG32(1)) recomp_write32(ARG32(1), dev->state.palette);
    RETURN(ARG32(1) ? S_OK : D3D_INVALIDCALL, 2);
}
D3D_METHOD(Device, SetSoftwareVertexProcessing) { DEV; *EDIT(software_vp) = ARG32(1) != 0; RETURN(S_OK, 2); }
D3D_METHOD(Device, GetSoftwareVertexProcessing) { DEV; RETURN(dev->state.software_vp, 1); }
D3D_METHOD(Device, SetNPatchMode) {
    DEV;
    float value = argf32(cpu, 1);
    if (value > 1.0f) { RETURN(D3D_NOTAVAILABLE, 2); return; }
    *EDIT(npatch) = value;
    RETURN(S_OK, 2);
}
D3D_METHOD(Device, GetNPatchMode) {
    DEV;
    cpu->st_top = (uint8_t)((cpu->st_top - 1) & 7);
    cpu->st[cpu->st_top] = dev->state.npatch;
    return_stdcall_void(cpu, 1);
}

D3D_METHOD(Device, DrawPrimitive) {
    DEV; RETURN(d3d_record_draw(dev, ARG32(1), ARG32(3), 0, ARG32(2), 0, 0, 0, 0, 0, 0, false), 4);
}
D3D_METHOD(Device, DrawIndexedPrimitive) {
    DEV; RETURN(d3d_record_draw(dev, ARG32(1), ARG32(6), (int32_t)ARG32(2), ARG32(5),
                                ARG32(3), ARG32(4), 0, 0, 0, 0, true), 7);
}
// D3D9 unbinds stream 0 (and the index buffer) after a UP draw.
static void unbind_up(D3dDevice *dev, bool indices) {
    if (dev->state.streams[0].object) {
        d3d_replace_ref(&dev->state.streams[0].object, 0);
        d3d_mark_state(dev, &dev->state.streams[0].object, sizeof(dev->state.streams[0].object));
    }
    if (!indices || !dev->state.indices) return;
    d3d_replace_ref(&dev->state.indices, 0);
    d3d_mark_state(dev, &dev->state.indices, sizeof(dev->state.indices));
}
D3D_METHOD(Device, DrawPrimitiveUP) {
    DEV;
    uint32_t result = d3d_record_draw(dev, ARG32(1), ARG32(2), 0, 0, 0, 0, ARG32(3),
                                      ARG32(4), 0, 0, false);
    unbind_up(dev, false);
    RETURN(result, 5);
}
D3D_METHOD(Device, DrawIndexedPrimitiveUP) {
    DEV;
    uint32_t result = d3d_record_draw(dev, ARG32(1), ARG32(4), 0, 0, ARG32(2), ARG32(3), ARG32(7),
                                      ARG32(8), ARG32(5), ARG32(6), true);
    unbind_up(dev, true);
    RETURN(result, 9);
}

// Direct fast paths for the game's SEH-wrapped D3D9 draw helpers (0x67fa15,
// 0x67fa71, 0x67fabf). Skipping _setjmp + guest __SEH_prolog4 + vtable lookup
// cuts ~900 setjmp frames/sec on heavy scenes while staying 100% faithful.
static inline D3dDevice *fast_draw_device(uint32_t device, unsigned slot,
                                          RecompFn expected_fn, uint32_t *cached_thunk) {
    uint32_t table = recomp_read32(device);
    if (__builtin_expect(!table || table != d3d_device_class.vtable, 0)) return NULL;
    uint32_t thunk = recomp_read32(table + slot * 4u);
    if (__builtin_expect(thunk != *cached_thunk || !thunk, 0)) {
        if (recomp_host_lookup(thunk) != expected_fn) return NULL;
        *cached_thunk = thunk;
    }
    return d3d_device(device);
}

bool recomp_native_draw_indexed_up(Cpu *cpu) {
    uint32_t device = cpu->ecx;
    if (__builtin_expect(!device || recomp_trace_imports, 0)) return false;
    static uint32_t cached_thunk;
    d3d_lock_acquire();
    D3dDevice *dev = fast_draw_device(device, 84u, Device_DrawIndexedPrimitiveUP, &cached_thunk);
    if (__builtin_expect(!dev, 0)) {
        d3d_lock_release();
        return false;
    }
    uint32_t num_vertices = recomp_read32(cpu->esp + 0x08u);
    uint32_t prim_count   = recomp_read32(cpu->esp + 0x0cu);
    uint32_t up_indices   = recomp_read32(cpu->esp + 0x10u);
    uint32_t up_data      = recomp_read32(cpu->esp + 0x18u);
    uint32_t up_stride    = recomp_read32(cpu->esp + 0x1cu);
    uint32_t hr = d3d_record_draw(dev, 4u, prim_count, 0, 0, 0, num_vertices,
                                  up_data, up_stride, up_indices, 101u, true);
    unbind_up(dev, true);
    d3d_lock_release();
    cpu->eax = hr;
    cpu->esp += 4u;
    return true;
}

bool recomp_native_draw_primitive(Cpu *cpu) {
    uint32_t device = cpu->ecx;
    if (__builtin_expect(!device || recomp_trace_imports, 0)) return false;
    static uint32_t cached_thunk;
    d3d_lock_acquire();
    D3dDevice *dev = fast_draw_device(device, 81u, Device_DrawPrimitive, &cached_thunk);
    if (__builtin_expect(!dev, 0)) {
        d3d_lock_release();
        return false;
    }
    uint32_t prim_type    = cpu->edx;
    uint32_t start_vertex = recomp_read32(cpu->esp + 0x04u);
    uint32_t prim_count   = recomp_read32(cpu->esp + 0x08u);
    uint32_t hr = d3d_record_draw(dev, prim_type, prim_count, 0, start_vertex,
                                  0, 0, 0, 0, 0, 0, false);
    d3d_lock_release();
    cpu->eax = hr;
    cpu->esp += 4u;
    return true;
}

bool recomp_native_draw_indexed(Cpu *cpu) {
    uint32_t device = cpu->ecx;
    if (__builtin_expect(!device || recomp_trace_imports, 0)) return false;
    static uint32_t cached_thunk;
    d3d_lock_acquire();
    D3dDevice *dev = fast_draw_device(device, 82u, Device_DrawIndexedPrimitive, &cached_thunk);
    if (__builtin_expect(!dev, 0)) {
        d3d_lock_release();
        return false;
    }
    uint32_t num_vertices = recomp_read32(cpu->esp + 0x0cu);
    uint32_t start_index  = recomp_read32(cpu->esp + 0x10u);
    uint32_t prim_count   = recomp_read32(cpu->esp + 0x14u);
    uint32_t hr = d3d_record_draw(dev, 4u, prim_count, 0, start_index, 0,
                                  num_vertices, 0, 0, 0, 0, true);
    d3d_lock_release();
    cpu->eax = hr;
    cpu->esp += 4u;
    return true;
}
D3D_UNSUPPORTED(Device, ProcessVertices, 7)
D3D_METHOD(Device, CreateVertexDeclaration) {
    RETURN(d3d_new_declaration(ARG32(0), ARG32(1), ARG32(2)), 3);
}
D3D_METHOD(Device, SetVertexDeclaration) {
    DEV;
    uint32_t object = ARG32(1);
    if (!dev->recording && dev->state.declaration == object && dev->state.fvf == 0) {
        RETURN(S_OK, 2);
        return;
    }
    if (object && !com_impl(object, &d3d_decl_class)) { RETURN(D3D_INVALIDCALL, 2); return; }
    d3d_replace_ref(EDIT(declaration), object);
    *EDIT(fvf) = 0;
    RETURN(S_OK, 2);
}
D3D_METHOD(Device, GetVertexDeclaration) {
    DEV; RETURN(write_binding(ARG32(1), dev->state.declaration), 2);
}
D3D_METHOD(Device, SetFVF) {
    DEV;
    uint32_t fvf = ARG32(1);
    if (!dev->recording && dev->state.fvf == fvf && dev->state.declaration == 0) {
        RETURN(S_OK, 2);
        return;
    }
    *EDIT(fvf) = fvf;
    d3d_replace_ref(EDIT(declaration), 0);
    RETURN(S_OK, 2);
}
D3D_METHOD(Device, GetFVF) {
    DEV;
    if (ARG32(1)) recomp_write32(ARG32(1), dev->state.fvf);
    RETURN(ARG32(1) ? S_OK : D3D_INVALIDCALL, 2);
}
D3D_METHOD(Device, CreateVertexShader) { RETURN(d3d_new_shader(ARG32(0), false, ARG32(1), ARG32(2)), 3); }
D3D_METHOD(Device, CreatePixelShader) { RETURN(d3d_new_shader(ARG32(0), true, ARG32(1), ARG32(2)), 3); }

#define SHADER_BINDING(kind, member, cls) \
    D3D_METHOD(Device, Set##kind##Shader) { \
        DEV; uint32_t object = ARG32(1); \
        if (object && !com_impl(object, &cls)) { RETURN(D3D_INVALIDCALL, 2); return; } \
        d3d_replace_ref(EDIT(member), object); RETURN(S_OK, 2); \
    } \
    D3D_METHOD(Device, Get##kind##Shader) { DEV; RETURN(write_binding(ARG32(1), dev->state.member), 2); }
SHADER_BINDING(Vertex, vs, d3d_vs_class)
SHADER_BINDING(Pixel, ps, d3d_ps_class)

#define CONSTANT_ACCESSOR(method, member, setter) \
    D3D_METHOD(Device, method) { \
        DEV; uint32_t start = ARG32(1), addr = ARG32(2), count = ARG32(3); \
        if (start > ARRAY_COUNT(dev->state.member) || count > ARRAY_COUNT(dev->state.member) - start || \
            (count && !addr)) { RETURN(D3D_INVALIDCALL, 4); return; } \
        size_t size = count * sizeof(dev->state.member[0]); \
        if (count && (setter)) memcpy(state_edit(dev, &dev->state.member[start], size), guest_ptr(addr), size); \
        if (count && !(setter)) memcpy(guest_ptr(addr), &dev->state.member[start], size); \
        RETURN(S_OK, 4); \
    }
CONSTANT_ACCESSOR(SetVertexShaderConstantF, vf, true)
CONSTANT_ACCESSOR(GetVertexShaderConstantF, vf, false)
CONSTANT_ACCESSOR(SetVertexShaderConstantI, vi, true)
CONSTANT_ACCESSOR(GetVertexShaderConstantI, vi, false)
CONSTANT_ACCESSOR(SetVertexShaderConstantB, vb, true)
CONSTANT_ACCESSOR(GetVertexShaderConstantB, vb, false)
CONSTANT_ACCESSOR(SetPixelShaderConstantF, pf, true)
CONSTANT_ACCESSOR(GetPixelShaderConstantF, pf, false)
CONSTANT_ACCESSOR(SetPixelShaderConstantI, pi, true)
CONSTANT_ACCESSOR(GetPixelShaderConstantI, pi, false)
CONSTANT_ACCESSOR(SetPixelShaderConstantB, pb, true)
CONSTANT_ACCESSOR(GetPixelShaderConstantB, pb, false)

D3D_METHOD(Device, SetStreamSource) {
    DEV;
    unsigned i = ARG32(1);
    uint32_t object = ARG32(2), offset = ARG32(3), stride = ARG32(4);
    if (i >= D3D_STREAMS) { RETURN(D3D_INVALIDCALL, 5); return; }
    if (!dev->recording && dev->state.streams[i].object == object &&
        dev->state.streams[i].offset == offset && dev->state.streams[i].stride == stride) {
        RETURN(S_OK, 5);
        return;
    }
    D3dBuffer *buffer = object ? d3d_buffer(object, false) : NULL;
    if (object && (!buffer || offset >= buffer->length || stride > 2048)) {
        RETURN(D3D_INVALIDCALL, 5);
        return;
    }
    d3d_replace_ref(EDIT(streams[i].object), object);
    *EDIT(streams[i].offset) = offset;
    *EDIT(streams[i].stride) = stride;
    RETURN(S_OK, 5);
}
D3D_METHOD(Device, GetStreamSource) {
    DEV;
    unsigned i = ARG32(1);
    if (i >= D3D_STREAMS || !ARG32(2) || !ARG32(3) || !ARG32(4)) { RETURN(D3D_INVALIDCALL, 5); return; }
    D3dStream *s = &dev->state.streams[i];
    recomp_write32(ARG32(3), s->offset);
    recomp_write32(ARG32(4), s->stride);
    RETURN(write_binding(ARG32(2), s->object), 5);
}
D3D_METHOD(Device, SetStreamSourceFreq) {
    DEV;
    unsigned i = ARG32(1);
    if (i >= D3D_STREAMS || ARG32(2) != 1) { RETURN(D3D_NOTAVAILABLE, 3); return; }
    *EDIT(streams[i].frequency) = 1;
    RETURN(S_OK, 3);
}
D3D_METHOD(Device, GetStreamSourceFreq) {
    DEV;
    unsigned i = ARG32(1);
    if (i >= D3D_STREAMS || !ARG32(2)) { RETURN(D3D_INVALIDCALL, 3); return; }
    recomp_write32(ARG32(2), dev->state.streams[i].frequency);
    RETURN(S_OK, 3);
}
D3D_METHOD(Device, SetIndices) {
    DEV;
    uint32_t object = ARG32(1);
    if (!dev->recording && dev->state.indices == object) { RETURN(S_OK, 2); return; }
    if (object && !d3d_buffer(object, true)) { RETURN(D3D_INVALIDCALL, 2); return; }
    d3d_replace_ref(EDIT(indices), object);
    RETURN(S_OK, 2);
}
D3D_METHOD(Device, GetIndices) { DEV; RETURN(write_binding(ARG32(1), dev->state.indices), 2); }
D3D_UNSUPPORTED(Device, DrawRectPatch, 4)
D3D_UNSUPPORTED(Device, DrawTriPatch, 4)
D3D_UNSUPPORTED(Device, DeletePatch, 2)
D3D_METHOD(Device, CreateQuery) { RETURN(d3d_new_query(ARG32(0), ARG32(1), ARG32(2)), 3); }
D3D_UNSUPPORTED(Device, SetConvolutionMonoKernel, 5)
D3D_UNSUPPORTED(Device, ComposeRects, 9)
D3D_METHOD(Device, PresentEx) {
    DEV; RETURN(d3d_record_present(dev, dev->swapchain, ARG32(1), ARG32(2)), 6);
}
D3D_METHOD(Device, GetGPUThreadPriority) {
    DEV;
    if (ARG32(1)) recomp_write32(ARG32(1), dev->gpu_priority);
    RETURN(ARG32(1) ? S_OK : D3D_INVALIDCALL, 2);
}
D3D_METHOD(Device, SetGPUThreadPriority) {
    DEV;
    int32_t priority = ARG32(1);
    if (priority < -7 || priority > 7) { RETURN(D3D_INVALIDCALL, 2); return; }
    dev->gpu_priority = priority;
    RETURN(S_OK, 2);
}
D3D_UNSUPPORTED(Device, WaitForVBlank, 2)
D3D_METHOD(Device, CheckResourceResidency) {
    uint32_t list = ARG32(1), count = ARG32(2);
    if (count && !list) { RETURN(D3D_INVALIDCALL, 3); return; }
    for (unsigned i = 0; i < count; ++i) {
        if (!com_class_of(recomp_read32(list + i * 4))) { RETURN(D3D_INVALIDCALL, 3); return; }
    }
    RETURN(S_OK, 3);
}
D3D_METHOD(Device, SetMaximumFrameLatency) {
    DEV;
    if (ARG32(1) > 20) { RETURN(D3D_INVALIDCALL, 2); return; }
    dev->frame_latency = ARG32(1);
    RETURN(S_OK, 2);
}
D3D_METHOD(Device, GetMaximumFrameLatency) {
    DEV;
    if (ARG32(1)) recomp_write32(ARG32(1), dev->frame_latency ? dev->frame_latency : 3);
    RETURN(ARG32(1) ? S_OK : D3D_INVALIDCALL, 2);
}
D3D_METHOD(Device, CheckDeviceState) { RETURN(S_OK, 2); }
D3D_METHOD(Device, CreateRenderTargetEx) {
    RETURN(create_surface(cpu, ARG32(7), D3D_USAGE_TARGET | ARG32(9), D3D_POOL_DEFAULT, ARG32(4)), 10);
}
D3D_METHOD(Device, CreateOffscreenPlainSurfaceEx) {
    RETURN(create_surface(cpu, ARG32(5), ARG32(7), ARG32(4), 0), 8);
}
D3D_METHOD(Device, CreateDepthStencilSurfaceEx) {
    RETURN(create_surface(cpu, ARG32(7), D3D_USAGE_DEPTH | ARG32(9), D3D_POOL_DEFAULT, ARG32(4)), 10);
}
D3D_GPU_METHOD(Device, ResetEx, 3) { DEV; RETURN(reset_device(dev, ARG32(1), false), 3); }
D3D_METHOD(Device, GetDisplayModeEx) {
    DEV;
    if (ARG32(1) || !ARG32(2)) { RETURN(D3D_INVALIDCALL, 4); return; }
    d3d_mode(ARG32(2), dev->params.width, dev->params.height, dev->params.format, true);
    if (ARG32(3)) recomp_write32(ARG32(3), 1);
    RETURN(S_OK, 4);
}

GUID_D3D(iid_device, 0xd0223b96, 0xbf7a, 0x43fd, 0x92,0xbd,0xa4,0x3b,0x0d,0x82,0xb9,0xeb);
GUID_D3D(iid_device_ex, 0xb18b10ce, 0x2649, 0x405a, 0x87,0x0f,0x95,0xf7,0x77,0xd4,0x31,0x3a);
GUID_D3D(iid_block, 0xb07c4fe5, 0x310d, 0x4ba8, 0xa2,0x3c,0x4f,0x0f,0x20,0x6f,0x21,0x8b);

static const RecompFn device_slots[] = {
    D3D_IUNKNOWN, Device_TestCooperativeLevel, Device_GetAvailableTextureMem,
    Device_EvictManagedResources, Device_GetDirect3D, Device_GetDeviceCaps, Device_GetDisplayMode,
    Device_GetCreationParameters, Device_SetCursorProperties, Device_SetCursorPosition, Device_ShowCursor,
    Device_CreateAdditionalSwapChain, Device_GetSwapChain, Device_GetNumberOfSwapChains, Device_Reset,
    Device_Present, Device_GetBackBuffer, Device_GetRasterStatus, Device_SetDialogBoxMode,
    Device_SetGammaRamp, Device_GetGammaRamp, Device_CreateTexture, Device_CreateVolumeTexture,
    Device_CreateCubeTexture, Device_CreateVertexBuffer, Device_CreateIndexBuffer,
    Device_CreateRenderTarget, Device_CreateDepthStencilSurface, Device_UpdateSurface,
    Device_UpdateTexture, Device_GetRenderTargetData, Device_GetFrontBufferData, Device_StretchRect,
    Device_ColorFill, Device_CreateOffscreenPlainSurface, Device_SetRenderTarget, Device_GetRenderTarget,
    Device_SetDepthStencilSurface, Device_GetDepthStencilSurface, Device_BeginScene, Device_EndScene,
    Device_Clear, Device_SetTransform, Device_GetTransform, Device_MultiplyTransform,
    Device_SetViewport, Device_GetViewport, Device_SetMaterial, Device_GetMaterial, Device_SetLight,
    Device_GetLight, Device_LightEnable, Device_GetLightEnable, Device_SetClipPlane, Device_GetClipPlane,
    Device_SetRenderState, Device_GetRenderState, Device_CreateStateBlock, Device_BeginStateBlock,
    Device_EndStateBlock, Device_SetClipStatus, Device_GetClipStatus, Device_GetTexture,
    Device_SetTexture, Device_GetTextureStageState, Device_SetTextureStageState, Device_GetSamplerState,
    Device_SetSamplerState, Device_ValidateDevice, Device_SetPaletteEntries, Device_GetPaletteEntries,
    Device_SetCurrentTexturePalette, Device_GetCurrentTexturePalette, Device_SetScissorRect,
    Device_GetScissorRect, Device_SetSoftwareVertexProcessing, Device_GetSoftwareVertexProcessing,
    Device_SetNPatchMode, Device_GetNPatchMode, Device_DrawPrimitive, Device_DrawIndexedPrimitive,
    Device_DrawPrimitiveUP, Device_DrawIndexedPrimitiveUP, Device_ProcessVertices,
    Device_CreateVertexDeclaration, Device_SetVertexDeclaration, Device_GetVertexDeclaration,
    Device_SetFVF, Device_GetFVF, Device_CreateVertexShader, Device_SetVertexShader,
    Device_GetVertexShader, Device_SetVertexShaderConstantF, Device_GetVertexShaderConstantF,
    Device_SetVertexShaderConstantI, Device_GetVertexShaderConstantI, Device_SetVertexShaderConstantB,
    Device_GetVertexShaderConstantB, Device_SetStreamSource, Device_GetStreamSource,
    Device_SetStreamSourceFreq, Device_GetStreamSourceFreq, Device_SetIndices, Device_GetIndices,
    Device_CreatePixelShader, Device_SetPixelShader, Device_GetPixelShader, Device_SetPixelShaderConstantF,
    Device_GetPixelShaderConstantF, Device_SetPixelShaderConstantI, Device_GetPixelShaderConstantI,
    Device_SetPixelShaderConstantB, Device_GetPixelShaderConstantB, Device_DrawRectPatch,
    Device_DrawTriPatch, Device_DeletePatch, Device_CreateQuery,
    // IDirect3DDevice9Ex tail (slots 119–133).
    Device_SetConvolutionMonoKernel, Device_ComposeRects, Device_PresentEx, Device_GetGPUThreadPriority,
    Device_SetGPUThreadPriority, Device_WaitForVBlank, Device_CheckResourceResidency,
    Device_SetMaximumFrameLatency, Device_GetMaximumFrameLatency, Device_CheckDeviceState,
    Device_CreateRenderTargetEx, Device_CreateOffscreenPlainSurfaceEx, Device_CreateDepthStencilSurfaceEx,
    Device_ResetEx, Device_GetDisplayModeEx
};
_Static_assert(ARRAY_COUNT(device_slots) == 134, "IDirect3DDevice9Ex ABI");
static const ComGuid *const device_iids[] = { &iid_device, &iid_device_ex, NULL };
ComClass d3d_device_class = {
    "IDirect3DDevice9Ex", device_slots, ARRAY_COUNT(device_slots), device_iids, destroy_device, 0
};
static const RecompFn block_slots[] = {
    D3D_IUNKNOWN, StateBlock_GetDevice, StateBlock_Capture, StateBlock_Apply
};
static const ComGuid *const block_iids[] = { &iid_block, NULL };
static ComClass block_class = {
    "IDirect3DStateBlock9", block_slots, ARRAY_COUNT(block_slots), block_iids, destroy_block, 0
};
