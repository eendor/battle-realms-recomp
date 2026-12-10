#include "gles_blob_cache.h"
#include <EGL/eglext.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static char root[260];
const char *gles_provider_cache_dir(void) { return root; }
EGLint test_eglGetError(void) { return EGL_SUCCESS; }
static EGLSetBlobFuncANDROID set_fn;
static EGLGetBlobFuncANDROID get_fn;
static const char *version = "1.5 (ANGLE 2.1.1 git hash: test)";
static void set_funcs(EGLDisplay d, EGLSetBlobFuncANDROID s, EGLGetBlobFuncANDROID g) { (void)d; set_fn = s; get_fn = g; }
static const char *query(EGLDisplay d, EGLint name) {
    (void)d;
    if (name == EGL_EXTENSIONS) return "EGL_KHR_x EGL_ANDROID_blob_cache";
    if (name == EGL_VERSION) return version;
    return "Google Inc. (ARM)";
}
static void *proc(const char *name) {
    if (!strcmp(name, "eglSetBlobCacheFuncsANDROID")) return (void *)set_funcs;
    if (!strcmp(name, "eglQueryString")) return (void *)query;
    return NULL;
}
static void value_for(int i, unsigned char *buf, int size) { for (int k = 0; k < size; ++k) buf[k] = (unsigned char)(i * 31 + k * 7); }
static int size_for(int i) { return i == 3 ? 3 << 20 : 100 + i * 997; }

int main(int argc, char **argv) {
    snprintf(root, sizeof(root), "%s", argv[2]);
    if (argc > 3) version = argv[3];
    assert(gles_blob_cache_attach((EGLDisplay)1, proc));
    unsigned char key[20], *buf = malloc(4 << 20), *got = malloc(4 << 20);
    if (!strcmp(argv[1], "write")) {
        for (int i = 0; i < 6; ++i) {
            memset(key, i, sizeof key);
            value_for(i, buf, size_for(i));
            set_fn(key, sizeof key, buf, size_for(i));
            assert(get_fn(key, sizeof key, NULL, 0) == size_for(i));
        }
        memset(key, 5, sizeof key);
        set_fn(key, sizeof key, buf, 0);                    // erase entry 5
        assert(get_fn(key, sizeof key, NULL, 0) == 0);
        Sleep(1500);                                        // writer thread flushes
        puts("write ok");
        return 0;
    }
    if (!strcmp(argv[1], "read")) {
        for (int i = 0; i < 6; ++i) {
            memset(key, i, sizeof key);
            int expect = i == 5 ? 0 : size_for(i);
            int n = get_fn(key, sizeof key, NULL, 0);
            if (n != expect) { printf("entry %d size %d want %d\n", i, n, expect); return 1; }
            if (!n) continue;
            assert(get_fn(key, sizeof key, got, n - 1) == n);  // too small: size only
            assert(get_fn(key, sizeof key, got, n) == n);
            value_for(i, buf, n);
            if (memcmp(got, buf, n)) { printf("entry %d data mismatch\n", i); return 1; }
        }
        memset(key, 9, sizeof key);
        assert(get_fn(key, sizeof key, got, 100) == 0);       // never stored
        puts("read ok");
        return 0;
    }
    if (!strcmp(argv[1], "corrupt")) {                       // entry 1's file was damaged
        memset(key, 1, sizeof key);
        assert(get_fn(key, sizeof key, NULL, 0) == 0);
        memset(key, 2, sizeof key);
        assert(get_fn(key, sizeof key, NULL, 0) == size_for(2));
        puts("corrupt ok");
        return 0;
    }
    if (!strcmp(argv[1], "empty")) {                         // another ANGLE version
        for (int i = 0; i < 5; ++i) { memset(key, i, sizeof key); assert(get_fn(key, sizeof key, NULL, 0) == 0); }
        puts("version ok");
        return 0;
    }
    return 2;
}
