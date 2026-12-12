// Asynchronous D3D9 command stream.
//
// Draws, clears and presents used to run on the GL thread while the guest
// waited for each one. They are now recorded on the guest thread and replayed
// in order on the GL thread, so the game's next frame overlaps GL work on the
// current one. The rules that keep this equivalent to the synchronous path:
//
// * The GL thread keeps its own copy of the API state (rstate, rep, rbind).
//   Guest changes reach it as 64-byte chunks of D3dState, the uniform epochs
//   and the resolved bindings, sent ahead of the command that needs them.
// * The GL thread never reads guest memory or texture shadows. Dirty buffer
//   ranges, dirty texture levels and DrawPrimitiveUP data are copied into the
//   command at the moment the synchronous code would have uploaded them.
// * Host objects named by a recorded command stay allocated until the GL
//   thread reaches their release command, which follows every earlier use.
// * Anything that reads back or copies GPU data still goes through gles_run,
//   which waits for every earlier command first.
#include "d3d9_internal.h"
#include "android_perfhint.h"
#include "gles_extensions.h"
#include "recomp_profile.h"

#include <android/log.h>
#include <stdlib.h>

_Atomic uint32_t d3d_destroy_serial;

static size_t align16(size_t size) { return (size + 15u) & ~(size_t)15u; }

static void stream_warning(const char *what, size_t bytes) {
    static unsigned reports;
    if (reports < 8) {
        ++reports;
        recomp_android_log(ANDROID_LOG_WARN, "recomp", "GL command stream: %s (%zu bytes)",
                           what, bytes);
    }
}

// ---------------------------------------------------------------------------
// GL thread: caches that remember GL names
// ---------------------------------------------------------------------------

static D3dDevice *tracked[4];

void d3d_track_device(D3dDevice *dev, bool live) {
    for (unsigned i = 0; i < ARRAY_COUNT(tracked); ++i) {
        if (live && !tracked[i]) { tracked[i] = dev; return; }
        if (!live && tracked[i] == dev) { tracked[i] = NULL; return; }
    }
}

// Texture unit 0 was rebound by an upload outside the draw path.
static void forget_unit0(void) {
    for (unsigned i = 0; i < ARRAY_COUNT(tracked); ++i)
        if (tracked[i]) tracked[i]->gl_tex[0] = 0;
}

static void forget_texture(GLuint name) {
    for (unsigned i = 0; i < ARRAY_COUNT(tracked); ++i) {
        D3dDevice *dev = tracked[i];
        if (!dev) continue;
        for (unsigned unit = 0; unit < D3D_STAGES; ++unit)
            if (dev->gl_tex[unit] == name) dev->gl_tex[unit] = 0;
        if (dev->gl_fbo_color_tex == name || dev->gl_fbo_depth_tex == name)
            dev->gl_fbo_bound = false;
        if (dev->gl_read_fb_tex == name)
            dev->gl_read_fb_bound = false;
        dev->gl_key_program = NULL;
        ++dev->gl_state_serial;
    }
}

static void forget_buffer(GLuint name) {
    d3d_gl_forget_buffer(name);
    for (unsigned i = 0; i < ARRAY_COUNT(tracked); ++i)
        if (tracked[i]) d3d_ffp_invalidate_buffer(tracked[i], name);
}

// ---------------------------------------------------------------------------
// Releasing host objects
// ---------------------------------------------------------------------------

enum { RETIRE_MEMORY, RETIRE_IMAGE, RETIRE_BUFFER };

typedef struct {
    void *object;
    uint32_t kind;
} RetireCommand;

static void run_retire(void *payload) {
    RetireCommand r;
    memcpy(&r, payload, sizeof(r));
    if (r.kind == RETIRE_IMAGE) {
        D3dImage *image = r.object;
        if (image->name) {
            forget_texture(image->name);
            glDeleteTextures(1, &image->name);
        }
    } else if (r.kind == RETIRE_BUFFER) {
        D3dBuffer *buffer = r.object;
        if (buffer->name) {
            forget_buffer(buffer->name);
            glDeleteBuffers(1, &buffer->name);
        }
    }
    free(r.object);
}

