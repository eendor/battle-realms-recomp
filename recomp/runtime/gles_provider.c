#ifdef RECOMP_PACKAGED_GPU
#define RECOMP_DEFINE_DISPATCH
#include "gles_provider.h"
#include "gles_driver_order.h"
#include "recomp_profile.h"

#include <EGL/eglext.h>
#include <EGL/eglext_angle.h>
#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

GlesDispatch br_gpu;
static GpuProvider preference, current;
static char native_dir[PATH_MAX], cache_dir[PATH_MAX], trial[PATH_MAX];
static const char *const names[] = {"Auto", "Android EGL", "ANGLE/Vulkan", "Zink/Vulkan"};
// Keep each provider loaded for the life of the process: the driver may own
// TLS destructors or background threads even after its last EGL context.
static void *egl_lib[4], *gl_lib[4];

const char *gles_provider_name(GpuProvider provider) { return names[provider]; }
const char *gles_provider_cache_dir(void) { return cache_dir; }

void gles_provider_configure(int pref, const char *libs, const char *cache) {
    preference = pref >= GPU_AUTO && pref <= GPU_ZINK ? (GpuProvider)pref : GPU_AUTO;
    snprintf(native_dir, sizeof(native_dir), "%s", libs);
    snprintf(cache_dir, sizeof(cache_dir), "%s", cache);
}

static bool device_has_driver_properties(VkPhysicalDevice dev,
                                         PFN_vkEnumerateDeviceExtensionProperties enumerate) {
    uint32_t count = 0;
    if (!enumerate || enumerate(dev, NULL, &count, NULL) != VK_SUCCESS || !count) return false;
    VkExtensionProperties *props = calloc(count, sizeof(*props));
    if (!props) return false;
    bool found = false;
    if (enumerate(dev, NULL, &count, props) == VK_SUCCESS) {
        for (uint32_t i = 0; i < count; ++i)
            if (!strcmp(props[i].extensionName, VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME)) {
                found = true;
                break;
            }
    }
    free(props);
    return found;
}

// Android selects the hardware ICD. A Mali or Adreno vendor ID alone does not
// distinguish PanVK/Turnip from a proprietary driver. Ask Vulkan for the ID.
static bool probe_vulkan(bool *mesa) {
    void *lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return false;
    PFN_vkGetInstanceProcAddr get = dlsym(lib, "vkGetInstanceProcAddr");
    PFN_vkCreateInstance create = get ? (PFN_vkCreateInstance)get(NULL, "vkCreateInstance") : NULL;
    PFN_vkEnumerateInstanceVersion version = get ?
        (PFN_vkEnumerateInstanceVersion)get(NULL, "vkEnumerateInstanceVersion") : NULL;
    uint32_t api = VK_API_VERSION_1_0;
    if (version && version(&api) != VK_SUCCESS) api = VK_API_VERSION_1_0;
    if (api > VK_API_VERSION_1_2) api = VK_API_VERSION_1_2;
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                             .pApplicationName = "Battle Realms", .apiVersion = api};
    VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                 .pApplicationInfo = &app};
    VkInstance instance;
    bool hardware = false;
    if (create && create(&info, NULL, &instance) == VK_SUCCESS) {
        PFN_vkEnumeratePhysicalDevices enumerate =
            (PFN_vkEnumeratePhysicalDevices)get(instance, "vkEnumeratePhysicalDevices");
        PFN_vkGetPhysicalDeviceProperties properties =
            (PFN_vkGetPhysicalDeviceProperties)get(instance, "vkGetPhysicalDeviceProperties");
        PFN_vkGetPhysicalDeviceProperties2 properties2 = api >= VK_API_VERSION_1_1 ?
            (PFN_vkGetPhysicalDeviceProperties2)get(instance, "vkGetPhysicalDeviceProperties2") : NULL;
        PFN_vkEnumerateDeviceExtensionProperties extensions =
            (PFN_vkEnumerateDeviceExtensionProperties)get(instance, "vkEnumerateDeviceExtensionProperties");
        VkPhysicalDevice devices[16];
        uint32_t count = sizeof(devices) / sizeof(devices[0]);
        VkResult result = enumerate(instance, &count, devices);
        if (result == VK_SUCCESS || result == VK_INCOMPLETE) {
            for (uint32_t i = 0; i < count; ++i) {
                VkPhysicalDeviceProperties gpu;
                properties(devices[i], &gpu);
                if (gpu.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) continue;
                hardware = true;
                if (!properties2 || (gpu.apiVersion < VK_API_VERSION_1_2 &&
                    !device_has_driver_properties(devices[i], extensions))) continue;
                VkPhysicalDeviceDriverProperties driver = {
                    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
                VkPhysicalDeviceProperties2 full = {
                    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &driver};
                properties2(devices[i], &full);
                recomp_android_log(ANDROID_LOG_INFO, "recomp", "Vulkan: %s, %s (driver ID %u)",
                                   gpu.deviceName, driver.driverName, (unsigned)driver.driverID);
                *mesa |= driver.driverID == VK_DRIVER_ID_MESA_TURNIP ||
                         driver.driverID == VK_DRIVER_ID_MESA_PANVK ||
                         driver.driverID == VK_DRIVER_ID_MESA_RADV;
            }
        }
        ((PFN_vkDestroyInstance)get(instance, "vkDestroyInstance"))(instance, NULL);
    }
    dlclose(lib);
    return hardware;
}

unsigned gles_provider_order(GpuProvider order[3]) {
    bool mesa = false;
    bool hardware = preference != GPU_SYSTEM && probe_vulkan(&mesa);
    return gles_driver_order(preference, hardware, mesa, order);
}

