#ifndef RECOMP_D3D9_INTERNAL_H
#define RECOMP_D3D9_INTERNAL_H

#include "com.h"
#include "gles_platform.h"

#include <GLES3/gl3.h>
#ifdef RECOMP_PACKAGED_GPU
#include "gles_provider.h"
#endif
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>

#define D3D_INVALIDCALL 0x8876086cu
#define D3D_NOTAVAILABLE 0x8876086au
#define D3D_OUTOFVIDEOMEMORY 0x8876017cu
#define D3D_STILLDRAWING 0x8876021cu
#define D3D_OCCLUDED 0x08760878u
#define D3D_USAGE_TARGET 1u
#define D3D_USAGE_DEPTH 2u
#define D3D_USAGE_DYNAMIC 0x200u
#define D3D_USAGE_AUTOGEN 0x400u
#define D3D_POOL_DEFAULT 0u
#define D3D_POOL_SYSTEMMEM 2u
#define D3D_LOCK_READONLY 0x10u
#define D3D_LOCK_NOOVERWRITE 0x1000u
#define D3D_LOCK_DISCARD 0x2000u
#define D3D_A8R8G8B8 21u
#define D3D_X8R8G8B8 22u
#define D3D_A8B8G8R8 32u
#define D3D_STAGES 8
#define D3D_STREAMS 16
#define D3D_LIGHTS 8
#define D3D_TRANSFORMS 512
#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))

typedef struct D3dDevice D3dDevice;
typedef struct D3dPrograms D3dPrograms;
typedef struct D3dCompositor D3dCompositor;

typedef struct {
    uint32_t id;
    uint8_t bytes, block, depth, stencil;
    GLenum storage;
} D3dFormat;

typedef struct {
    int32_t left, top, right, bottom;
} D3dRect;

typedef struct {
    uint32_t x, y, width, height;
    float min_z, max_z;
} D3dViewport;

typedef struct {
    uint32_t width, height, format, count, samples, quality, swap, window;
    uint32_t windowed, auto_depth, depth_format, flags, refresh, interval;
} D3dPresent;

typedef struct {
    float diffuse[4], ambient[4], specular[4], emissive[4], power;
} D3dMaterial;

typedef struct {
    uint32_t type;
    float diffuse[4], specular[4], ambient[4], position[3], direction[3];
    float range, falloff, attenuation[3], theta, phi;
} D3dLight;

typedef struct {
    uint32_t width, height, depth, pitch, slice_pitch;
    uint8_t *shadow;
    uint32_t locked_ptr, lock_flags;
    uint32_t lock_x, lock_y, lock_z, lock_rows, lock_bytes, lock_slices;
    bool dirty, gpu_written;
} D3dLevel;

// Ownership with the asynchronous command stream: the guest (API) thread
// owns refs, owner, lod, filter, any_dirty and every level's shadow, lock and
// dirty/gpu_written fields; the GL thread owns name, bgra_storage, r_lod and
// uploaded_lod. Everything else is fixed at creation. The GL thread never
// reads a shadow on its own: uploads carry a copy of the data.
typedef struct {
    unsigned refs, levels, faces;
    uint32_t type, usage, pool, owner, lod, filter;
    const D3dFormat *format;
    GLuint name;
    GLenum target;
    bool any_dirty, bgra_storage;
    uint32_t uploaded_lod, r_lod;
    D3dLevel sub[];
} D3dImage;

typedef struct {
    uint32_t device, self, priority;
    D3dImage *image;
    unsigned face, level;
} D3dSurface;

// The GL thread owns name; the rest belongs to the guest thread or is fixed.
typedef struct {
    uint32_t device, priority, type, usage, format, pool, length, fvf;
    uint32_t data, lock_flags, lock_offset, lock_size;
    uint32_t dirty_begin, dirty_end;
    bool locked, discard, nooverwrite;
    GLuint name;
} D3dBuffer;

typedef struct {
    uint16_t stream, offset;
    uint8_t type, method, usage, index;
} D3dElement;

