// Wait/wake primitives shared by the guest threads and the GL worker. A
// waiter marks the same word the publisher changes, so a change arriving
// just before the wait cannot lose its wakeup.
#ifndef RECOMP_GLES_HANDOFF_H
#define RECOMP_GLES_HANDOFF_H

#include <stdatomic.h>
#include <stdint.h>

#if defined(__linux__)
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>

static inline void gles_futex_wait(_Atomic uint32_t *word, uint32_t expected) {
    // EAGAIN (word already changed) and EINTR both just recheck the word.
    syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, expected, NULL, NULL, 0);
}

static inline void gles_futex_wake(_Atomic uint32_t *word, int count) {
    syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, count, NULL, NULL, 0);
}
#else
// Host unit tests: a polite spin is enough to exercise the protocols.
#include <sched.h>
static inline void gles_futex_wait(_Atomic uint32_t *word, uint32_t expected) {
    for (unsigned i = 0; i < 64 && atomic_load(word) == expected; ++i) sched_yield();
}
static inline void gles_futex_wake(_Atomic uint32_t *word, int count) { (void)word; (void)count; }
#endif

static inline void gles_cpu_relax(void) {
#if defined(__aarch64__)
    __asm__ volatile("yield");
#elif defined(__x86_64__) || defined(__i386__)
    __asm__ volatile("pause");
#endif
}

enum { GLES_COMPLETE = 0, GLES_SUBMITTED = 1, GLES_PARKED = 2 };

static inline void gles_await_phase(_Atomic uint32_t *word, uint32_t wanted) {
    // Short tasks usually finish in this loop. A bounded poll avoids reading
    // the system clock on both cores for every single handoff.
    for (unsigned i = 0; i < 2048; ++i) {
        if ((atomic_load_explicit(word, memory_order_acquire) & GLES_SUBMITTED) == wanted)
            return;
        gles_cpu_relax();
    }
    for (;;) {
        uint32_t value = atomic_load_explicit(word, memory_order_acquire);
        if ((value & GLES_SUBMITTED) == wanted) return;
        uint32_t parked = value | GLES_PARKED;
        if (value != parked && !atomic_compare_exchange_strong_explicit(
                word, &value, parked, memory_order_relaxed, memory_order_relaxed))
            continue;
        gles_futex_wait(word, parked);
    }
}

static inline void gles_publish_phase(_Atomic uint32_t *word, uint32_t phase) {
    if (atomic_exchange_explicit(word, phase, memory_order_release) & GLES_PARKED)
        gles_futex_wake(word, 1);
}

#endif