static void retire(uint32_t kind, void *object) {
    if (!object) return;
    // A later resolve must not reuse a binding cached for this object.
    atomic_fetch_add_explicit(&d3d_destroy_serial, 1, memory_order_relaxed);
    RetireCommand r = { object, kind };
    if (gles_post(run_retire, &r, sizeof(r))) return;
    // Without a command slot, wait for the GL thread and release in place.
    stream_warning("release ran synchronously", sizeof(r));
    gles_finish();
    if (!gles_run(run_retire, &r)) stream_warning("leaked a released object", sizeof(r));
}

void d3d_retire_image(D3dImage *image) { retire(RETIRE_IMAGE, image); }
void d3d_retire_buffer(D3dBuffer *buffer) { retire(RETIRE_BUFFER, buffer); }
void d3d_retire_memory(void *memory) { retire(RETIRE_MEMORY, memory); }

// ---------------------------------------------------------------------------
// API state
// ---------------------------------------------------------------------------

static void mark_chunk(D3dDevice *dev, size_t chunk) {
    size_t word = chunk >> 6;
    dev->state_dirty[word] |= (uint64_t)1 << (chunk & 63);
    dev->state_dirty_mask |= 1u << word;
}

void d3d_mark_state(D3dDevice *dev, const void *member, size_t size) {
    if (!size) return;
    size_t offset = (size_t)((const uint8_t *)member - (const uint8_t *)&dev->state);
    if (offset < offsetof(D3dState, viewport)) dev->bindings_dirty = true;
    size_t last = (offset + size - 1) / D3D_STATE_CHUNK;
    for (size_t chunk = offset / D3D_STATE_CHUNK; chunk <= last; ++chunk) mark_chunk(dev, chunk);
}

void d3d_mark_state_all(D3dDevice *dev) {
    dev->bindings_dirty = true;
    dev->bind_unsent = true;
    for (size_t chunk = 0; chunk < D3D_STATE_CHUNKS; ++chunk) mark_chunk(dev, chunk);
}

// Before a state block is applied: marks the chunks it will change. Blocks
// often restore values that are already current, which then cost nothing.
// Selection bytes are 0 or 1, so multiplying eight of them by 0xff gives a
// byte mask without carries.
void d3d_mark_selected(D3dDevice *dev, const D3dState *values, const uint8_t *selected) {
    const uint8_t *now = (const uint8_t *)&dev->state, *next = (const uint8_t *)values;
    const size_t bind_end_chunk = (offsetof(D3dState, viewport) + D3D_STATE_CHUNK - 1) / D3D_STATE_CHUNK;
    for (size_t chunk = 0; chunk < D3D_STATE_CHUNKS; ++chunk) {
        size_t i = chunk * D3D_STATE_CHUNK, end = i + D3D_STATE_CHUNK;
        if (end > sizeof(D3dState)) end = sizeof(D3dState);
        uint64_t diff = 0;
        for (; i + 8 <= end; i += 8) {
            uint64_t a, b, m;
            memcpy(&a, now + i, 8);
            memcpy(&b, next + i, 8);
            memcpy(&m, selected + i, 8);
            diff |= (a ^ b) & (m * 0xffu);
        }
        for (; i < end; ++i) diff |= selected[i] ? (uint64_t)(now[i] ^ next[i]) : 0;
        if (diff) {
            mark_chunk(dev, chunk);
            if (chunk < bind_end_chunk) dev->bindings_dirty = true;
        }
    }
}

static size_t chunk_bytes(size_t chunk) {
    size_t offset = chunk * D3D_STATE_CHUNK;
    return sizeof(D3dState) - offset < D3D_STATE_CHUNK ? sizeof(D3dState) - offset : D3D_STATE_CHUNK;
}

