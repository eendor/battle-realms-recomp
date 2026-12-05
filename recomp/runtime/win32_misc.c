// The small system modules: GDI, multimedia timers, registry, IME, shell,
// RPC UUIDs, and the Steam and Discord SDKs.
//
// Win32 modules here are stdcall. The Steam and Discord SDK exports are cdecl,
// so those return with return_cdecl and leave their arguments for the caller.
#include "recomp_runtime.h"
#include "win32_abi.h"
#include "gles_platform.h"

#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

uint32_t guest_alloc_zeroed(uint32_t size);

// ---------------------------------------------------------------------------
// GDI32
// ---------------------------------------------------------------------------
// Stock objects are only ever handed back to GDI or stored in a window class;
// the game draws everything through Direct3D. Distinct non-zero handles are
// all it needs.
WIN32_IMPORT(gdi32, GetStockObject) {
    return_stdcall(cpu, 0x00060000u | ((ARG32(0) & 0xFFu) + 1u), 1);
}

WIN32_IMPORT(gdi32, DeleteObject) {
    return_stdcall(cpu, 1, 1);
}

// The final GLES pass applies the requested ramp to the game's pixels.
WIN32_IMPORT(gdi32, SetDeviceGammaRamp) {
    uint32_t ramp = ARG32(1);
    if (ramp) gles_set_gamma(guest_ptr(ramp));
    return_stdcall(cpu, ramp != 0, 2);
}

// ---------------------------------------------------------------------------
// WINMM timers
// ---------------------------------------------------------------------------
WIN32_IMPORT(winmm, timeGetTime) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return_stdcall(cpu, (uint32_t)((uint64_t)ts.tv_sec * 1000ull +
                                   (uint64_t)ts.tv_nsec / 1000000ull), 0);
}

// The monotonic clock already has millisecond resolution or better.
WIN32_IMPORT(winmm, timeBeginPeriod) { return_stdcall(cpu, 0, 1); }
WIN32_IMPORT(winmm, timeEndPeriod)   { return_stdcall(cpu, 0, 1); }

// ---------------------------------------------------------------------------
// ADVAPI32 registry
// ---------------------------------------------------------------------------
// An in-memory registry. The shipped game keeps its settings in its own
// files, and reads the registry only for optional values with defaults, so
// keys start absent. Values the game writes are kept for the session and read
// back consistently. Persisting them is a later step.
#define MAX_REG_VALUES 256
#define HKEY_BASE      0x00070000u

typedef struct {
    char     key[256];
    char     name[128];
    uint32_t type;
    uint32_t size;
    uint8_t  data[512];
} RegValue;

static RegValue g_reg[MAX_REG_VALUES];
static uint32_t g_reg_count = 0;

#define MAX_REG_KEYS 64
static char     g_reg_keys[MAX_REG_KEYS][256];
static uint32_t g_reg_key_count = 0;

static uint32_t reg_key_handle(const char *path) {
    for (uint32_t i = 0; i < g_reg_key_count; ++i)
        if (strcasecmp(g_reg_keys[i], path) == 0) return HKEY_BASE | (i + 1);
    if (g_reg_key_count >= MAX_REG_KEYS) return 0;
    snprintf(g_reg_keys[g_reg_key_count], sizeof(g_reg_keys[0]), "%s", path);
    return HKEY_BASE | ++g_reg_key_count;
}

static const char *reg_key_path(uint32_t handle) {
    if ((handle & 0xFFFF0000u) != HKEY_BASE) return NULL;
    uint32_t index = (handle & 0xFFFFu);
    return (index && index <= g_reg_key_count) ? g_reg_keys[index - 1] : NULL;
}

static int reg_key_exists(const char *path) {
    for (uint32_t i = 0; i < g_reg_key_count; ++i)
        if (strcasecmp(g_reg_keys[i], path) == 0) return 1;
    return 0;
}