typedef struct {
    uint32_t device, count;
    D3dElement elements[65];
} D3dDeclaration;

typedef struct {
    uint32_t object, offset, stride, frequency;
} D3dStream;

typedef struct {
    uint32_t rs[256], tss[D3D_STAGES][33], sampler[D3D_STAGES][14];
    uint32_t textures[D3D_STAGES], indices, fvf, declaration, vs, ps;
    D3dStream streams[D3D_STREAMS];
    D3dViewport viewport;
    D3dRect scissor;
    float transforms[D3D_TRANSFORMS][16];
    D3dMaterial material;
    D3dLight lights[D3D_LIGHTS];
    bool light_set[D3D_LIGHTS], light_enabled[D3D_LIGHTS];
    float clip[6][4];
    uint32_t clip_status[2];
    uint32_t palette;
    bool software_vp;
    float npatch;
    uint32_t vf[256][4], vi[16][4], vb[16];
    uint32_t pf[224][4], pi[16][4], pb[16];
} D3dState;

typedef struct {
    uint32_t device_type, adapter, window, flags;
} D3dCreation;

// Change counters for groups of state that feed shader uniforms.
typedef struct {
    uint32_t world, view, proj, texmat;
    uint32_t viewport, material, lights, fog;
    uint32_t rs_misc, clip, tss_const, sampler_misc;
} D3dEpochs;

// Host objects behind the bound guest handles, resolved on the guest thread.
// A host object outlives every command recorded while it was bound: its
// final free is itself a command (see d3d9_stream.c).
typedef struct {
    D3dImage *textures[D3D_STAGES];
    D3dBuffer *streams[D3D_STREAMS];
    D3dBuffer *indices;
    const D3dDeclaration *decl;
    D3dSurface *target, *depth;
} D3dBindings;

#define D3D_BIND_SLOTS (D3D_STAGES + D3D_STREAMS + 4)
#define D3D_STATE_CHUNK 64u
#define D3D_STATE_CHUNKS ((sizeof(D3dState) + D3D_STATE_CHUNK - 1) / D3D_STATE_CHUNK)
#define D3D_STATE_WORDS ((D3D_STATE_CHUNKS + 63) / 64)

// One draw for the fixed-function executor. Vertex and index pointers refer
// to copies owned by the command, never to guest memory.
typedef struct {
    uint32_t type, primitives, start, minimum, vertices, up_stride, up_format;
    int32_t base;
    bool indexed, up;
    const uint8_t *up_vertices;  // DrawPrimitiveUP/DrawIndexedPrimitiveUP data
    const uint8_t *cpu_indices;  // UP indices, or a copy for a negative base
} D3dDrawCall;

typedef struct {
    GLuint name;
    // Capacity zero selects an exact-size upload. Otherwise next is the
    // first unused byte in the current GL data store.
    size_t capacity, next;
    // One coherent mapping split into three regions. The mutable name above
    // remains available for oversized uploads and while the GPU is behind.
    GLuint persistent_name, bound_name;
    uint8_t *mapped;
    GLsync fences[3];
    // Regions left during this frame; they get a fence at the next present.
    unsigned region, unfenced;
    size_t cursor;
    bool mapping_failed;
} D3dUploadStream;

void d3d_destroy_upload_stream(D3dUploadStream *stream);
// GL thread, once per frame before the final blit: fences filled UP regions.
void d3d_fence_upload_streams(D3dDevice *dev);

