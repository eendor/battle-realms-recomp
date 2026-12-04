// Waitable Win32 objects and worker threads share the same handle lifetime.
#include "recomp_runtime.h"
#include "guest_thread.h"
#include "win32_abi.h"
#include "win32_sync.h"

#include <errno.h>
#include <linux/futex.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#define WAIT_TIMEOUT          0x102u
#define WAIT_IO_COMPLETION    0xc0u
#define WAIT_FAILED           UINT32_MAX
#define INFINITE              UINT32_MAX
#define CREATE_SUSPENDED      0x4u
#define STACK_SIZE_RESERVE    0x10000u
#define ERROR_NOT_OWNER       288u
#define ERROR_TIMEOUT         1460u

typedef struct Apc {
    struct Apc *next;
    uint32_t target, parameter;
} Apc;

struct Win32Waitable {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    atomic_uint refs;
    Win32WaitKind kind;
    bool signalled, manual_reset; // events, and termination for threads
    pid_t owner;
    uint32_t recursion;
    struct {
        uint32_t entry, argument, stack, tid;
        unsigned suspended;
        bool initialized, failed;
        Apc *first_apc, *last_apc;
    } thread;
};

static _Thread_local Win32Waitable *current_thread;

int win32_init_wait_cond(pthread_cond_t *cond) {
    pthread_condattr_t attr;
    int result = pthread_condattr_init(&attr);
    if (result != 0) return result;
    result = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    if (!result) result = pthread_cond_init(cond, &attr);
    pthread_condattr_destroy(&attr);
    return result;
}

void win32_add_ms(struct timespec *time, uint32_t ms) {
    time->tv_sec += ms / 1000u;
    time->tv_nsec += (long)(ms % 1000u) * 1000000L;
    if (time->tv_nsec >= 1000000000L) {
        ++time->tv_sec;
        time->tv_nsec -= 1000000000L;
    }
}

static Win32Waitable *waitable_new(Win32WaitKind kind) {
    Win32Waitable *w = calloc(1, sizeof(*w));
    if (!w) return NULL;
    if (pthread_mutex_init(&w->lock, NULL) != 0) { free(w); return NULL; }
    if (win32_init_wait_cond(&w->changed) != 0) {
        pthread_mutex_destroy(&w->lock);
        free(w);
        return NULL;
    }
    atomic_init(&w->refs, 1);
    w->kind = kind;
    return w;
}

void win32_waitable_retain(Win32Waitable *w) {
    atomic_fetch_add_explicit(&w->refs, 1, memory_order_relaxed);
}

void win32_waitable_release(Win32Waitable *w) {
    if (atomic_fetch_sub_explicit(&w->refs, 1, memory_order_acq_rel) != 1) return;
    Apc *apc = w->thread.first_apc;
    while (apc) {
        Apc *next = apc->next;
        free(apc);
        apc = next;
    }
    pthread_cond_destroy(&w->changed);
    pthread_mutex_destroy(&w->lock);
    free(w);
}

static uint32_t make_handle(Win32Waitable *w) {
    uint32_t handle = w ? win32_handle_create_waitable(w, w->kind) : 0;
    if (!handle && w) win32_waitable_release(w);
    win32_set_last_error(handle ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY);
    return handle;
}

static Win32Waitable *waitable_of(uint32_t handle, Win32WaitKind expected) {
    Win32WaitKind kind;
    Win32Waitable *w = win32_handle_get_waitable(handle, &kind);
    if (w && kind == expected) return w;
    if (w) win32_waitable_release(w);
    win32_set_last_error(ERROR_INVALID_HANDLE);
    return NULL;
}

WIN32_IMPORT(kernel32, CreateMutexA) {
    Win32Waitable *w = waitable_new(WIN32_MUTEX);
    if (w && ARG32(1)) {
        w->owner = gettid();
        w->recursion = 1;
    }
    return_stdcall(cpu, make_handle(w), 3);
}

WIN32_IMPORT(kernel32, ReleaseMutex) {
    Win32Waitable *w = waitable_of(ARG32(0), WIN32_MUTEX);
    if (!w) { return_stdcall(cpu, 0, 1); return; }
    pthread_mutex_lock(&w->lock);
    bool own = w->owner == gettid();
    if (own && --w->recursion == 0) {
        w->owner = 0;
        pthread_cond_signal(&w->changed);
    }
    pthread_mutex_unlock(&w->lock);
    win32_waitable_release(w);
    if (!own) win32_set_last_error(ERROR_NOT_OWNER);
    return_stdcall(cpu, own, 1);
}

WIN32_IMPORT(kernel32, CreateEventA) {
    Win32Waitable *w = waitable_new(WIN32_EVENT);
    if (w) {
        w->manual_reset = ARG32(1) != 0;
        w->signalled = ARG32(2) != 0;
    }
    return_stdcall(cpu, make_handle(w), 4);
}