// Bound objects hold references, so a handle only names a different object
// after the old one was released. Any release invalidates every cache slot.
static void resolve_bindings(D3dDevice *dev) {
    uint32_t serial = atomic_load_explicit(&d3d_destroy_serial, memory_order_relaxed);
    if (__builtin_expect(!dev->bindings_dirty && serial == dev->bind_serial, 1)) return;
    dev->bindings_dirty = false;
    const D3dState *s = &dev->state;
    uint32_t handles[D3D_BIND_SLOTS];
    unsigned n = 0;
    for (unsigned i = 0; i < D3D_STAGES; ++i) handles[n++] = s->textures[i];
    for (unsigned i = 0; i < D3D_STREAMS; ++i) handles[n++] = s->streams[i].object;
    handles[n++] = s->indices;
    handles[n++] = s->declaration;
    handles[n++] = dev->target;
    handles[n++] = dev->depth;
    bool all = serial != dev->bind_serial;
    if (!all && !memcmp(handles, dev->bind_handles, sizeof(handles))) return;
    D3dBindings *b = &dev->bind;
    for (unsigned i = 0; i < D3D_BIND_SLOTS; ++i) {
        uint32_t h = handles[i];
        if (!all && h == dev->bind_handles[i]) continue;
        dev->bind_handles[i] = h;
        if (i < D3D_STAGES) {
            b->textures[i] = h ? d3d_texture(h) : NULL;
        } else if (i < D3D_STAGES + D3D_STREAMS) {
            b->streams[i - D3D_STAGES] = h ? d3d_buffer(h, false) : NULL;
        } else switch (i - D3D_STAGES - D3D_STREAMS) {
            case 0: b->indices = h ? d3d_buffer(h, true) : NULL; break;
            case 1: b->decl = h ? com_impl(h, &d3d_decl_class) : NULL; break;
            case 2: b->target = h ? d3d_surface(h) : NULL; break;
            default: b->depth = h ? d3d_surface(h) : NULL; break;
        }
    }
    dev->bind_serial = serial;
    dev->bind_unsent = true;
}

enum { STATE_EPOCHS = 1, STATE_BINDINGS = 2 };

typedef struct {
    D3dDevice *dev;
    uint32_t flags, chunks;
} StateCommand;

static void apply_state_payload(D3dDevice *dev, uint32_t flags, uint32_t chunks, const uint8_t *in) {
    if (flags & STATE_EPOCHS) {
        memcpy(&dev->rep, in, sizeof(dev->rep));
        in += sizeof(dev->rep);
    }
    if (flags & STATE_BINDINGS) {
        memcpy(&dev->rbind, in, sizeof(dev->rbind));
        in += sizeof(dev->rbind);
    }
    uint8_t *state = (uint8_t *)&dev->rstate;
    for (uint32_t i = 0; i < chunks; ++i, in += 4 + D3D_STATE_CHUNK) {
        uint32_t chunk;
        memcpy(&chunk, in, 4);
        memcpy(state + (size_t)chunk * D3D_STATE_CHUNK, in + 4, chunk_bytes(chunk));
    }
    ++dev->gl_state_serial;
}

static void run_state(void *payload) {
    StateCommand c;
    memcpy(&c, payload, sizeof(c));
    apply_state_payload(c.dev, c.flags, c.chunks, (const uint8_t *)payload + sizeof(c));
}

static void pack_state_payload(D3dDevice *dev, bool epochs, bool bindings, uint32_t dmask, uint8_t *out) {
    if (epochs) {
        memcpy(out, &dev->ep, sizeof(dev->ep));
        out += sizeof(dev->ep);
        dev->sent_ep = dev->ep;
    }
    if (bindings) {
        memcpy(out, &dev->bind, sizeof(dev->bind));
        out += sizeof(dev->bind);
        dev->sent_bind = dev->bind;
        dev->bind_unsent = false;
    }
    const uint8_t *state = (const uint8_t *)&dev->state;
    dev->state_dirty_mask = 0;
    for (uint32_t m = dmask; m; m &= m - 1u) {
        size_t w = (size_t)__builtin_ctz(m);
        uint64_t bits = dev->state_dirty[w];
        dev->state_dirty[w] = 0;
        while (bits) {
            uint32_t chunk = (uint32_t)(w * 64 + (size_t)__builtin_ctzll(bits));
            bits &= bits - 1;
            memcpy(out, &chunk, 4);
            memcpy(out + 4, state + (size_t)chunk * D3D_STATE_CHUNK, chunk_bytes(chunk));
            out += 4 + D3D_STATE_CHUNK;
        }
    }
}