struct D3dDevice {
    uint32_t self, parent, swapchain, target, depth;
    D3dCreation creation;
    D3dPresent params;
    // API state, owned by the guest thread. Changes reach the GL thread's
    // copy (rstate) in 64-byte chunks recorded in state_dirty.
    D3dState state;
    bool scene;
    uint64_t frame;
    D3dEpochs ep, sent_ep;
    uint64_t state_dirty[D3D_STATE_WORDS];
    uint32_t state_dirty_mask;
    bool bindings_dirty;
    bool bind_unsent;
    D3dBindings bind, sent_bind;
    uint32_t bind_handles[D3D_BIND_SLOTS];
    uint32_t bind_serial;
    uint32_t presents;
    _Atomic uint32_t present_status;
    // GL thread copies of the API state.
    D3dState rstate;
    D3dEpochs rep;
    D3dBindings rbind;
    uint32_t recording;
    int32_t gpu_priority;
    uint32_t frame_latency;
    GLuint vao, framebuffer, read_fb, draw_fb, samplers[D3D_STAGES];
    D3dUploadStream up_vb, up_ib;
    bool gl_cache_valid;
    bool gl_fbo_bound;
    GLuint gl_fbo_color_tex, gl_fbo_depth_tex;
    unsigned gl_fbo_color_face, gl_fbo_color_level, gl_fbo_depth_level;
    bool gl_fbo_stencil;
    bool gl_read_fb_bound;
    GLuint gl_read_fb_tex;
    unsigned gl_read_fb_face, gl_read_fb_level;
    uint32_t gl_surface_gen;
    uint32_t gl_state_serial, gl_raster_serial, gl_key_serial;
    void *gl_key_program;
    D3dImage *gl_key_images[D3D_STAGES];
    GLuint gl_program;
    uint32_t gl_attr_mask;
    GLuint up_attr_buffer;
    // Only valid when this attribute points at byte zero + offset in up_vb.
    struct { uint16_t stride, offset; uint8_t type; } up_attr[5 + D3D_STAGES];
    bool gl_vao_inited;
    GLuint gl_tex[D3D_STAGES];
    uint64_t gl_sampler_key[D3D_STAGES];
    bool gl_raster_valid;
    D3dViewport gl_viewport;
    D3dRect gl_scissor;
    uint32_t gl_rs_cached[28];
    bool gl_depth_buf, gl_has_alpha;
    D3dPrograms *programs;
    D3dCompositor *compositor;
    int64_t last_present_ns;
    int64_t pace_deadline_ns;
    unsigned clock_generation;
    uint32_t frame_draws;
    bool gpu_info_recorded;
    // Vertex-buffer attribute bindings already given to GL (stride 0: none).
    struct { GLuint buffer; uint32_t stride; size_t pointer; uint8_t type; } vb_attr[5 + D3D_STAGES];
    uint32_t cached_normal_ep, cached_eye_ep, cached_lights_ep;
    float cached_normal_mat[9];
    float cached_eye[3];
    float cached_lights[D3D_LIGHTS][7][4];
    int cached_light_count;
};

extern _Atomic uint32_t d3d_lock_state;
void d3d_lock_slow(void);
void d3d_unlock_slow(void);

static inline void d3d_lock_acquire(void) {
    uint32_t expected = 0u;
    if (__builtin_expect(!atomic_compare_exchange_strong_explicit(
            &d3d_lock_state, &expected, 1u, memory_order_acquire, memory_order_relaxed), 0))
        d3d_lock_slow();
}

static inline void d3d_lock_release(void) {
    if (__builtin_expect(atomic_exchange_explicit(&d3d_lock_state, 0u, memory_order_release) != 1u, 0))
        d3d_unlock_slow();
}

extern ComClass d3d_device_class;
extern ComClass d3d_decl_class;
extern ComClass d3d_vs_class;
extern ComClass d3d_ps_class;

// Most calls update CPU-side state under the D3D lock. Only operations that
// touch GL are dispatched to the render thread, with that same lock held.
#define D3D_METHOD(iface, name)                                              \
    static void impl_##iface##_##name(Cpu *cpu);                            \
    static void iface##_##name(Cpu *cpu) {                                  \
        uint32_t seq = RECOMP_TRACE_ENTER(#iface "::" #name, cpu);           \
        d3d_lock_acquire();                                                 \
        impl_##iface##_##name(cpu);                                         \
        d3d_lock_release();                                                 \
        RECOMP_TRACE_LEAVE(seq, cpu);                                      \
    }                                                                       \
    static void impl_##iface##_##name(Cpu *cpu)

