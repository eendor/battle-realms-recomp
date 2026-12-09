// One submitter (serialized by submit_lock) and one GL worker. The phase
// doubles as the futex word; a waiter marks the same word the publisher
// changes, so a task arriving just before the wait cannot lose its wakeup.
#ifndef RECOMP_GLES_HANDOFF_H
#define RECOMP_GLES_HANDOFF_H

#include <linux/futex.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/syscall.h>
#include <unistd.h>

enum { GLES_COMPLETE = 0, GLES_SUBMITTED = 1, GLES_PARKED = 2 };

static inline void gles_await_phase(_Atomic uint32_t *word, uint32_t wanted) {
    // Short draws usually finish in this loop. A bounded poll avoids reading
    // the system clock on both cores for every single draw.
    for (unsigned i = 0; i < 2048; ++i) {
        if ((atomic_load_explicit(word, memory_order_acquire) & GLES_SUBMITTED) == wanted)
            return;
#if defined(__aarch64__)
        __asm__ volatile("yield");
#endif
    }
    for (;;) {
        uint32_t value = atomic_load_explicit(word, memory_order_acquire);
        if ((value & GLES_SUBMITTED) == wanted) return;
        uint32_t parked = value | GLES_PARKED;
        if (value != parked && !atomic_compare_exchange_strong_explicit(
                word, &value, parked, memory_order_relaxed, memory_order_relaxed))
            continue;
        // EAGAIN (phase already changed) and EINTR both just recheck the word.
        syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, parked, NULL, NULL, 0);
    }
}

static inline void gles_publish_phase(_Atomic uint32_t *word, uint32_t phase) {
    if (atomic_exchange_explicit(word, phase, memory_order_release) & GLES_PARKED)
        syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
}

#endif