// Brings the GL thread's copy of the state up to date before a command that
// reads it.
static bool sync_state(D3dDevice *dev) {
    resolve_bindings(dev);
    bool epochs = memcmp(&dev->ep, &dev->sent_ep, sizeof(dev->ep)) != 0;
    bool bindings = dev->bind_unsent;
    uint32_t chunks = 0;
    uint32_t dmask = dev->state_dirty_mask;
    for (uint32_t m = dmask; m; m &= m - 1u) {
        size_t w = (size_t)__builtin_ctz(m);
        chunks += (uint32_t)__builtin_popcountll(dev->state_dirty[w]);
    }
    if (!epochs && !bindings && !chunks) return true;
    size_t size = sizeof(StateCommand) + (epochs ? sizeof(D3dEpochs) : 0) +
                  (bindings ? sizeof(D3dBindings) : 0) + (size_t)chunks * (4 + D3D_STATE_CHUNK);
    uint8_t *out = gles_begin_command(size);
    if (!out) {
        // The changes stay marked and go with the next command.
        stream_warning("state update dropped", size);
        return false;
    }
    StateCommand c = { dev, (epochs ? STATE_EPOCHS : 0) | (bindings ? STATE_BINDINGS : 0), chunks };
    memcpy(out, &c, sizeof(c));
    pack_state_payload(dev, epochs, bindings, dmask, out + sizeof(c));
    gles_end_command(run_state);
    return true;
}

// ---------------------------------------------------------------------------
// Resource contents
// ---------------------------------------------------------------------------

// Reserves a command with `bytes` of trailing data. Large data goes to the
// heap instead and *heap receives the allocation (owned by the command).
static uint8_t *begin_with_data(size_t header, size_t bytes, uint8_t **heap) {
    *heap = NULL;
    size_t inline_size = align16(header) + bytes;
    if (inline_size <= GLES_QUEUE_MAX_INLINE) {
        uint8_t *out = gles_begin_command(inline_size);
        if (out) return out;
    }
    if (!(*heap = malloc(bytes ? bytes : 1))) return NULL;
    uint8_t *out = gles_begin_command(header);
    if (!out) {
        free(*heap);
        *heap = NULL;
    }
    return out;
}

typedef struct {
    D3dImage *image;
    uint8_t *heap;
    uint32_t face, level;
} TextureUpload;

static void run_texture_upload(void *payload) {
    TextureUpload u;
    memcpy(&u, payload, sizeof(u));
    const uint8_t *data = u.heap ? u.heap : (const uint8_t *)payload + align16(sizeof(u));
    d3d_upload_level(u.image, u.face, u.level, data);
    forget_unit0();
    free(u.heap);
}

// Sends every dirty level of an image, as d3d_upload_image would have
// uploaded them when the image was next used.
void d3d_flush_image(D3dImage *image) {
    if (!image || !image->any_dirty) return;
    image->any_dirty = false;
    if (image->format->depth) return;
    for (unsigned face = 0; face < image->faces; ++face) {
        for (unsigned level = 0; level < image->levels; ++level) {
            D3dLevel *sub = d3d_subresource(image, face, level);
            if (!sub->dirty || !sub->shadow) continue;
            size_t bytes = (size_t)sub->slice_pitch * sub->depth;
            TextureUpload u = { image, NULL, face, level };
            uint8_t *out = begin_with_data(sizeof(u), bytes, &u.heap);
            if (!out) {
                stream_warning("texture upload deferred", bytes);
                image->any_dirty = true;
                continue;
            }
            memcpy(u.heap ? u.heap : out + align16(sizeof(u)), sub->shadow, bytes);
            memcpy(out, &u, sizeof(u));
            gles_end_command(run_texture_upload);
            sub->dirty = false;
        }
    }
}

typedef struct {
    D3dImage *image;
    uint32_t lod;
} LodCommand;

static void run_lod(void *payload) {
    LodCommand c;
    memcpy(&c, payload, sizeof(c));
    c.image->r_lod = c.lod;
}

void d3d_record_lod(D3dImage *image) {
    LodCommand c = { image, image->lod };
    if (!gles_post(run_lod, &c, sizeof(c))) stream_warning("texture LOD change dropped", sizeof(c));
}

static void run_mipmaps(void *payload) {
    D3dImage *image;
    memcpy(&image, payload, sizeof(image));
    if (d3d_prepare_image(image)) glGenerateMipmap(image->target);
    forget_unit0();
}

void d3d_record_mipmaps(D3dImage *image) {
    d3d_flush_image(image);
    if (!gles_post(run_mipmaps, &image, sizeof(image))) stream_warning("mipmap generation dropped", 0);
}

typedef struct {
    D3dBuffer *buffer;
    uint8_t *heap;
    uint32_t offset, size, discard;
} BufferUpload;

