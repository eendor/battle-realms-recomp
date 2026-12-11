// Host COM objects: creation, lookup, reference counting, QueryInterface.
// See com.h for the object layout handed to the guest.
#include "com.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint32_t guest_alloc_zeroed(uint32_t size);
int      guest_free(uint32_t addr);

typedef struct {
    _Atomic(ComClass *) cls;        // NULL for a free slot
    void               *impl;
    _Atomic uint32_t    refcount;
    _Atomic uint32_t    object;     // guest address
    uint32_t            next_free;  // free-list link when cls == NULL (under g_com_lock)
} ComSlot;

// Fixed two-level chunk table: chunks are allocated once and never moved, so
// read-only COM lookups (com_impl, com_impl_with_class, com_class_of) and
// non-zero refcount updates run completely lock-free on the hot draw path.
#define COM_CHUNK_SHIFT 12u
#define COM_CHUNK_SIZE  (1u << COM_CHUNK_SHIFT)
#define COM_CHUNK_MASK  (COM_CHUNK_SIZE - 1u)
#define COM_MAX_CHUNKS  64u

static _Atomic(ComSlot *) g_chunks[COM_MAX_CHUNKS];
static _Atomic uint32_t   g_slot_used = 1u;
static uint32_t           g_free_head = 0u;
static pthread_mutex_t    g_com_lock = PTHREAD_MUTEX_INITIALIZER;