// Predefined roots (HKEY_CLASSES_ROOT = 0x80000000 ...) or an opened key.
static void reg_full_path(uint32_t parent, uint32_t subkey, char *out, size_t size) {
    const char *base = reg_key_path(parent);
    char root[32];
    if (!base) { snprintf(root, sizeof(root), "%08x", parent); base = root; }
    const char *sub = subkey ? (const char *)recomp_ptr(subkey) : "";
    if (*sub) snprintf(out, size, "%s\\%s", base, sub);
    else      snprintf(out, size, "%s", base);
}

static RegValue *reg_find(const char *key, const char *name) {
    for (uint32_t i = 0; i < g_reg_count; ++i)
        if (strcasecmp(g_reg[i].key, key) == 0 && strcasecmp(g_reg[i].name, name) == 0)
            return &g_reg[i];
    return NULL;
}

// (hKey, lpSubKey, ulOptions, samDesired, phkResult)
WIN32_IMPORT(advapi32, RegOpenKeyExA) {
    char path[512];
    reg_full_path(ARG32(0), ARG32(1), path, sizeof(path));
    uint32_t out = ARG32(4);
    if (!reg_key_exists(path)) {
        if (out) recomp_write32(out, 0);
        return_stdcall(cpu, ERROR_FILE_NOT_FOUND, 5);
        return;
    }
    if (out) recomp_write32(out, reg_key_handle(path));
    return_stdcall(cpu, ERROR_SUCCESS, 5);
}

// (hKey, lpSubKey, Reserved, lpClass, dwOptions, samDesired, lpSecurityAttributes,
//  phkResult, lpdwDisposition)
WIN32_IMPORT(advapi32, RegCreateKeyExA) {
    char path[512];
    reg_full_path(ARG32(0), ARG32(1), path, sizeof(path));
    int existed = reg_key_exists(path);
    uint32_t handle = reg_key_handle(path);
    if (ARG32(7)) recomp_write32(ARG32(7), handle);
    // REG_CREATED_NEW_KEY = 1, REG_OPENED_EXISTING_KEY = 2
    if (ARG32(8)) recomp_write32(ARG32(8), existed ? 2u : 1u);
    return_stdcall(cpu, handle ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY, 9);
}

WIN32_IMPORT(advapi32, RegCloseKey) {
    return_stdcall(cpu, ERROR_SUCCESS, 1);
}

// (hKey, lpValueName, Reserved, lpType, lpData, lpcbData)
static void query_registry(Cpu *cpu, bool wide) {
    const char *key = reg_key_path(ARG32(0));
    uint32_t input = ARG32(1);
    const char *name = input ? guest_ptr(input) : "";
    char narrow[sizeof(g_reg[0].name)] = "";
    if (wide && input) {
        unsigned i = 0;
        while (i + 1 < sizeof(narrow)) {
            uint16_t unit = recomp_read16(input + 2 * i);
            if (!unit) break;
            narrow[i++] = unit < 256 ? (char)unit : '?';
        }
        name = narrow;
    }
    uint32_t type_out = ARG32(3), data_out = ARG32(4), size_ptr = ARG32(5);
    RegValue *value = key ? reg_find(key, name) : NULL;
    if (!value) { return_stdcall(cpu, ERROR_FILE_NOT_FOUND, 6); return; }

    if (type_out) recomp_write32(type_out, value->type);
    if (size_ptr) {
        uint32_t capacity = recomp_read32(size_ptr);
        bool text = wide && (value->type == 1 || value->type == 2 || value->type == 7);
        uint32_t size = value->size * (text ? 2 : 1);
        recomp_write32(size_ptr, size);
        if (data_out) {
            // ERROR_MORE_DATA (234) when the buffer is too small.
            if (capacity < size) { return_stdcall(cpu, 234u, 6); return; }
            if (text) {
                for (unsigned i = 0; i < value->size; ++i)
                    recomp_write16(data_out + 2 * i, value->data[i]);
            } else memcpy(recomp_ptr(data_out), value->data, size);
        }
    }
    return_stdcall(cpu, ERROR_SUCCESS, 6);
}

WIN32_IMPORT(advapi32, RegQueryValueExA) { query_registry(cpu, false); }
WIN32_IMPORT(advapi32, RegQueryValueExW) { query_registry(cpu, true); }