static void *open_library(const char *name, bool packaged) {
    char path[PATH_MAX];
    if (packaged) {
        if (!native_dir[0] || snprintf(path, sizeof(path), "%s/%s", native_dir, name) >= (int)sizeof(path))
            return NULL;
        name = path;
    }
    void *lib = dlopen(name, RTLD_LOCAL | RTLD_NOW);
    if (!lib) recomp_android_log(ANDROID_LOG_WARN, "recomp", "Graphics library %s: %s", name, dlerror());
    return lib;
}

void gles_provider_finish_trial(void) {
    if (trial[0]) unlink(trial);
    trial[0] = '\0';
}

static bool begin_trial(GpuProvider provider) {
    if (provider == GPU_SYSTEM || !cache_dir[0]) return true;
    // If a third-party driver killed the process during startup, skip it on
    // the next launch. Normal EGL failures are handled in this launch.
    if (snprintf(trial, sizeof(trial), "%s/br-gpu-start-%d", cache_dir, (int)provider)
            >= (int)sizeof(trial)) {
        trial[0] = '\0';
        return true;
    }
    int fd = open(trial, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0) {
        close(fd);
        return true;
    }
    bool previous = access(trial, F_OK) == 0;
    gles_provider_finish_trial();
    if (previous)
        recomp_android_log(ANDROID_LOG_WARN, "recomp", "Skipping interrupted %s startup", names[provider]);
    return !previous;
}

bool gles_provider_open(GpuProvider provider) {
    if (!begin_trial(provider)) return false;
    br_gpu = (GlesDispatch){0};
    current = provider;
    bool packaged = provider != GPU_SYSTEM;
    if (provider != GPU_ZINK && !gl_lib[provider])
        gl_lib[provider] = open_library(packaged ? "libGLESv2_angle.so" : "libGLESv3.so", packaged);
    if (provider != GPU_ZINK && !gl_lib[provider]) return false;
    if (!egl_lib[provider]) {
        const char *lib = provider == GPU_SYSTEM ? "libEGL.so" :
                          provider == GPU_ZINK ? "libEGL_mesa.so" : "libEGL_angle.so";
        egl_lib[provider] = open_library(lib, packaged);
    }
    if (!egl_lib[provider]) return false;
#define BR_EGL(fn) if (!(br_gpu.fn = dlsym(egl_lib[provider], #fn))) return false;
#define BR_GL(fn)
#include "gles_calls.inc"
#undef BR_EGL
#undef BR_GL
    return true;
}

typedef struct { const char *key; char *previous; bool changed; } MesaSetting;
static MesaSetting mesa_settings[] = {
    {.key = "MESA_LOADER_DRIVER_OVERRIDE"}, {.key = "MESA_SHADER_CACHE_DIR"}
};

static void set_mesa_setting(MesaSetting *setting, const char *value) {
    const char *previous = getenv(setting->key);
    if (previous && !(setting->previous = strdup(previous))) return;
    setting->changed = setenv(setting->key, value, 1) == 0;
}

void gles_provider_restore_env(void) {
    for (unsigned i = 0; i < sizeof(mesa_settings) / sizeof(mesa_settings[0]); ++i) {
        MesaSetting *setting = &mesa_settings[i];
        if (setting->changed) {
            if (setting->previous) setenv(setting->key, setting->previous, 1);
            else unsetenv(setting->key);
        }
        free(setting->previous);
        setting->previous = NULL;
        setting->changed = false;
    }
}

EGLDisplay gles_provider_display(GpuProvider provider) {
    if (provider == GPU_ANGLE) {
        PFNEGLGETPLATFORMDISPLAYEXTPROC platform =
            (PFNEGLGETPLATFORMDISPLAYEXTPROC)br_gpu.eglGetProcAddress("eglGetPlatformDisplayEXT");
        const EGLint attrs[] = {EGL_PLATFORM_ANGLE_TYPE_ANGLE, EGL_PLATFORM_ANGLE_TYPE_VULKAN_ANGLE,
                                EGL_NONE};
        return platform ? platform(EGL_PLATFORM_ANGLE_ANGLE, EGL_DEFAULT_DISPLAY, attrs) : EGL_NO_DISPLAY;
    }
    if (provider == GPU_ZINK) {
        set_mesa_setting(&mesa_settings[0], "zink");
        if (cache_dir[0]) set_mesa_setting(&mesa_settings[1], cache_dir);
    }
    return br_gpu.eglGetDisplay(EGL_DEFAULT_DISPLAY);
}

void *gles_provider_proc(const char *name) {
    void *entry = gl_lib[current] ? dlsym(gl_lib[current], name) : NULL;
    return entry ? entry : (void *)br_gpu.eglGetProcAddress(name);
}

bool gles_provider_bind(GpuProvider provider) {
#define BR_EGL(fn)
#define BR_GL(fn) if (!(br_gpu.fn = gles_provider_proc(#fn))) { \
    recomp_android_log(ANDROID_LOG_WARN, "recomp", "%s missing %s", names[provider], #fn); return false; }
#include "gles_calls.inc"
#undef BR_EGL
#undef BR_GL
    const char *renderer = (const char *)br_gpu.glGetString(GL_RENDERER);
    GLint major = 0;
    br_gpu.glGetIntegerv(GL_MAJOR_VERSION, &major);
    if (!renderer || major < 3) return false;
    if (provider == GPU_SYSTEM) return true;
    if (strcasestr(renderer, "llvmpipe") || strcasestr(renderer, "lavapipe") ||
        strcasestr(renderer, "softpipe") || strcasestr(renderer, "swiftshader")) return false;
    return provider == GPU_ZINK ? strcasestr(renderer, "zink") != NULL :
           strstr(renderer, "ANGLE") && strcasestr(renderer, "Vulkan");
}
#endif
