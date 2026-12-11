// JNI bridge: runs the recompiled guest image and reports where it got to.
#include <jni.h>
#include <stdio.h>
#include <string.h>

#include "recomp_runtime.h"
#include "recomp_diag.h"
#include "recomp_profile.h"
#include "game_touch.h"
#include "gles_platform.h"
#include "gles_provider.h"
#include "hardware_input.h"
#include "pvp_tunnel.h"
#include <android/native_window_jni.h>
#include <android/input.h>
#include <pthread.h>

int         recomp_boot(const char *exe_path);
const char *recomp_stop_reason_name(void);
const char *recomp_stop_detail_text(void);
void        win32_set_install_dir(const char *path);
void        win32_set_runtime_dir(const char *path);
void        win32_set_mod_pack(const char *path);
void        win32_set_module_path(const char *path);
void        win32_set_window_active(bool active);
void        win32_set_sound_paused(bool paused);
void        d3d_set_fps_limit(int fps);
void        d3d_reset_frame_clock(void);
void        d3d_set_stretch_to_fill(bool stretch);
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
    if (!active) recomp_touch_cancel();
    d3d_reset_frame_clock();  // Don't report time spent paused as a slow frame.
    win32_set_window_active(active == JNI_TRUE);
    // Silence the game while it is minimized or behind another app (#19).
    win32_set_sound_paused(active != JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeSetTouchLayout(
        JNIEnv *env, jclass clazz, jint left, jint top, jint right, jint bottom, jfloat density) {
    (void)env; (void)clazz;
    gles_set_insets((GlesRect){left, top, right, bottom});
    recomp_touch_enable(density);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeTouch(
        JNIEnv *env, jclass clazz, jint action, jint count, jfloat x, jfloat y,
        jfloat x2, jfloat y2, jlong time_ms) {
    (void)env; (void)clazz;
    recomp_touch_event(action, count, x, y, x2, y2, time_ms);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeBack(JNIEnv *env, jclass clazz) {
    (void)env; (void)clazz;
    recomp_touch_back();
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeKey(
        JNIEnv *env, jclass clazz, jint kind, jint ch) {
    (void)env; (void)clazz;
    recomp_touch_key(kind, (uint32_t)ch);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeHardwareKey(
        JNIEnv *env, jclass clazz, jint dik, jboolean down, jlong time_ms) {
    (void)env; (void)clazz;
    recomp_hardware_key((unsigned)dik, down == JNI_TRUE, (uint32_t)time_ms);
}

// Mouse primary-button state. Only touched from the Android UI thread.
static bool mouse_left_down, mouse_right_down, mouse_middle_down, mouse_orbit_down;

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeResetHardwareInput(JNIEnv *env, jclass clazz) {
    (void)env; (void)clazz;
    recomp_hardware_reset();
    mouse_right_down = false;
    recomp_touch_mouse_hover(-1, -1);
    if (mouse_left_down || mouse_middle_down || mouse_orbit_down) {
        recomp_touch_cancel();
        mouse_left_down = mouse_middle_down = mouse_orbit_down = false;
    }
}

// Mouse input, with desktop rules. Left click selects, left drag draws a
// selection box, right click issues the contextual order, the wheel zooms.
// Hover moves the guest cursor and the building placement preview.
// Android MotionEvent action values, as game_touch.c expects them.
enum { MOUSE_ACTION_DOWN = 0, MOUSE_ACTION_UP = 1, MOUSE_ACTION_MOVE = 2, MOUSE_ACTION_CANCEL = 3 };
enum { MOUSE_BUTTON_PRIMARY = 1, MOUSE_BUTTON_SECONDARY = 2, MOUSE_BUTTON_TERTIARY = 4 };

static void mouse_pointer(int action, float x, float y, int64_t time_ms) {
    recomp_touch_mouse_button(action, x, y, time_ms);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeMouse(
        JNIEnv *env, jclass clazz, jfloat x, jfloat y, jint buttons, jfloat wheel, jint meta, jlong time_ms) {
    (void)env; (void)clazz;
    bool right = (buttons & MOUSE_BUTTON_SECONDARY) != 0;
    if (right && !mouse_right_down) {
        uint32_t mods = 0;
        if (meta & AMETA_SHIFT_ON) mods |= TOUCH_MOD_SHIFT;
        if (meta & AMETA_CTRL_ON) mods |= TOUCH_MOD_CTRL;
        if (meta & AMETA_ALT_ON) mods |= TOUCH_MOD_ALT;
        recomp_touch_mouse_order(x, y, mods);
    }
    mouse_right_down = right;
    if (wheel != 0) recomp_touch_mouse_wheel(wheel);
    // Middle drag pans the camera; Alt/Shift+Middle drag orbits & tilts 3D view (#35).
    // Ignored while the left button owns the pointer.
    bool middle = (buttons & MOUSE_BUTTON_TERTIARY) != 0 && !mouse_left_down;
    bool want_orbit = middle && (mouse_orbit_down || (!mouse_middle_down && (meta & (AMETA_ALT_ON | AMETA_SHIFT_ON)) != 0));
    if (want_orbit) {
        if (!mouse_orbit_down) recomp_touch_mouse_orbit(MOUSE_ACTION_DOWN, x, y, time_ms);
        else recomp_touch_mouse_orbit(MOUSE_ACTION_MOVE, x, y, time_ms);
        mouse_orbit_down = true;
        return;
    } else if (mouse_orbit_down) {
        recomp_touch_mouse_orbit(MOUSE_ACTION_UP, x, y, time_ms);
        mouse_orbit_down = false;
    }
    if (middle && !mouse_middle_down) recomp_touch_mouse_pan(MOUSE_ACTION_DOWN, x, y, time_ms);
    else if (middle) recomp_touch_mouse_pan(MOUSE_ACTION_MOVE, x, y, time_ms);
    else if (mouse_middle_down) recomp_touch_mouse_pan(MOUSE_ACTION_UP, x, y, time_ms);
    mouse_middle_down = middle;
    if (middle) return;
    bool left = (buttons & MOUSE_BUTTON_PRIMARY) != 0;
    if (left && !mouse_left_down) {
        mouse_pointer(MOUSE_ACTION_DOWN, x, y, time_ms);
    } else if (left) {
        mouse_pointer(MOUSE_ACTION_MOVE, x, y, time_ms);
    } else if (mouse_left_down) {
        mouse_pointer(MOUSE_ACTION_UP, x, y, time_ms);
    }
    if (!left) recomp_touch_mouse_hover(x, y);
    mouse_left_down = left;
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeMouseLeave(JNIEnv *env, jclass clazz) {
    (void)env; (void)clazz;
    mouse_right_down = false;
    recomp_touch_mouse_hover(-1, -1);
    if (mouse_left_down || mouse_middle_down || mouse_orbit_down) {
        mouse_pointer(MOUSE_ACTION_CANCEL, 0, 0, 0);
        mouse_left_down = mouse_middle_down = mouse_orbit_down = false;
    }
}

JNIEXPORT jint JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeTextInputSerial(JNIEnv *env, jclass clazz) {
    (void)env; (void)clazz;
    return (jint)recomp_touch_text_input_serial();
}

JNIEXPORT jboolean JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeHasGuestFrame(JNIEnv *env, jclass clazz) {
    (void)env; (void)clazz;
    return recomp_boot_has_presented() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeSetFpsLimit(JNIEnv *env, jclass clazz, jint fps) {
    (void)env; (void)clazz;
    d3d_set_fps_limit((int)fps);
}

JNIEXPORT jint JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeGetLiveFpsX10(JNIEnv *env, jclass clazz) {
    (void)env; (void)clazz;
    return recomp_diag_live_fps_x10();
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeConfigureGraphics(
        JNIEnv *env, jclass clazz, jint provider, jstring lib_dir, jstring cache_dir) {
    (void)clazz;
    const char *libs = (*env)->GetStringUTFChars(env, lib_dir, NULL);
    if (!libs) return;
    const char *cache = (*env)->GetStringUTFChars(env, cache_dir, NULL);
    if (cache) {
        gles_provider_configure(provider, libs, cache);
        (*env)->ReleaseStringUTFChars(env, cache_dir, cache);
    }
    (*env)->ReleaseStringUTFChars(env, lib_dir, libs);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeSetRenderScale(JNIEnv *env, jclass clazz, jint percent) {
    (void)env; (void)clazz;
    gles_set_render_scale((int)percent);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeSetStretchToFill(JNIEnv *env, jclass clazz, jboolean stretch) {
    (void)env; (void)clazz;
    d3d_set_stretch_to_fill(stretch == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeSetGlesBar(JNIEnv *env, jclass clazz, jboolean enabled) {
    (void)env; (void)clazz;
    recomp_touch_set_gles_bar(enabled == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeSetOrderMods(JNIEnv *env, jclass clazz, jint mods) {
    (void)env; (void)clazz;
    recomp_touch_set_order_mods((uint32_t)mods);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeSetMapRotation(JNIEnv *env, jclass clazz, jboolean enabled) {
    (void)env; (void)clazz;
    recomp_touch_set_map_rotation(enabled == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeSetCamera3d(JNIEnv *env, jclass clazz, jboolean enabled) {
    (void)env; (void)clazz;
    recomp_touch_set_camera_3d(enabled == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeResetCamera(JNIEnv *env, jclass clazz) {
    (void)env; (void)clazz;
    recomp_touch_reset_camera();
}

JNIEXPORT jint JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeGetHudState(JNIEnv *env, jclass clazz) {
    (void)env; (void)clazz;
    return (jint)recomp_touch_hud_state();
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeFlushDiagnostics(JNIEnv *env, jclass clazz) {
    (void)env; (void)clazz;
    recomp_diag_flush();
}

static pthread_mutex_t g_pvp_jni_lock = PTHREAD_MUTEX_INITIALIZER;
static JavaVM *g_pvp_jvm = NULL;
static jclass g_pvp_class = NULL;
static jmethodID g_pvp_send_method = NULL;

static void jni_pvp_send(const uint8_t *frame, size_t len) {
    if (!frame || len < 8 || len > 16384) return;
    pthread_mutex_lock(&g_pvp_jni_lock);
    JavaVM *vm = g_pvp_jvm;
    jclass cls = g_pvp_class;
    jmethodID mid = g_pvp_send_method;
    pthread_mutex_unlock(&g_pvp_jni_lock);
    if (!vm || !cls || !mid) return;

    JNIEnv *env = NULL;
    bool attached = false;
    jint rc = (*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6);
    if (rc == JNI_EDETACHED) {
        if ((*vm)->AttachCurrentThread(vm, &env, NULL) != 0) return;
        attached = true;
    } else if (rc != JNI_OK || !env) {
        return;
    }
    jbyteArray arr = (*env)->NewByteArray(env, (jsize)len);
    if (arr) {
        (*env)->SetByteArrayRegion(env, arr, 0, (jsize)len, (const jbyte *)frame);
        (*env)->CallStaticVoidMethod(env, cls, mid, arr);
        (*env)->DeleteLocalRef(env, arr);
    }
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (attached) (*vm)->DetachCurrentThread(vm);
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_OnlinePvp_nativeSetSlot(JNIEnv *env, jclass clazz, jint slot) {
    if (slot > 0) {
        pthread_mutex_lock(&g_pvp_jni_lock);
        if (!g_pvp_jvm) (*env)->GetJavaVM(env, &g_pvp_jvm);
        if (!g_pvp_class) g_pvp_class = (*env)->NewGlobalRef(env, clazz);
        if (!g_pvp_send_method && g_pvp_class) {
            g_pvp_send_method = (*env)->GetStaticMethodID(env, g_pvp_class, "onNativeSend", "([B)V");
        }
        pthread_mutex_unlock(&g_pvp_jni_lock);
        pvp_tunnel_set_send_callback(jni_pvp_send);
    }
    pvp_tunnel_set_slot((uint8_t)(slot > 0 && slot <= 250 ? slot : 0));
}

JNIEXPORT void JNICALL
Java_org_battlerealms_recomp_OnlinePvp_nativeOnPacket(JNIEnv *env, jclass clazz, jbyteArray frame, jint len) {
    (void)clazz;
    if (!frame || len < 8 || len > 16384) return;
    uint8_t buf[16384];
    (*env)->GetByteArrayRegion(env, frame, 0, len, (jbyte *)buf);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        return;
    }
    pvp_tunnel_on_packet(buf, (size_t)len);
}

JNIEXPORT jstring JNICALL
Java_org_battlerealms_recomp_BootActivity_nativeBoot(
        JNIEnv *env, jclass clazz, jstring exePath, jstring installDir, jstring runtimeDir, jstring modPack,
        jboolean profileBoot, jboolean auditDraws, jboolean traceTouch) {
    (void)clazz;

    const char *exe = (*env)->GetStringUTFChars(env, exePath, NULL);
    if (!exe) return NULL;
    const char *dir = (*env)->GetStringUTFChars(env, installDir, NULL);
    if (!dir) {
        (*env)->ReleaseStringUTFChars(env, exePath, exe);
        return NULL;
    }
    const char *rdir = (*env)->GetStringUTFChars(env, runtimeDir, NULL);
    const char *mod = rdir ? (*env)->GetStringUTFChars(env, modPack, NULL) : NULL;
    if (!mod) {
        if (rdir) (*env)->ReleaseStringUTFChars(env, runtimeDir, rdir);
        (*env)->ReleaseStringUTFChars(env, installDir, dir);
        (*env)->ReleaseStringUTFChars(env, exePath, exe);
        return NULL;
    }
    win32_set_mod_pack(mod);
    (*env)->ReleaseStringUTFChars(env, modPack, mod);

    // The guest resolves its data folders relative to its own module path, so
    // both have to be set before any guest code runs.
    win32_set_install_dir(dir);
    win32_set_runtime_dir(rdir ? rdir : "");
    win32_set_module_path(exe);
    gles_latch_mobile_mode();
    recomp_boot_profile_options(profileBoot == JNI_TRUE, auditDraws == JNI_TRUE);
    recomp_touch_trace(traceTouch == JNI_TRUE);

    int stopped = recomp_boot(exe);
    recomp_diag_record_stop(recomp_stop_reason_name(), recomp_stop_detail_text());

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

    if (rdir) (*env)->ReleaseStringUTFChars(env, runtimeDir, rdir);
    (*env)->ReleaseStringUTFChars(env, exePath, exe);
    (*env)->ReleaseStringUTFChars(env, installDir, dir);
    return (*env)->NewStringUTF(env, report);
}
