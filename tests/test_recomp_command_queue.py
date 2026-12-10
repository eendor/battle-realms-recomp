"""Stress the GL command ring (ordering, payload integrity, wrap-around, frame limits)."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

RUNTIME = Path(__file__).resolve().parents[1] / "recomp/runtime"
CC = shutil.which("gcc") or shutil.which("clang")

HARNESS = r"""
#include "gles_queue.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COMMANDS 60000u
#define FRAMES 400u

typedef struct {
    uint32_t sequence, size, frame;
    uint8_t seed;
} Header;

static _Atomic uint32_t consumed, failures, frames_seen;

// The queue reports GL-thread idle time to the diagnostics.
void recomp_diag_note(unsigned kind, uint64_t amount) { (void)kind; (void)amount; }

static void fail(const char *what, uint32_t sequence) {
    if (atomic_fetch_add(&failures, 1) < 8) fprintf(stderr, "%s at %u\n", what, sequence);
}

static void run_check(void *payload) {
    Header h;
    memcpy(&h, payload, sizeof(h));
    if (((uintptr_t)payload & 15u) != 0) fail("misaligned payload", h.sequence);
    if (h.sequence != atomic_load(&consumed)) fail("out of order", h.sequence);
    const uint8_t *data = (const uint8_t *)payload + sizeof(h);
    for (uint32_t i = 0; i < h.size; ++i) {
        if (data[i] != (uint8_t)(h.seed + i * 7u)) {
            fail("corrupt payload", h.sequence);
            break;
        }
    }
    atomic_fetch_add(&consumed, 1);
}

static void run_present(void *payload) {
    Header h;
    memcpy(&h, payload, sizeof(h));
    run_check(payload);
    if (h.frame != atomic_load(&frames_seen)) fail("frame out of order", h.frame);
    atomic_fetch_add(&frames_seen, 1);
    gles_queue_retire_frame();
}

static void *consumer(void *arg) {
    (void)arg;
    gles_queue_consume();
    return NULL;
}

static uint32_t next_size(uint32_t sequence) {
    uint32_t r = sequence * 2654435761u;
    switch (r % 64) {
    case 0: return 1500000u + r % 500000u;   // forces wrap-around of the 8 MB ring
    case 1: case 2: return 100000u + r % 200000u;
    default: return r % 600u;
    }
}

int main(void) {
    pthread_t thread;
    if (pthread_create(&thread, NULL, consumer, NULL)) return 2;
    uint32_t sequence = 0, frame = 0, per_frame = COMMANDS / FRAMES;
    uint32_t submitted = 0;
    for (; sequence < COMMANDS; ++sequence) {
        bool present = (sequence + 1) % per_frame == 0;
        uint32_t size = present ? 16u : next_size(sequence);
        uint8_t *out = gles_queue_reserve(sizeof(Header) + size);
        if (!out) { fprintf(stderr, "reserve failed for %u bytes\n", size); return 3; }
        Header h = { sequence, size, frame, (uint8_t)(sequence * 13u) };
        memcpy(out, &h, sizeof(h));
        for (uint32_t i = 0; i < size; ++i) out[sizeof(h) + i] = (uint8_t)(h.seed + i * 7u);
        if (present) {
            gles_queue_frame_submitted();
            ++submitted;
            gles_queue_commit(run_present);
            ++frame;
            gles_queue_wait_frames(1);
            uint32_t ahead = submitted - atomic_load(&frames_seen);
            if (ahead > 1) fail("more than one frame in flight", frame);
        } else {
            gles_queue_commit(run_check);
        }
    }
    if (gles_queue_reserve(GLES_QUEUE_MAX_INLINE + 1)) fail("oversized reserve accepted", 0);
    gles_queue_wait_frames(0);
    // Drain: a final present proves everything before it ran.
    uint8_t *out = gles_queue_reserve(sizeof(Header) + 16u);
    Header h = { sequence, 16u, frame, (uint8_t)(sequence * 13u) };
    memcpy(out, &h, sizeof(h));
    for (uint32_t i = 0; i < 16u; ++i) out[sizeof(h) + i] = (uint8_t)(h.seed + i * 7u);
    gles_queue_frame_submitted();
    gles_queue_commit(run_present);
    gles_queue_wait_frames(0);
    if (atomic_load(&consumed) != COMMANDS + 1) fail("commands lost", atomic_load(&consumed));
    if (atomic_load(&failures)) return 1;
    printf("ok %u commands, %u frames\n", atomic_load(&consumed), atomic_load(&frames_seen));
    fflush(stdout);
    _Exit(0);
}
"""


class CommandQueue(unittest.TestCase):
    def test_ring_keeps_order_and_payloads_across_wraps(self):
        with tempfile.TemporaryDirectory() as tmp:
            harness = Path(tmp) / "queue_test.c"
            harness.write_text(HARNESS, encoding="ascii")
            executable = harness.with_suffix(".exe")
            build = subprocess.run(
                [CC, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread", f"-I{RUNTIME}",
                 str(harness), str(RUNTIME / "gles_queue.c"), "-o", str(executable)],
                capture_output=True, text=True, timeout=60,
            )
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(executable)], capture_output=True, text=True, timeout=120)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertIn("ok 60001 commands", run.stdout)


if __name__ == "__main__":
    unittest.main()