static void set_event(Cpu *cpu, bool signalled) {
    Win32Waitable *w = waitable_of(ARG32(0), WIN32_EVENT);
    if (!w) { return_stdcall(cpu, 0, 1); return; }
    pthread_mutex_lock(&w->lock);
    w->signalled = signalled;
    if (signalled) {
        if (w->manual_reset) pthread_cond_broadcast(&w->changed);
        else pthread_cond_signal(&w->changed);
    }
    pthread_mutex_unlock(&w->lock);
    win32_waitable_release(w);
    return_stdcall(cpu, 1, 1);
}

WIN32_IMPORT(kernel32, SetEvent) { set_event(cpu, true); }
WIN32_IMPORT(kernel32, ResetEvent) { set_event(cpu, false); }

static bool available(const Win32Waitable *w, pid_t tid) {
    return w->kind == WIN32_MUTEX ? (!w->owner || w->owner == tid) : w->signalled;
}

WIN32_IMPORT(kernel32, WaitForSingleObject) {
    uint32_t ms = ARG32(1);
    Win32WaitKind kind;
    Win32Waitable *w = win32_handle_get_waitable(ARG32(0), &kind);
    if (!w) {
        win32_set_last_error(ERROR_INVALID_HANDLE);
        return_stdcall(cpu, WAIT_FAILED, 2);
        return;
    }
    struct timespec deadline;
    if (ms != INFINITE) {
        clock_gettime(CLOCK_MONOTONIC, &deadline);
        win32_add_ms(&deadline, ms);
    }
    pid_t tid = kind == WIN32_MUTEX ? gettid() : 0;
    pthread_mutex_lock(&w->lock);
    while (ms && !available(w, tid)) {
        int rc = ms == INFINITE ? pthread_cond_wait(&w->changed, &w->lock)
                                : pthread_cond_timedwait(&w->changed, &w->lock, &deadline);
        if (rc) break;
    }
    bool acquired = available(w, tid);
    if (acquired) {
        if (kind == WIN32_MUTEX) { w->owner = tid; ++w->recursion; }
        if (kind == WIN32_EVENT && !w->manual_reset) w->signalled = false;
    }
    pthread_mutex_unlock(&w->lock);
    win32_waitable_release(w);
    return_stdcall(cpu, acquired ? 0 : WAIT_TIMEOUT, 2);
}

static bool dispatch_apcs(Cpu *cpu, Win32Waitable *w) {
    bool ran = false;
    for (;;) {
        pthread_mutex_lock(&w->lock);
        Apc *apc = w->thread.first_apc;
        if (apc) {
            w->thread.first_apc = apc->next;
            if (!apc->next) w->thread.last_apc = NULL;
        }
        pthread_mutex_unlock(&w->lock);
        if (!apc) return ran;
        uint32_t target = apc->target, args[] = { apc->parameter };
        free(apc);
        recomp_call_guest(cpu, target, 1, args);
        ran = true;
    }
}

static uint32_t run_worker(Cpu *cpu, void *arg) {
    Win32Waitable *w = arg;
    recomp_notify_tls(cpu, 2);  // DLL_THREAD_ATTACH
    dispatch_apcs(cpu, w);
    return recomp_call_guest(cpu, w->thread.entry, 1, &w->thread.argument);
}

static uint32_t cleanup_worker(Cpu *cpu, void *unused) {
    (void)unused;
    win32_fls_cleanup(cpu);
    recomp_notify_tls(cpu, 3);  // DLL_THREAD_DETACH
    return 0;
}

static void *worker_main(void *arg) {
    Win32Waitable *w = arg;
    Cpu cpu;
    bool ready = recomp_init_thread(&cpu, w->thread.stack, false) == 0;
    pthread_mutex_lock(&w->lock);
    w->thread.initialized = true;
    w->thread.failed = !ready;
    w->thread.tid = gettid();
    pthread_cond_broadcast(&w->changed);
    while (ready && w->thread.suspended)
        pthread_cond_wait(&w->changed, &w->lock);
    pthread_mutex_unlock(&w->lock);

    if (ready) {
        current_thread = w;
        bool finished = recomp_run_thread(&cpu, run_worker, w, NULL);
        if (finished) recomp_run_thread(&cpu, cleanup_worker, NULL, NULL);
        current_thread = NULL;
        recomp_free_thread(&cpu);
    }
    pthread_mutex_lock(&w->lock);
    w->signalled = true;
    pthread_cond_broadcast(&w->changed);
    pthread_mutex_unlock(&w->lock);
    win32_waitable_release(w);
    return NULL;
}