// (hKey, lpValueName, Reserved, dwType, lpData, cbData)
WIN32_IMPORT(advapi32, RegSetValueExA) {
    const char *key = reg_key_path(ARG32(0));
    const char *name = ARG32(1) ? (const char *)recomp_ptr(ARG32(1)) : "";
    uint32_t size = ARG32(5);
    if (!key) { return_stdcall(cpu, ERROR_INVALID_HANDLE, 6); return; }
    if (size > sizeof(g_reg[0].data)) { return_stdcall(cpu, ERROR_NOT_ENOUGH_MEMORY, 6); return; }

    RegValue *value = reg_find(key, name);
    if (!value) {
        if (g_reg_count >= MAX_REG_VALUES) {
            return_stdcall(cpu, ERROR_NOT_ENOUGH_MEMORY, 6);
            return;
        }
        value = &g_reg[g_reg_count++];
        snprintf(value->key, sizeof(value->key), "%s", key);
        snprintf(value->name, sizeof(value->name), "%s", name);
    }
    value->type = ARG32(3);
    value->size = size;
    if (size) memcpy(value->data, recomp_ptr(ARG32(4)), size);
    return_stdcall(cpu, ERROR_SUCCESS, 6);
}

// (hKey, lpSubKey, lpData, lpcbData): the key's unnamed default value.
WIN32_IMPORT(advapi32, RegQueryValueA) {
    return_stdcall(cpu, ERROR_FILE_NOT_FOUND, 4);
}

// ---------------------------------------------------------------------------
// IMM32
// ---------------------------------------------------------------------------
// No input method editor is attached: the game's text entry on Android goes
// through the native touch layer. A NULL context is the documented "no IME"
// answer, and every other call is then a harmless no-op.
WIN32_IMPORT(imm32, ImmGetContext)            { return_stdcall(cpu, 0, 1); }
WIN32_IMPORT(imm32, ImmReleaseContext)        { return_stdcall(cpu, 1, 2); }
WIN32_IMPORT(imm32, ImmGetOpenStatus)         { return_stdcall(cpu, 0, 1); }
WIN32_IMPORT(imm32, ImmSetOpenStatus)         { return_stdcall(cpu, 1, 2); }
WIN32_IMPORT(imm32, ImmNotifyIME)             { return_stdcall(cpu, 1, 4); }
WIN32_IMPORT(imm32, ImmSetCandidateWindow)    { return_stdcall(cpu, 1, 2); }
WIN32_IMPORT(imm32, ImmSetCompositionWindow)  { return_stdcall(cpu, 1, 2); }
WIN32_IMPORT(imm32, ImmGetCompositionStringA) { return_stdcall(cpu, 0, 4); }

// ---------------------------------------------------------------------------
// SHELL32 / RPCRT4
// ---------------------------------------------------------------------------
// (hwnd, lpOperation, lpFile, lpParameters, lpDirectory, nShowCmd). Used to
// open external documents and web pages. A value of 32 or less is failure;
// 2 is "file not found", which callers already handle.
WIN32_IMPORT(shell32, ShellExecuteA) {
    return_stdcall(cpu, 2u, 6);
}

static const char *shell_folder(uint32_t id) {
    switch (id) {
    case 0x05: return "Documents";
    case 0x1a: return "AppData\\Roaming";
    case 0x1c: return "AppData\\Local";
    case 0x23: return "ProgramData";
    case 0x28: return "";
    default: return NULL;
    }
}

static uint32_t shell_folder_path(uint32_t id, bool create, char text[260]) {
    const char *folder = shell_folder(id);
    if (!folder) return 0x80070057u; // E_INVALIDARG
    const char *win32_guest_root(void);
    int win32_translate_path(const char *, char *, size_t);
    snprintf(text, 260, "%s%s%s", win32_guest_root(), *folder ? "\\" : "", folder);
    if (create && *folder) {
        char host[1024];
        size_t start = strlen(win32_guest_root()) + 1;
        for (char *p = text + start; ; ++p) {
            if (*p && *p != '\\') continue;
            char saved = *p;
            *p = 0;
            int exists = win32_translate_path(text, host, sizeof(host));
            *p = saved;
            if (!exists && mkdir(host, 0755) && errno != EEXIST) return 0x80070005u;
            if (!saved) break;
        }
    }
    return 0;
}