static void run_buffer_upload(void *payload) {
    BufferUpload u;
    memcpy(&u, payload, sizeof(u));
    const uint8_t *data = u.heap ? u.heap : (const uint8_t *)payload + align16(sizeof(u));
    d3d_upload_buffer(u.buffer, u.discard != 0, u.offset, u.size, data);
    free(u.heap);
}

// Sends the dirty range of a buffer as d3d_bind_buffer used to upload it at
// draw time. A locked buffer cannot be drawn from.
static bool flush_buffer(D3dBuffer *b) {
    if (!b || b->locked) return false;
    if (!b->discard && b->dirty_end <= b->dirty_begin) return true;
    uint32_t size = b->dirty_end > b->dirty_begin ? b->dirty_end - b->dirty_begin : 0;
    BufferUpload u = { b, NULL, b->dirty_begin, size, b->discard };
    uint8_t *out = begin_with_data(sizeof(u), size, &u.heap);
    if (!out) {
        stream_warning("buffer upload failed", size);
        return false;
    }
    if (size) memcpy(u.heap ? u.heap : out + align16(sizeof(u)), guest_ptr(b->data + b->dirty_begin), size);
    memcpy(out, &u, sizeof(u));
    gles_end_command(run_buffer_upload);
    b->discard = false;
    b->dirty_begin = b->dirty_end = 0;
    b->nooverwrite = false;
    return true;
}

// ---------------------------------------------------------------------------
// Draws
// ---------------------------------------------------------------------------

static unsigned draw_count(unsigned type, unsigned primitives) {
    switch (type) {
    case 1: return primitives;
    case 2: return primitives * 2;
    case 3: return primitives + 1;
    case 4: return primitives * 3;
    case 5: case 6: return primitives + 2;
    default: return 0;
    }
}

// Streams the vertex layout reads, or 0 if the declaration is gone.
static uint32_t used_streams(const D3dDevice *dev) {
    if (!dev->state.declaration) return 1u;
    const D3dDeclaration *decl = dev->bind.decl;
    if (!decl) return 0;
    uint32_t mask = 0;
    for (unsigned i = 0; i + 1 < decl->count; ++i)
        if (decl->elements[i].stream < D3D_STREAMS) mask |= 1u << decl->elements[i].stream;
    return mask;
}

// Textures the fixed-function key will sample, in make_key's order.
static void flush_stage_textures(D3dDevice *dev) {
    const D3dState *s = &dev->state;
    for (unsigned i = 0; i < D3D_STAGES; ++i) {
        const uint32_t *t = s->tss[i];
        if (t[1] <= 1) break;
        D3dImage *image = dev->bind.textures[i];
        if (!image && (t[2] & 15) == 2) break;
        d3d_flush_image(image);
    }
}

typedef struct {
    D3dDevice *dev;
    uint8_t *heap;
    D3dDrawCall call;
    uint32_t vertex_bytes, index_bytes;
} DrawCommand;

static void run_draw(void *payload) {
    DrawCommand d;
    memcpy(&d, payload, sizeof(d));
    const uint8_t *data = d.heap ? d.heap : (const uint8_t *)payload + align16(sizeof(d));
    d.call.up_vertices = d.vertex_bytes ? data : NULL;
    d.call.cpu_indices = d.index_bytes ? data + align16(d.vertex_bytes) : NULL;
    d3d_ffp_draw(d.dev, &d.call);
    free(d.heap);
}

typedef struct {
    DrawCommand draw;
    uint32_t state_flags;
    uint32_t state_chunks;
    uint32_t state_bytes;
} StateDrawCommand;

static void run_state_and_draw(void *payload) {
    StateDrawCommand sd;
    memcpy(&sd, payload, sizeof(sd));
    const uint8_t *state_in = (const uint8_t *)payload + align16(sizeof(sd));
    apply_state_payload(sd.draw.dev, sd.state_flags, sd.state_chunks, state_in);
    const uint8_t *data = sd.draw.heap ? sd.draw.heap : state_in + align16(sd.state_bytes);
    sd.draw.call.up_vertices = sd.draw.vertex_bytes ? data : NULL;
    sd.draw.call.cpu_indices = sd.draw.index_bytes ? data + align16(sd.draw.vertex_bytes) : NULL;
    d3d_ffp_draw(sd.draw.dev, &sd.draw.call);
    free(sd.draw.heap);
}

