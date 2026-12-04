// JNI bridge: runs the recompiled guest image and reports where it got to.
#include <jni.h>
#include <stdio.h>
#include <string.h>

#include "recomp_runtime.h"
#include "gles_platform.h"
#include <android/native_window_jni.h>

int         recomp_boot(const char *exe_path);
const char *recomp_stop_reason_name(void);
const char *recomp_stop_detail_text(void);
void        win32_set_install_dir(const char *path);
void        win32_set_module_path(const char *path);
void        win32_set_window_active(bool active);
void        guest_heap_stats(uint32_t *committed, uint32_t *blocks, uint32_t *in_use);
extern const size_t kRecompDispatchCount;

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeSetSurface(
        JNIEnv *env, jclass clazz, jobject surface) {
    (void)clazz;
    ANativeWindow *window = surface ? ANativeWindow_fromSurface(env, surface) : NULL;
    gles_set_window(window);
    if (window) ANativeWindow_release(window);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeSetActive(
        JNIEnv *env, jclass clazz, jboolean active) {
    (void)env; (void)clazz;
    win32_set_window_active(active == JNI_TRUE);
}

JNIEXPORT jstring JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeBoot(
        JNIEnv *env, jclass clazz, jstring exePath, jstring installDir) {
    (void)clazz;

    const char *exe = (*env)->GetStringUTFChars(env, exePath, NULL);
    if (!exe) return NULL;
    const char *dir = (*env)->GetStringUTFChars(env, installDir, NULL);
    if (!dir) {
        (*env)->ReleaseStringUTFChars(env, exePath, exe);
        return NULL;
    }

    // The guest resolves its data folders relative to its own module path, so
    // both have to be set before any guest code runs.
    win32_set_install_dir(dir);
    win32_set_module_path(exe);

    int stopped = recomp_boot(exe);

    uint32_t committed = 0, blocks = 0, in_use = 0;
    guest_heap_stats(&committed, &blocks, &in_use);

    char report[4096];
    snprintf(report, sizeof(report),
             "recompiled functions: %zu\n"
             "guest image: %s\n"
             "install dir: %s\n"
             "\n"
             "result: %s\n"
             "reason: %s\n"
             "detail: %s\n"
             "\n"
             "guest heap: %u KiB committed, %u blocks, %u KiB in use\n",
             kRecompDispatchCount, exe, dir,
             stopped ? "stopped early" : "ran to completion",
             recomp_stop_reason_name(), recomp_stop_detail_text(),
             committed / 1024u, blocks, in_use / 1024u);

    (*env)->ReleaseStringUTFChars(env, exePath, exe);
    (*env)->ReleaseStringUTFChars(env, installDir, dir);
    return (*env)->NewStringUTF(env, report);
}