static void write_folder(uint32_t out, const char *text) {
    unsigned i = 0;
    for (; text[i]; ++i) recomp_write16(out + 2 * i, (uint8_t)text[i]);
    recomp_write16(out + 2 * i, 0);
}

WIN32_IMPORT(shell32, SHGetFolderPathW) {
    char text[260];
    uint32_t arg = ARG32(1), out = ARG32(4);
    uint32_t error = out ? shell_folder_path(arg & 0xffu, (arg & 0x8000u) != 0, text) : 0x80070057u;
    if (!error) write_folder(out, text);
    else if (out) recomp_write16(out, 0);
    return_stdcall(cpu, error, 5);
}

WIN32_IMPORT(shell32, SHGetKnownFolderPath) {
    static const struct {
        uint32_t id, guid[4];
    } folders[] = {
        {0x05, {0xfdd39ad0, 0x46af238f, 0x6c8584ad, 0xc7693880}}, // Documents
        {0x1a, {0x3eb685db, 0x4cf965f9, 0xe33aceaa, 0xf4e548a6}}, // RoamingAppData
        {0x1c, {0xf1b32785, 0x4fcf6fba, 0x7b89399d, 0x6a90ee71}}, // LocalAppData
        {0x23, {0x62ab5d82, 0x4dc3fdc1, 0x0d0779a9, 0xe9d75d1d}}, // ProgramData
        {0x28, {0x5e6c858f, 0x476022be, 0x133f95ba, 0x26eaa9ae}}, // Profile
    };
    uint32_t id = UINT32_MAX, guid = ARG32(0), out = ARG32(3);
    char text[260];
    if (out) recomp_write32(out, 0);
    if (guid && out) {
        for (unsigned i = 0; i < sizeof(folders) / sizeof(folders[0]); ++i)
            if (!memcmp(recomp_ptr(guid), folders[i].guid, sizeof(folders[i].guid))) id = folders[i].id;
    }
    uint32_t error = shell_folder_path(id, (ARG32(1) & 0x8000u) != 0, text);
    if (!error) {
        uint32_t data = guest_alloc(2 * (strlen(text) + 1));
        if (data) {
            write_folder(data, text);
            recomp_write32(out, data);
        } else error = 0x8007000eu;
    }
    return_stdcall(cpu, error, 4);
}

WIN32_IMPORT(ole32, CoTaskMemFree) {
    guest_free(ARG32(0));
    return_stdcall_void(cpu, 1);
}

// A random (version 4) UUID.
WIN32_IMPORT(rpcrt4, UuidCreate) {
    uint32_t out = ARG32(0);
    uint8_t bytes[16];
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0 || read(fd, bytes, sizeof(bytes)) != (ssize_t)sizeof(bytes)) {
        for (int i = 0; i < 16; ++i) bytes[i] = (uint8_t)rand();
    }
    if (fd >= 0) close(fd);
    bytes[7] = (uint8_t)((bytes[7] & 0x0F) | 0x40);   // version 4
    bytes[8] = (uint8_t)((bytes[8] & 0x3F) | 0x80);   // RFC 4122 variant
    if (out) memcpy(recomp_ptr(out), bytes, sizeof(bytes));
    return_stdcall(cpu, 0, 1);   // RPC_S_OK
}

// Steam: steam_api.dll is the user's Goldberg (gbe_fork) build, recompiled
// as a guest module like the executable. The game's imports from it are bound
// to its lifted exports by the generated recomp_modules.c; see pe_loader.c.

// ---------------------------------------------------------------------------
// Discord Game SDK (cdecl)
// ---------------------------------------------------------------------------
// (version, params, result). Rich presence is optional. Reporting the Discord
// client as not installed (EDiscordResult 26) makes the game skip it.
WIN32_IMPORT(discord_game_sdk, DiscordCreate) {
    uint32_t out = ARG32(2);
    if (out) recomp_write32(out, 0);
    return_cdecl(cpu, 26u);
}
