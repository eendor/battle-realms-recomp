// Single-consumer command ring for the GL worker. See gles_queue.h.
#include "gles_queue.h"
#include "gles_handoff.h"
#include "recomp_diag.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define QUEUE_BYTES ((uint64_t)8 << 20)
#define QUEUE_MASK (QUEUE_BYTES - 1)
// How long the GL worker polls for the next command before it sleeps. The
// guest usually records the next draw sooner, and a sleeping worker costs
// the guest a wake-up system call.
#define CONSUMER_SPIN_NS 60000

typedef struct {
    GlesCommand fn;  // NULL skips to the start of the ring
    uint64_t size;   // header plus payload, a multiple of 16
} Packet;
_Static_assert(sizeof(Packet) == 16, "the header keeps payloads 16-byte aligned");
_Static_assert(GLES_QUEUE_MAX_INLINE * 2 + 64 <= QUEUE_BYTES, "a padded command always fits");

static uint8_t *ring;
// Each counter is written by one thread and read by the other. Keeping them on
// separate cache lines stops every command from bouncing a shared line
// between the game and GL cores.
#define QUEUE_LINE _Alignas(64)
static QUEUE_LINE _Atomic uint64_t head;  // end of the last published command
static QUEUE_LINE _Atomic uint64_t tail;  // end of the last finished command
static QUEUE_LINE _Atomic uint32_t consumer_parked;
static QUEUE_LINE _Atomic uint32_t producer_parked;
static QUEUE_LINE _Atomic uint32_t frames_submitted;
static QUEUE_LINE _Atomic uint32_t frames_retired;
static QUEUE_LINE _Atomic uint32_t frame_waiter;
static Packet *reserved;
static uint64_t reserved_end;

static int64_t monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

// Both sides use sequentially consistent accesses on the position and the
// parked flag: either the sleeper sees the new position after raising its
// flag, or the other side sees the flag after publishing the position.
static void wait_for_space(uint64_t end) {
    for (unsigned spin = 0;; ++spin) {
        if (end - atomic_load(&tail) <= QUEUE_BYTES) return;
        if (spin < 4096) {
            gles_cpu_relax();
            continue;
        }
        atomic_store(&producer_parked, 1);
        if (end - atomic_load(&tail) <= QUEUE_BYTES) {
            atomic_store_explicit(&producer_parked, 0, memory_order_relaxed);
            return;
        }
        gles_futex_wait(&producer_parked, 1);
    }
}

void *gles_queue_reserve(size_t payload) {
    if (payload > GLES_QUEUE_MAX_INLINE) return NULL;
    if (!ring && !(ring = malloc(QUEUE_BYTES))) return NULL;
    uint64_t need = (sizeof(Packet) + payload + 15u) & ~(uint64_t)15u;
    uint64_t position = atomic_load_explicit(&head, memory_order_relaxed);
    uint64_t offset = position & QUEUE_MASK;
    uint64_t pad = QUEUE_BYTES - offset < need ? QUEUE_BYTES - offset : 0;
    wait_for_space(position + pad + need);
    if (pad) {
        // Published together with the command that follows it.
        Packet *skip = (Packet *)(ring + offset);
        skip->fn = NULL;
        skip->size = pad;
        position += pad;
        offset = 0;
    }
    reserved = (Packet *)(ring + offset);
    reserved->fn = NULL;
    reserved->size = need;
    reserved_end = position + need;
    return reserved + 1;
}

void gles_queue_commit(GlesCommand fn) {
    reserved->fn = fn;
    atomic_store(&head, reserved_end);
    if (atomic_load(&consumer_parked)) {
        atomic_store(&consumer_parked, 0);
        gles_futex_wake(&consumer_parked, 1);
    }
}

static uint64_t await_more(uint64_t consumed);

static uint64_t await_work(uint64_t consumed) {
    uint64_t available = atomic_load_explicit(&head, memory_order_acquire);
    if (available != consumed) return available;
    // Out of work: the time until the game sends more counts as game-bound.
    int64_t idle_from = monotonic_ns();
    available = await_more(consumed);
    recomp_diag_note(DIAG_WORK_IDLE_NS, (uint64_t)(monotonic_ns() - idle_from));
    return available;
}

static uint64_t await_more(uint64_t consumed) {
    int64_t deadline = 0;
    for (unsigned spin = 1;; ++spin) {
        uint64_t available = atomic_load_explicit(&head, memory_order_acquire);
        if (available != consumed) return available;
        if (!(spin & 255)) {
            int64_t now = monotonic_ns();
            if (!deadline) deadline = now + CONSUMER_SPIN_NS;
            else if (now >= deadline) break;
        }
        gles_cpu_relax();
    }
    for (;;) {
        atomic_store(&consumer_parked, 1);
        uint64_t available = atomic_load(&head);
        if (available != consumed) {
            atomic_store_explicit(&consumer_parked, 0, memory_order_relaxed);
            return available;
        }
        gles_futex_wait(&consumer_parked, 1);
    }
}

void gles_queue_consume(void) {
    uint64_t consumed = atomic_load(&tail);
    for (;;) {
        uint64_t available = await_work(consumed);
        unsigned batch = 0;
        while (consumed != available) {
            Packet *packet = (Packet *)(ring + (consumed & QUEUE_MASK));
            GlesCommand fn = packet->fn;
            uint64_t size = packet->size;
            if (fn) fn(packet + 1);
            consumed += size;
            if (++batch == 16u || consumed == available) {
                batch = 0;
                atomic_store(&tail, consumed);
                if (atomic_load(&producer_parked)) {
                    atomic_store(&producer_parked, 0);
                    gles_futex_wake(&producer_parked, 1);
                }
            }
        }
    }
}

void gles_queue_retire_frame(void) {
    atomic_fetch_add(&frames_retired, 1);
    if (atomic_load(&frame_waiter)) {
        atomic_store(&frame_waiter, 0);
        gles_futex_wake(&frames_retired, 0x7fffffff);
    }
}

void gles_queue_frame_submitted(void) {
    atomic_fetch_add(&frames_submitted, 1);
}

void gles_queue_wait_frames(uint32_t ahead) {
    uint32_t submitted = atomic_load(&frames_submitted);
    for (unsigned spin = 0;; ++spin) {
        uint32_t done = atomic_load(&frames_retired);
        if (submitted - done <= ahead) return;
        if (spin < 2048) {
            gles_cpu_relax();
            continue;
        }
        atomic_store(&frame_waiter, 1);
        done = atomic_load(&frames_retired);
        if (submitted - done <= ahead) return;
        gles_futex_wait(&frames_retired, done);
    }
}