uint32_t d3d_record_draw(D3dDevice *dev, uint32_t type, uint32_t primitives, int32_t base,
                         uint32_t start, uint32_t minimum, uint32_t vertices, uint32_t up_data,
                         uint32_t up_stride, uint32_t up_indices, uint32_t up_format, bool indexed) {
    if (type == 0 || type > 6 || primitives > 0xfffff) return D3D_INVALIDCALL;
    if (!primitives) return S_OK;
    if (dev->state.vs || dev->state.ps) {
        static unsigned warnings;
        if (warnings < 4) {
            ++warnings;
            recomp_android_log(ANDROID_LOG_ERROR, "recomp",
                               "Guest tried to draw with D3D shader bytecode (VS=%08x PS=%08x)",
                               dev->state.vs, dev->state.ps);
        }
        return D3D_NOTAVAILABLE;
    }
    resolve_bindings(dev);
    D3dSurface *target = dev->bind.target;
    if (!dev->scene || !target) return D3D_INVALIDCALL;
    unsigned count = draw_count(type, primitives);
    bool up = up_data != 0;
    size_t vertex_bytes = 0, index_bytes = 0;
    uint32_t index_source = 0;
    if (up) {
        uint64_t end = indexed ? (uint64_t)minimum + vertices : (uint64_t)start + count;
        if (!up_stride || up_stride > 2048 || !end || end * up_stride > 64u * 1024 * 1024)
            return D3D_INVALIDCALL;
        vertex_bytes = (size_t)(end * up_stride);
        if (indexed) {
            if (!up_indices || (up_format != 101 && up_format != 102)) return D3D_INVALIDCALL;
            index_bytes = (size_t)count * (up_format == 101 ? 2u : 4u);
            index_source = up_indices;
        }
    } else {
        uint32_t streams = used_streams(dev);
        if (!streams) return D3D_INVALIDCALL;
        for (unsigned i = 0; i < D3D_STREAMS; ++i)
            if ((streams >> i & 1u) && dev->bind.streams[i] && !flush_buffer(dev->bind.streams[i]))
                return D3D_INVALIDCALL;
        if (indexed) {
            D3dBuffer *ib = dev->bind.indices;
            if (!ib || !flush_buffer(ib)) return D3D_INVALIDCALL;
            if (base < 0) {
                // The GL thread checks or rebases these indices on the CPU.
                uint64_t size = ib->format == 101 ? 2 : 4;
                uint64_t first = (uint64_t)start * size, bytes = (uint64_t)count * size;
                if ((ib->format != 101 && ib->format != 102) || first + bytes > ib->length)
                    return D3D_INVALIDCALL;
                index_bytes = (size_t)bytes;
                index_source = ib->data + (uint32_t)first;
            }
        }
    }
    flush_stage_textures(dev);
    d3d_flush_image(target->image);

    DrawCommand d = {
        dev, NULL,
        { type, primitives, start, minimum, vertices, up_stride, up_format, base, indexed, up, NULL, NULL },
        (uint32_t)vertex_bytes, (uint32_t)index_bytes
    };
    size_t data_bytes = vertex_bytes || index_bytes ? align16(vertex_bytes) + index_bytes : 0;

    bool epochs = memcmp(&dev->ep, &dev->sent_ep, sizeof(dev->ep)) != 0;
    bool bindings = dev->bind_unsent;
    uint32_t chunks = 0;
    uint32_t dmask = dev->state_dirty_mask;
    for (uint32_t m = dmask; m; m &= m - 1u) {
        size_t w = (size_t)__builtin_ctz(m);
        chunks += (uint32_t)__builtin_popcountll(dev->state_dirty[w]);
    }

    if (epochs || bindings || chunks) {
        size_t state_bytes = (epochs ? sizeof(D3dEpochs) : 0) +
                             (bindings ? sizeof(D3dBindings) : 0) +
                             (size_t)chunks * (4 + D3D_STATE_CHUNK);
        size_t header_bytes = align16(sizeof(StateDrawCommand)) + align16(state_bytes);
        if (header_bytes <= GLES_QUEUE_MAX_INLINE) {
            StateDrawCommand sd = {
                d,
                (epochs ? STATE_EPOCHS : 0) | (bindings ? STATE_BINDINGS : 0),
                chunks,
                (uint32_t)state_bytes
            };
            uint8_t *out = data_bytes ? begin_with_data(header_bytes, data_bytes, &sd.draw.heap)
                                      : gles_begin_command(header_bytes);
            if (!out) {
                stream_warning("state+draw dropped", header_bytes + data_bytes);
                return E_OUTOFMEMORY;
            }
            memcpy(out, &sd, sizeof(sd));
            pack_state_payload(dev, epochs, bindings, dmask, out + align16(sizeof(sd)));
            uint8_t *data = sd.draw.heap ? sd.draw.heap : out + header_bytes;
            if (vertex_bytes) memcpy(data, guest_ptr(up_data), vertex_bytes);
            if (index_bytes) memcpy(data + align16(vertex_bytes), guest_ptr(index_source), index_bytes);
            gles_end_command(run_state_and_draw);
            d3d_surface_changed(target);
            return S_OK;
        }
        if (!sync_state(dev)) return E_OUTOFMEMORY;
    }

    uint8_t *out = data_bytes ? begin_with_data(sizeof(d), data_bytes, &d.heap)
                              : gles_begin_command(sizeof(d));
    if (!out) {
        stream_warning("draw dropped", data_bytes);
        return E_OUTOFMEMORY;
    }
    uint8_t *data = d.heap ? d.heap : out + align16(sizeof(d));
    if (vertex_bytes) memcpy(data, guest_ptr(up_data), vertex_bytes);
    if (index_bytes) memcpy(data + align16(vertex_bytes), guest_ptr(index_source), index_bytes);
    memcpy(out, &d, sizeof(d));
    gles_end_command(run_draw);
    d3d_surface_changed(target);
    return S_OK;
}