static const ComGuid kIID_IUnknown = {
    0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

static uint32_t build_vtable(ComClass *cls) {
    uint32_t table = guest_alloc_zeroed(cls->method_count * 4u);
    if (!table) return 0;
    for (uint32_t i = 0; i < cls->method_count; ++i)
        recomp_write32(table + 4u * i, recomp_host_thunk(cls->methods[i]));
    return table;
}

static inline ComSlot *slot_at(uint32_t handle) {
    uint32_t chunk_idx = handle >> COM_CHUNK_SHIFT;
    if (chunk_idx >= COM_MAX_CHUNKS) return NULL;
    ComSlot *chunk = atomic_load_explicit(&g_chunks[chunk_idx], memory_order_acquire);
    return chunk ? &chunk[handle & COM_CHUNK_MASK] : NULL;
}

uint32_t com_new(ComClass *cls, void *impl) {
    pthread_mutex_lock(&g_com_lock);
    if (!cls->vtable) cls->vtable = build_vtable(cls);
    uint32_t object = cls->vtable ? guest_alloc_zeroed(16u) : 0u;
    if (!object) {
        pthread_mutex_unlock(&g_com_lock);
        return 0;
    }

    uint32_t handle;
    ComSlot *slot;
    if (g_free_head) {
        handle = g_free_head;
        slot = slot_at(handle);
        g_free_head = slot->next_free;
    } else {
        handle = atomic_load_explicit(&g_slot_used, memory_order_relaxed);
        uint32_t chunk_idx = handle >> COM_CHUNK_SHIFT;
        if (chunk_idx >= COM_MAX_CHUNKS) {
            guest_free(object);
            pthread_mutex_unlock(&g_com_lock);
            return 0;
        }
        ComSlot *chunk = atomic_load_explicit(&g_chunks[chunk_idx], memory_order_relaxed);
        if (!chunk) {
            chunk = calloc(COM_CHUNK_SIZE, sizeof(ComSlot));
            if (!chunk) {
                guest_free(object);
                pthread_mutex_unlock(&g_com_lock);
                return 0;
            }
            atomic_store_explicit(&g_chunks[chunk_idx], chunk, memory_order_release);
        }
        slot = &chunk[handle & COM_CHUNK_MASK];
        atomic_store_explicit(&g_slot_used, handle + 1u, memory_order_release);
    }
    slot->impl = impl;
    slot->next_free = 0u;
    atomic_store_explicit(&slot->refcount, 1u, memory_order_relaxed);
    atomic_store_explicit(&slot->object, object, memory_order_relaxed);
    atomic_store_explicit(&slot->cls, cls, memory_order_release);
    recomp_write32(object + 0u, cls->vtable);
    recomp_write32(object + 4u, handle);
    pthread_mutex_unlock(&g_com_lock);
    return object;
}

static inline ComSlot *slot_for_fast(uint32_t object, ComClass **out_cls) {
    if (object < 0x10000u || object >= RECOMP_HOST_THUNK_BASE) return NULL;
    uint32_t handle = recomp_read32(object + 4u);
    if (handle == 0 || handle >= atomic_load_explicit(&g_slot_used, memory_order_acquire))
        return NULL;
    ComSlot *slot = slot_at(handle);
    if (!slot) return NULL;
    ComClass *cls = atomic_load_explicit(&slot->cls, memory_order_acquire);
    if (!cls || atomic_load_explicit(&slot->object, memory_order_relaxed) != object)
        return NULL;
    if (out_cls) *out_cls = cls;
    return slot;
}

void *com_impl(uint32_t object, const ComClass *cls) {
    ComClass *slot_cls = NULL;
    ComSlot *slot = slot_for_fast(object, &slot_cls);
    return (slot && (!cls || slot_cls == cls)) ? slot->impl : NULL;
}

const ComClass *com_class_of(uint32_t object) {
    ComClass *slot_cls = NULL;
    return slot_for_fast(object, &slot_cls) ? slot_cls : NULL;
}

void *com_impl_with_class(uint32_t object, const ComClass **out_cls) {
    ComClass *slot_cls = NULL;
    ComSlot *slot = slot_for_fast(object, &slot_cls);
    if (out_cls) *out_cls = slot ? slot_cls : NULL;
    return slot ? slot->impl : NULL;
}

uint32_t com_add_ref(uint32_t object) {
    ComSlot *slot = slot_for_fast(object, NULL);
    if (!slot) return 0u;
    uint32_t cur = atomic_load_explicit(&slot->refcount, memory_order_relaxed);
    while (cur > 0u) {
        if (atomic_compare_exchange_weak_explicit(&slot->refcount, &cur, cur + 1u,
                                                  memory_order_relaxed, memory_order_relaxed))
            return cur + 1u;
    }
    return 0u;
}

uint32_t com_ref_count(uint32_t object) {
    ComSlot *slot = slot_for_fast(object, NULL);
    return slot ? atomic_load_explicit(&slot->refcount, memory_order_relaxed) : 0u;
}

uint32_t com_release(uint32_t object) {
    ComSlot *slot = slot_for_fast(object, NULL);
    if (!slot) return 0u;
    uint32_t cur = atomic_load_explicit(&slot->refcount, memory_order_relaxed);
    while (cur > 1u) {
        if (atomic_compare_exchange_weak_explicit(&slot->refcount, &cur, cur - 1u,
                                                  memory_order_acq_rel, memory_order_relaxed))
            return cur - 1u;
    }
    pthread_mutex_lock(&g_com_lock);
    ComClass *cls = NULL;
    slot = slot_for_fast(object, &cls);
    if (!slot) {
        pthread_mutex_unlock(&g_com_lock);
        return 0u;
    }
    cur = atomic_load_explicit(&slot->refcount, memory_order_relaxed);
    if (cur == 0u) {
        pthread_mutex_unlock(&g_com_lock);
        return 0u;
    }
    uint32_t count = atomic_fetch_sub_explicit(&slot->refcount, 1u, memory_order_acq_rel) - 1u;
    void *impl = slot->impl;
    if (count == 0u) {
        // Retire the slot before running the destructor, which may itself
        // release child objects and so re-enter this function.
        uint32_t handle = recomp_read32(object + 4u);
        atomic_store_explicit(&slot->cls, NULL, memory_order_release);
        atomic_store_explicit(&slot->object, 0u, memory_order_relaxed);
        slot->impl = NULL;
        slot->next_free = g_free_head;
        g_free_head = handle;
        recomp_write32(object + 0u, 0u);
        recomp_write32(object + 4u, 0u);
    }
    pthread_mutex_unlock(&g_com_lock);
    if (count == 0u) {
        if (cls->destroy) cls->destroy(impl, object);
        guest_free(object);
    }
    return count;
}

int com_guid_equals(uint32_t guest_guid, const ComGuid *guid) {
    if (!guest_guid) return 0;
    return memcmp(recomp_ptr(guest_guid), guid, sizeof(ComGuid)) == 0;
}

// IUnknown::QueryInterface(this, REFIID riid, void **out)
void com_QueryInterface(Cpu *cpu) {
    uint32_t self = ARG32(0), riid = ARG32(1), out = ARG32(2);
    if (!out) { return_stdcall(cpu, E_POINTER, 3); return; }
    const ComClass *cls = com_class_of(self);
    int match = cls && com_guid_equals(riid, &kIID_IUnknown);
    for (uint32_t i = 0; cls && !match && cls->iids && cls->iids[i]; ++i)
        match = com_guid_equals(riid, cls->iids[i]);
    if (match) {
        com_add_ref(self);
        recomp_write32(out, self);
        return_stdcall(cpu, S_OK, 3);
    } else {
        recomp_write32(out, 0);
        return_stdcall(cpu, E_NOINTERFACE, 3);
    }
}

// IUnknown::AddRef(this)
void com_AddRef(Cpu *cpu) {
    return_stdcall(cpu, com_add_ref(ARG32(0)), 1);
}

// IUnknown::Release(this)
void com_Release(Cpu *cpu) {
    return_stdcall(cpu, com_release(ARG32(0)), 1);
}
