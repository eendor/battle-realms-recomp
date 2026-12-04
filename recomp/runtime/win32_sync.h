#ifndef RECOMP_WIN32_SYNC_H
#define RECOMP_WIN32_SYNC_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

typedef struct Win32Waitable Win32Waitable;

typedef enum {
    WIN32_EVENT, WIN32_MUTEX, WIN32_THREAD
} Win32WaitKind;

int win32_init_wait_cond(pthread_cond_t *cond);
void win32_add_ms(struct timespec *time, uint32_t ms);

// A handle owns one reference. Acquiring an object pins it for the duration
// of an import, even when another thread closes the handle.
uint32_t win32_handle_create_waitable(Win32Waitable *object, Win32WaitKind kind);
Win32Waitable *win32_handle_get_waitable(uint32_t handle, Win32WaitKind *kind);
bool win32_close_handle(uint32_t handle);
void win32_waitable_retain(Win32Waitable *object);
void win32_waitable_release(Win32Waitable *object);

#endif