// ---------------------------------------------------------------------------
// Clears
// ---------------------------------------------------------------------------

typedef struct {
    D3dDevice *dev;
    uint32_t count, flags, color, stencil;
    float z;
} ClearCommand;

static int32_t max_i(int32_t a, int32_t b) { return a > b ? a : b; }
static int32_t min_i(int32_t a, int32_t b) { return a < b ? a : b; }

static void run_clear(void *payload) {
    ClearCommand c;
    memcpy(&c, payload, sizeof(c));
    const uint8_t *rects = (const uint8_t *)payload + align16(sizeof(c));
    D3dDevice *dev = c.dev;
    const D3dState *s = &dev->rstate;
    D3dSurface *target = dev->rbind.target, *depth = dev->rbind.depth;
    if (!target || ((c.flags & 6) && !depth) || !d3d_bind_draw_fbo(dev, target, depth)) return;
    GLbitfield mask = 0;
    if (c.flags & 1) {
        float rgba[4];
        d3d_argb(c.color, rgba);
        if (target->image->format->id == D3D_X8R8G8B8) rgba[3] = 1.0f;
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(rgba[0], rgba[1], rgba[2], rgba[3]);
        mask |= GL_COLOR_BUFFER_BIT;
    }
    if (c.flags & 2) {
        glClearDepthf(c.z);
        glDepthMask(GL_TRUE);
        mask |= GL_DEPTH_BUFFER_BIT;
    }
    if (c.flags & 4) {
        glClearStencil((GLint)c.stencil);
        glStencilMask(UINT32_MAX);
        mask |= GL_STENCIL_BUFFER_BIT;
    }
    const D3dViewport *v = &s->viewport;
    D3dRect viewport = { (int32_t)v->x, (int32_t)v->y, (int32_t)(v->x + v->width),
                         (int32_t)(v->y + v->height) };
    if (s->rs[174]) {
        const D3dRect *b = &s->scissor;
        viewport.left = max_i(viewport.left, b->left);
        viewport.top = max_i(viewport.top, b->top);
        viewport.right = min_i(viewport.right, b->right);
        viewport.bottom = min_i(viewport.bottom, b->bottom);
    }
    dev->gl_raster_valid = false;
    const D3dLevel *level = d3d_subresource(target->image, target->face, target->level);
    const D3dLevel *z = depth ? d3d_subresource(depth->image, depth->face, depth->level) : NULL;
    bool whole = !c.count && viewport.left <= 0 && viewport.top <= 0 &&
                 viewport.right >= (int32_t)level->width && viewport.bottom >= (int32_t)level->height &&
                 (!z || (z->width == level->width && z->height == level->height));
    if (whole) {
        // An unscissored clear of the whole target lets tilers skip loading
        // the previous contents.
        glDisable(GL_SCISSOR_TEST);
        glClear(mask);
        return;
    }
    glEnable(GL_SCISSOR_TEST);
    for (uint32_t i = 0; i < (c.count ? c.count : 1u); ++i) {
        D3dRect r = viewport;
        if (c.count) {
            D3dRect input;
            memcpy(&input, rects + (size_t)i * sizeof(input), sizeof(input));
            r.left = max_i(r.left, input.left);
            r.top = max_i(r.top, input.top);
            r.right = min_i(r.right, input.right);
            r.bottom = min_i(r.bottom, input.bottom);
        }
        if (r.right <= r.left || r.bottom <= r.top) continue;
        glScissor(r.left, r.top, r.right - r.left, r.bottom - r.top);
        glClear(mask);
    }
}