// Synchronous GPU work: the guest waits until the GL thread has run every
// earlier command and then this one. Reserved for readbacks, copies and
// device management; draws, clears and presents are queued instead.
#define D3D_GPU_METHOD(iface, name, argc)                                   \
    static void gpu_##iface##_##name(Cpu *cpu);                             \
    static void run_##iface##_##name(void *arg) { gpu_##iface##_##name(arg); } \
    D3D_METHOD(iface, name) {                                                \
        if (!gles_run(run_##iface##_##name, cpu))                            \
            return_stdcall(cpu, E_OUTOFMEMORY, argc);                        \
    }                                                                       \
    static void gpu_##iface##_##name(Cpu *cpu)

#define D3D_UNSUPPORTED(iface, name, argc)                                   \
    COM_METHOD(iface, name) { return_stdcall(cpu, D3D_NOTAVAILABLE, argc); }

#define D3D_IUNKNOWN com_QueryInterface, com_AddRef, d3d_release
#define GUID_D3D(name, a, b, c, ...) \
    static const ComGuid name = { a, b, c, { __VA_ARGS__ } }

void d3d_release(Cpu *cpu);
uint32_t d3d_release_object(uint32_t object);
uint32_t guest_alloc_zeroed(uint32_t size);
int guest_free(uint32_t address);
uint32_t d3d_write_ref(uint32_t out, uint32_t object);
void d3d_replace_ref(uint32_t *binding, uint32_t object);
void d3d_argb(uint32_t color, float rgba[4]);
const D3dFormat *d3d_format(uint32_t id);
bool d3d_texture_format(const D3dFormat *format);
void d3d_decode(const D3dFormat *format, const uint8_t *src,
                unsigned width, unsigned height, uint8_t *rgba);
void d3d_encode(const D3dFormat *format, const uint8_t *rgba,
                unsigned width, unsigned height, uint8_t *dst);
void d3d_caps(uint32_t out);
void d3d_mode(uint32_t out, uint32_t width, uint32_t height, uint32_t format, bool ex);
uint32_t d3d_read_present(uint32_t address, D3dPresent *params);
uint32_t d3d_create_device(uint32_t parent, const D3dCreation *creation,
                           uint32_t present, uint32_t out);

D3dDevice *d3d_device(uint32_t object);
D3dSurface *d3d_surface(uint32_t object);
D3dImage *d3d_texture(uint32_t object);
D3dBuffer *d3d_buffer(uint32_t object, bool index);
D3dLevel *d3d_subresource(D3dImage *image, unsigned face, unsigned level);
uint32_t d3d_new_image(uint32_t device, uint32_t type, uint32_t width, uint32_t height,
                       uint32_t depth, uint32_t levels, uint32_t usage, uint32_t format,
                       uint32_t pool, uint32_t out);
uint32_t d3d_new_surface(uint32_t device, uint32_t width, uint32_t height, uint32_t usage,
                         uint32_t format, uint32_t pool);
uint32_t d3d_new_buffer(uint32_t device, bool index, uint32_t length, uint32_t usage,
                        uint32_t format, uint32_t pool, uint32_t out);
uint32_t d3d_new_swapchain(uint32_t device, const D3dPresent *params);
uint32_t d3d_backbuffer(uint32_t chain, uint32_t index);
const D3dPresent *d3d_swapchain_params(uint32_t chain);
uint32_t d3d_new_query(uint32_t device, uint32_t type, uint32_t out);
uint32_t d3d_new_declaration(uint32_t device, uint32_t elements, uint32_t out);
uint32_t d3d_new_shader(uint32_t device, bool pixel, uint32_t code, uint32_t out);

bool d3d_realize_image(D3dImage *image);
// GL thread, inside a synchronous task: uploads pending shadow data.
bool d3d_upload_image(D3dImage *image);
// GL thread: creates storage and applies the LOD; data arrives by command.
bool d3d_prepare_image(D3dImage *image);
void d3d_upload_level(D3dImage *image, unsigned face, unsigned level, const uint8_t *data);
// GL thread: binds a buffer (creating its store); data arrives by command.
void d3d_gl_bind_buffer(GLenum target, GLuint name);
void d3d_gl_forget_buffer(GLuint name);
bool d3d_bind_buffer(D3dBuffer *buffer);
void d3d_upload_buffer(D3dBuffer *buffer, bool discard, uint32_t offset, uint32_t size,
                       const void *data);
// `from_shadow` is only allowed in synchronous tasks (see d3d_upload_image).
bool d3d_attach(GLenum binding, GLuint fb, D3dSurface *color, D3dSurface *depth, bool from_shadow);
bool d3d_bind_draw_fbo(D3dDevice *dev, D3dSurface *color, D3dSurface *depth);
void d3d_invalidate_gl_cache(D3dDevice *dev);
void d3d_surface_changed(D3dSurface *surface);
uint32_t d3d_copy_surface(D3dSurface *src, const D3dRect *src_rect,
                          D3dSurface *dst, const D3dRect *dst_rect, bool linear, bool readback);
// Guest thread: the shadow-only case of d3d_copy_surface. False = needs GL.
bool d3d_try_copy_shadow(D3dSurface *src, const D3dRect *src_rect,
                         D3dSurface *dst, const D3dRect *dst_rect, uint32_t *hr);
uint32_t d3d_update_texture(D3dImage *src, D3dImage *dst);
uint32_t d3d_fill_surface(D3dSurface *dst, const D3dRect *rect, uint32_t color);
// GL thread: composites and swaps one recorded present.
uint32_t d3d_present_frame(D3dDevice *dev, D3dSurface *surface, D3dRect from,
                           bool has_dst, D3dRect requested);
void d3d_present_destroy(D3dDevice *dev);
void d3d_set_fps_limit(int fps);
void d3d_set_stretch_to_fill(bool stretch);
GLuint d3d_link_program(const char *vertex, const char *fragment);
uint32_t d3d_rect(uint32_t address, const D3dLevel *level, D3dRect *rect);
void d3d_ffp_draw(D3dDevice *dev, const D3dDrawCall *call);
void d3d_ffp_destroy(D3dDevice *dev);
void d3d_ffp_invalidate_buffer(D3dDevice *dev, GLuint name);

// Command stream (d3d9_stream.c). Guest thread, under d3d_lock:
extern _Atomic uint32_t d3d_destroy_serial;
void d3d_mark_state(D3dDevice *dev, const void *member, size_t size);
void d3d_mark_state_all(D3dDevice *dev);
void d3d_mark_selected(D3dDevice *dev, const D3dState *values, const uint8_t *selected);
void d3d_flush_image(D3dImage *image);
uint32_t d3d_record_draw(D3dDevice *dev, uint32_t type, uint32_t primitives, int32_t base,
                         uint32_t start, uint32_t minimum, uint32_t vertices, uint32_t up_data,
                         uint32_t up_stride, uint32_t up_indices, uint32_t up_format, bool indexed);
uint32_t d3d_record_clear(D3dDevice *dev, uint32_t count, uint32_t rects, uint32_t flags,
                          uint32_t color, float z, uint32_t stencil);
uint32_t d3d_record_present(D3dDevice *dev, uint32_t chain, uint32_t src, uint32_t dst);
void d3d_record_lod(D3dImage *image);
void d3d_record_mipmaps(D3dImage *image);
// Releases host objects once every earlier command has run. GL names are
// deleted on the GL thread; guest memory must already be freed.
void d3d_retire_image(D3dImage *image);
void d3d_retire_buffer(D3dBuffer *buffer);
void d3d_retire_memory(void *memory);
// GL thread: devices whose caches must forget deleted GL names.
void d3d_track_device(D3dDevice *dev, bool live);

#endif
