// FIFO command stream from the guest threads to the GL worker.
//
// The guest records GL work as commands instead of waiting for each one. A
// command is a function plus a payload copied into a ring; the GL worker runs
// commands strictly in submission order, so resource deletion, uploads and
// draws keep the order in which the guest issued them. A command must not
// keep pointers into its payload after it returns: the ring slot is reused.
#ifndef RECOMP_GLES_QUEUE_H
#define RECOMP_GLES_QUEUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef void (*GlesCommand)(void *payload);

// Payloads up to this size are copied into the ring. Larger data travels on
// the heap with ownership passed to the command.
#define GLES_QUEUE_MAX_INLINE ((size_t)2 << 20)

// Producer side. Callers serialize all producer calls (one reserve/commit
// pair at a time). reserve returns 16-byte aligned payload storage, or NULL
// when the payload is too large or the ring cannot be allocated.
void *gles_queue_reserve(size_t payload);
// Publishes the reserved command and wakes the consumer if it sleeps.
void gles_queue_commit(GlesCommand fn);

// Consumer side: runs commands forever on the calling thread.
void gles_queue_consume(void);

// Frame accounting. The producer counts each present it records; the
// consumer retires each one exactly once after running it, whatever the
// outcome. wait_frames blocks until at most `ahead` presents are in flight.
void gles_queue_frame_submitted(void);
void gles_queue_retire_frame(void);
void gles_queue_wait_frames(uint32_t ahead);

// Freeze diagnostics. The GL worker publishes the command it is running (0
// while it waits for work) and a count of commands run; the game thread
// publishes which wait it is blocked in, if any.
enum { GLES_WAIT_NONE, GLES_WAIT_SYNC, GLES_WAIT_FRAME, GLES_WAIT_SPACE };
typedef struct {
    uintptr_t command, task;   // task: the function inside a gles_run command
    uint64_t sequence;
    unsigned game_wait;
} GlesQueueState;
void gles_queue_state(GlesQueueState *out);
void gles_queue_set_game_wait(unsigned wait);
void gles_queue_note_task(void (*task)(void *));

#endif