WIN32_IMPORT(kernel32, CreateThread) {
    uint32_t entry = ARG32(2), flags = ARG32(4);
    if (!entry || (flags & ~(CREATE_SUSPENDED | STACK_SIZE_RESERVE))) {
        win32_set_last_error(ERROR_INVALID_PARAMETER);
        return_stdcall(cpu, 0, 6);
        return;
    }
    Win32Waitable *w = waitable_new(WIN32_THREAD);
    if (w) {
        w->thread.stack = ARG32(1);
        w->thread.entry = entry;
        w->thread.argument = ARG32(3);
        w->thread.suspended = (flags & CREATE_SUSPENDED) != 0;
    }
    uint32_t handle = make_handle(w);
    if (!handle) { return_stdcall(cpu, 0, 6); return; }

    pthread_attr_t attr;
    pthread_t worker;
    int status = pthread_attr_init(&attr);
    win32_waitable_retain(w); // worker's reference
    if (!status) {
        status = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (!status) status = pthread_attr_setstacksize(&attr, 8u << 20);
        if (!status) status = pthread_create(&worker, &attr, worker_main, w);
        pthread_attr_destroy(&attr);
    }
    if (status) win32_waitable_release(w);
    else {
        pthread_mutex_lock(&w->lock);
        while (!w->thread.initialized) pthread_cond_wait(&w->changed, &w->lock);
        status = w->thread.failed ? ENOMEM : 0;
        uint32_t tid = w->thread.tid;
        pthread_mutex_unlock(&w->lock);
        if (!status && ARG32(5)) recomp_write32(ARG32(5), tid);
    }
    if (status) {
        win32_close_handle(handle);
        handle = 0;
        win32_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    }
    return_stdcall(cpu, handle, 6);
}

WIN32_IMPORT(kernel32, ResumeThread) {
    Win32Waitable *w = waitable_of(ARG32(0), WIN32_THREAD);
    if (!w) { return_stdcall(cpu, UINT32_MAX, 1); return; }
    pthread_mutex_lock(&w->lock);
    uint32_t previous = w->thread.suspended;
    if (previous) {
        --w->thread.suspended;
        pthread_cond_broadcast(&w->changed);
    }
    pthread_mutex_unlock(&w->lock);
    win32_waitable_release(w);
    return_stdcall(cpu, previous, 1);
}

WIN32_IMPORT(kernel32, ExitThread) {
    recomp_exit_thread(ARG32(0));
}

WIN32_IMPORT(kernel32, QueueUserAPC) {
    Win32Waitable *w = waitable_of(ARG32(1), WIN32_THREAD);
    if (!w) { return_stdcall(cpu, 0, 3); return; }
    Apc *apc = ARG32(0) ? malloc(sizeof(*apc)) : NULL;
    uint32_t error = !ARG32(0) ? ERROR_INVALID_PARAMETER : ERROR_NOT_ENOUGH_MEMORY;
    pthread_mutex_lock(&w->lock);
    if (apc && !w->signalled) {
        *apc = (Apc){ .target = ARG32(0), .parameter = ARG32(2) };
        if (w->thread.last_apc) w->thread.last_apc->next = apc;
        else w->thread.first_apc = apc;
        w->thread.last_apc = apc;
        pthread_cond_broadcast(&w->changed);
        error = 0;
        apc = NULL;
    } else if (w->signalled) error = ERROR_INVALID_HANDLE;
    pthread_mutex_unlock(&w->lock);
    free(apc);
    win32_waitable_release(w);
    if (error) win32_set_last_error(error);
    return_stdcall(cpu, !error, 3);
}

WIN32_IMPORT(kernel32, SleepEx) {
    uint32_t ms = ARG32(0);
    Win32Waitable *w = ARG32(1) ? current_thread : NULL;
    if (!w) {
        if (ms == 0) sched_yield();
        else {
            struct timespec duration = { ms / 1000u, (long)(ms % 1000u) * 1000000L };
            while (nanosleep(&duration, &duration) != 0 && errno == EINTR) {}
        }
        return_stdcall(cpu, 0, 2);
        return;
    }
    struct timespec deadline;
    if (ms != INFINITE) {
        clock_gettime(CLOCK_MONOTONIC, &deadline);
        win32_add_ms(&deadline, ms);
    }
    pthread_mutex_lock(&w->lock);
    while (ms && !w->thread.first_apc) {
        int rc = ms == INFINITE ? pthread_cond_wait(&w->changed, &w->lock)
                                : pthread_cond_timedwait(&w->changed, &w->lock, &deadline);
        if (rc) break;
    }
    pthread_mutex_unlock(&w->lock);
    uint32_t result = dispatch_apcs(cpu, w) ? WAIT_IO_COMPLETION : 0;
    if (!result && !ms) sched_yield();
    return_stdcall(cpu, result, 2);
}

