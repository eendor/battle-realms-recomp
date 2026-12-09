// The packaged Kopper build uses five Android platform helpers. Keep it in the
// app namespace: tracing and property reads have NDK equivalents, and the
// driver must use its fallback allocator rather than opening a private HAL.
#include <android/trace.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/system_properties.h>

int property_get(const char *key, char *value, const char *fallback) {
    int size = __system_property_get(key, value);
    if (!size && fallback) {
        strlcpy(value, fallback, PROP_VALUE_MAX);
        size = (int)strlen(value);
    }
    return size;
}

uint64_t atrace_get_enabled_tags(void) { return ATrace_isEnabled() ? (1ull << 1) : 0; }
void atrace_begin_body(const char *name) { ATrace_beginSection(name); }
void atrace_end_body(void) { ATrace_endSection(); }

struct hw_module_t;
int hw_get_module(const char *name, const struct hw_module_t **module) {
    (void)name;
    if (module) *module = NULL;
    return -ENOENT;
}
