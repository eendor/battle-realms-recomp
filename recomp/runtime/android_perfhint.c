#include "android_perfhint.h"

#ifdef __ANDROID__
#include <android/log.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/syscall.h>
#include <unistd.h>

typedef struct APerformanceHintManager APerformanceHintManager;
typedef struct APerformanceHintSession APerformanceHintSession;

typedef APerformanceHintManager *(*FnGetManager)(void);
typedef APerformanceHintSession *(*FnCreateSession)(
    APerformanceHintManager *, const int32_t *, size_t, int64_t);
typedef int (*FnReportActual)(APerformanceHintSession *, int64_t);
typedef int (*FnUpdateTarget)(APerformanceHintSession *, int64_t);
typedef int (*FnSetThreads)(APerformanceHintSession *, const int32_t *, size_t);

static pthread_mutex_t g_hint_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_hint_probed;
static APerformanceHintManager *g_mgr;
static APerformanceHintSession *g_session;
static FnGetManager g_fn_get_mgr;
static FnCreateSession g_fn_create;
static FnReportActual g_fn_report;
static FnUpdateTarget g_fn_update_target;
static FnSetThreads g_fn_set_threads;
static int64_t g_target_ns = 16666667LL;
static int32_t g_tids[4];
static size_t g_tid_count;

static void probe_adpf_locked(void) {
    if (g_hint_probed) return;
    g_hint_probed = true;
    void *lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return;
    g_fn_get_mgr = (FnGetManager)dlsym(lib, "APerformanceHint_getManager");
    g_fn_create = (FnCreateSession)dlsym(lib, "APerformanceHint_createSession");
    g_fn_report = (FnReportActual)dlsym(lib, "APerformanceHint_reportActualWorkDuration");
    g_fn_update_target = (FnUpdateTarget)dlsym(lib, "APerformanceHint_updateTargetWorkDuration");
    g_fn_set_threads = (FnSetThreads)dlsym(lib, "APerformanceHint_setThreads");
    if (g_fn_get_mgr && g_fn_create && g_fn_report) {
        g_mgr = g_fn_get_mgr();
    }
}

void recomp_perfhint_register_thread(void) {
    int32_t tid = (int32_t)syscall(__NR_gettid);
    pthread_mutex_lock(&g_hint_lock);
    probe_adpf_locked();
    if (!g_mgr) {
        pthread_mutex_unlock(&g_hint_lock);
        return;
    }
    for (size_t i = 0; i < g_tid_count; ++i) {
        if (g_tids[i] == tid) {
            pthread_mutex_unlock(&g_hint_lock);
            return;
        }
    }
    if (g_tid_count < 4) {
        g_tids[g_tid_count++] = tid;
    }
    if (!g_session) {
        g_session = g_fn_create(g_mgr, g_tids, g_tid_count, g_target_ns);
        if (g_session) {
            __android_log_print(ANDROID_LOG_INFO, "recomp",
                                "ADPF performance hint session active (%zu thread(s))", g_tid_count);
        }
    } else if (g_fn_set_threads) {
        g_fn_set_threads(g_session, g_tids, g_tid_count);
    }
    pthread_mutex_unlock(&g_hint_lock);
}

void recomp_perfhint_frame_done(int64_t work_duration_ns) {
    if (work_duration_ns <= 0) return;
    // Clamp outliers (loading screens / pause) to 100 ms so ADPF stays responsive.
    if (work_duration_ns > 100000000LL) work_duration_ns = 100000000LL;
    pthread_mutex_lock(&g_hint_lock);
    if (g_session && g_fn_report) {
        g_fn_report(g_session, work_duration_ns);
    }
    pthread_mutex_unlock(&g_hint_lock);
}
void recomp_perfhint_set_target_ns(int64_t target_ns) {
    if (target_ns < 4000000LL) target_ns = 4000000LL;
    if (target_ns > 50000000LL) target_ns = 50000000LL;
    pthread_mutex_lock(&g_hint_lock);
    g_target_ns = target_ns;
    if (g_session && g_fn_update_target) {
        g_fn_update_target(g_session, g_target_ns);
    }
    pthread_mutex_unlock(&g_hint_lock);
}
#else
void recomp_perfhint_register_thread(void) {}
void recomp_perfhint_frame_done(int64_t work_duration_ns) { (void)work_duration_ns; }
void recomp_perfhint_set_target_ns(int64_t target_ns) { (void)target_ns; }
#endif
