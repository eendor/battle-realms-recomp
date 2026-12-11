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
        if (end - atomic_load(&tail) <= QUEUE_BYTES) {
            if (spin >= 4096) gles_queue_set_game_wait(GLES_WAIT_NONE);
            return;
        }
        if (spin < 4096) {
            gles_cpu_relax();
            continue;
        }
        gles_queue_set_game_wait(GLES_WAIT_SPACE);
        atomic_store(&producer_parked, 1);
        if (end - atomic_load(&tail) <= QUEUE_BYTES) {
            atomic_store_explicit(&producer_parked, 0, memory_order_relaxed);
            gles_queue_set_game_wait(GLES_WAIT_NONE);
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

static QUEUE_LINE _Atomic uintptr_t gl_task;
static QUEUE_LINE _Atomic unsigned game_wait;

// Read by the freeze watchdog only. Nothing extra is written per command: the
// command at `tail` is the one running (or next), and `tail` (bytes finished)
// is the progress count.
void gles_queue_state(GlesQueueState *out) {
    uint64_t done = atomic_load_explicit(&tail, memory_order_relaxed);
    uint64_t published = atomic_load_explicit(&head, memory_order_acquire);
    out->command = 0;
    if (ring && done != published) {
        const volatile Packet *packet = (const volatile Packet *)(ring + (done & QUEUE_MASK));
        out->command = (uintptr_t)packet->fn;
    }
    out->task = atomic_load_explicit(&gl_task, memory_order_relaxed);
    out->sequence = done;
    out->game_wait = atomic_load_explicit(&game_wait, memory_order_relaxed);
}

void gles_queue_set_game_wait(unsigned wait) {
    // Time spent blocked, for the report's per-frame split.
    static _Thread_local int64_t since;
    if (wait != GLES_WAIT_NONE) since = monotonic_ns();
    else if (since) {
        recomp_diag_note(DIAG_WORK_GAME_WAIT_NS, (uint64_t)(monotonic_ns() - since));
        since = 0;
    }
    atomic_store_explicit(&game_wait, wait, memory_order_relaxed);
}

void gles_queue_note_task(void (*task)(void *)) {
    atomic_store_explicit(&gl_task, (uintptr_t)task, memory_order_relaxed);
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
        while (consumed != available) {
            Packet *packet = (Packet *)(ring + (consumed & QUEUE_MASK));
            GlesCommand fn = packet->fn;
            uint64_t size = packet->size;
            if (fn) fn(packet + 1);
            consumed += size;
            atomic_store(&tail, consumed);
            if (atomic_load(&producer_parked)) {
                atomic_store(&producer_parked, 0);
                gles_futex_wake(&producer_parked, 1);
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
        if (submitted - done <= ahead) {
            if (spin >= 2048) gles_queue_set_game_wait(GLES_WAIT_NONE);
            return;
        }
        if (spin < 2048) {
            gles_cpu_relax();
            continue;
        }
        gles_queue_set_game_wait(GLES_WAIT_FRAME);
        atomic_store(&frame_waiter, 1);
        done = atomic_load(&frames_retired);
        if (submitted - done <= ahead) {
            gles_queue_set_game_wait(GLES_WAIT_NONE);
            return;
        }
        gles_futex_wait(&frames_retired, done);
    }
}