uint32_t d3d_record_clear(D3dDevice *dev, uint32_t count, uint32_t rects, uint32_t flags,
                          uint32_t color, float z, uint32_t stencil) {
    resolve_bindings(dev);
    D3dSurface *target = dev->bind.target, *depth = dev->bind.depth;
    if (!target || (count && !rects) || count > 65536 || ((flags & 6) && !depth) ||
        ((flags & 4) && !depth->image->format->stencil))
        return D3D_INVALIDCALL;
    d3d_flush_image(target->image);
    if (!sync_state(dev)) return E_OUTOFMEMORY;
    ClearCommand c = { dev, count, flags, color, stencil, z };
    size_t rect_bytes = (size_t)count * sizeof(D3dRect);
    uint8_t *out = gles_begin_command(align16(sizeof(c)) + rect_bytes);
    if (!out) {
        stream_warning("clear dropped", rect_bytes);
        return E_OUTOFMEMORY;
    }
    memcpy(out, &c, sizeof(c));
    if (rect_bytes) memcpy(out + align16(sizeof(c)), guest_ptr(rects), rect_bytes);
    gles_end_command(run_clear);
    if (flags & 1) d3d_surface_changed(target);
    return S_OK;
}

// ---------------------------------------------------------------------------
// Presents
// ---------------------------------------------------------------------------

typedef struct {
    D3dDevice *dev;
    D3dSurface *surface;
    D3dRect from, requested;
    uint32_t has_dst;
} PresentCommand;

static void run_present(void *payload) {
    PresentCommand p;
    memcpy(&p, payload, sizeof(p));
    uint32_t hr = d3d_present_frame(p.dev, p.surface, p.from, p.has_dst != 0, p.requested);
    atomic_store_explicit(&p.dev->present_status, hr, memory_order_release);
    gles_queue_retire_frame();
}

// The guest may run one frame ahead of the GL thread: it records frame N+1
// while frame N is drawn and swapped. The returned status is that of the
// newest present that has completed.
uint32_t d3d_record_present(D3dDevice *dev, uint32_t chain, uint32_t src, uint32_t dst) {
    const D3dPresent *params = d3d_swapchain_params(chain);
    D3dSurface *surface = d3d_surface(d3d_backbuffer(chain, 0));
    if (!params || !surface || !dev || dev->scene) return D3D_INVALIDCALL;
    D3dRect from, requested = {0, 0, 0, 0};
    if (d3d_rect(src, d3d_subresource(surface->image, 0, 0), &from)) return D3D_INVALIDCALL;
    if (dst) memcpy(&requested, guest_ptr(dst), sizeof(requested));
    // CreateDevice ran on the GL thread, so the presenting thread joins the
    // ADPF session (and is pinned with the GL thread) from here.
    static _Thread_local bool hinted;
    if (!hinted) {
        hinted = true;
        recomp_perfhint_register_thread();
    }
    d3d_flush_image(surface->image);
    PresentCommand p = { dev, surface, from, requested, dst != 0 };
    gles_queue_frame_submitted();
    if (!gles_post(run_present, &p, sizeof(p))) {
        gles_queue_retire_frame();
        stream_warning("present dropped", sizeof(p));
        return D3D_INVALIDCALL;
    }
    ++dev->presents;
    gles_queue_wait_frames(1);
    return atomic_load_explicit(&dev->present_status, memory_order_acquire);
}