// Windows stores SRW locks and condition variables inline. The critical
// section's semaphore field is available for the same futex lock word.
// Uncontended acquisition is entirely in userspace: 0 free, 1 held,
// 2 held with possible waiters.
static int futex_wait(uint32_t *word, uint32_t expected, const struct timespec *timeout) {
    return (int)syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, expected, timeout, NULL, 0);
}

static void futex_wake(uint32_t *word, int count) {
    syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, count, NULL, NULL, 0);
}

static void lock_word(uint32_t *word) {
    uint32_t zero = 0;
    if (__atomic_compare_exchange_n(word, &zero, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return;
    while (__atomic_exchange_n(word, 2, __ATOMIC_ACQUIRE) != 0)
        futex_wait(word, 2, NULL);
}

static void unlock_word(uint32_t *word) {
    if (__atomic_exchange_n(word, 0, __ATOMIC_RELEASE) == 2) futex_wake(word, 1);
}

static void init_critical_section(uint32_t section, uint32_t spin) {
    memset(guest_ptr(section), 0, 24);
    recomp_write32(section + 4, UINT32_MAX); // LockCount
    recomp_write32(section + 20, spin);
}

WIN32_IMPORT(kernel32, InitializeCriticalSection) {
    init_critical_section(ARG32(0), 0);
    return_stdcall_void(cpu, 1);
}

WIN32_IMPORT(kernel32, InitializeCriticalSectionAndSpinCount) {
    init_critical_section(ARG32(0), ARG32(1));
    return_stdcall(cpu, 1, 2);
}

WIN32_IMPORT(kernel32, InitializeCriticalSectionEx) {
    init_critical_section(ARG32(0), ARG32(1));
    return_stdcall(cpu, 1, 3);
}

WIN32_IMPORT(kernel32, DeleteCriticalSection) {
    memset(guest_ptr(ARG32(0)), 0, 24);
    return_stdcall_void(cpu, 1);
}

WIN32_IMPORT(kernel32, EnterCriticalSection) {
    uint32_t *section = guest_ptr(ARG32(0));
    uint32_t tid = recomp_read32(cpu->fs_base + 0x24);
    __atomic_add_fetch(&section[1], 1, __ATOMIC_RELAXED);
    if (__atomic_load_n(&section[3], __ATOMIC_RELAXED) != tid) {
        lock_word(&section[4]);
        __atomic_store_n(&section[3], tid, __ATOMIC_RELAXED);
    }
    ++section[2];
    return_stdcall_void(cpu, 1);
}

WIN32_IMPORT(kernel32, LeaveCriticalSection) {
    uint32_t *section = guest_ptr(ARG32(0));
    __atomic_sub_fetch(&section[1], 1, __ATOMIC_RELAXED);
    if (--section[2] == 0) {
        __atomic_store_n(&section[3], 0, __ATOMIC_RELAXED);
        unlock_word(&section[4]);
    }
    return_stdcall_void(cpu, 1);
}

WIN32_IMPORT(kernel32, AcquireSRWLockExclusive) {
    lock_word(guest_ptr(ARG32(0)));
    return_stdcall_void(cpu, 1);
}

WIN32_IMPORT(kernel32, ReleaseSRWLockExclusive) {
    unlock_word(guest_ptr(ARG32(0)));
    return_stdcall_void(cpu, 1);
}

WIN32_IMPORT(kernel32, SleepConditionVariableSRW) {
    uint32_t ms = ARG32(2);
    if (ARG32(3)) {
        win32_set_last_error(ERROR_INVALID_PARAMETER); // no shared SRW locks in this image
        return_stdcall(cpu, 0, 4);
        return;
    }
    uint32_t *condition = guest_ptr(ARG32(0)), *lock = guest_ptr(ARG32(1));
    uint32_t sequence = __atomic_load_n(condition, __ATOMIC_RELAXED);
    struct timespec duration = { ms / 1000u, (long)(ms % 1000u) * 1000000L };
    unlock_word(lock);
    int result = futex_wait(condition, sequence, ms == INFINITE ? NULL : &duration);
    bool timed_out = result != 0 && errno == ETIMEDOUT;
    lock_word(lock);
    if (timed_out) win32_set_last_error(ERROR_TIMEOUT);
    return_stdcall(cpu, !timed_out, 4);
}

WIN32_IMPORT(kernel32, WakeAllConditionVariable) {
    uint32_t *condition = guest_ptr(ARG32(0));
    __atomic_add_fetch(condition, 1, __ATOMIC_RELAXED);
    futex_wake(condition, INT32_MAX);
    return_stdcall_void(cpu, 1);
}
