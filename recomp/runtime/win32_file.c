// File and directory imports.
//
// The guest opens its data with Windows paths such as "Levels\Levels_Multi.H2O",
// sometimes absolute with a drive letter. Those are translated to paths under
// a single installation directory supplied by the host. Case is also a real
// problem: the shipped data mixes cases and Windows does not care, while
// Android's filesystem does, so a miss falls back to a case-insensitive scan
// of the parent directory rather than failing.
#include "recomp_runtime.h"
#include "win32_abi.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

uint32_t guest_alloc_zeroed(uint32_t size);

#define INVALID_HANDLE_VALUE 0xFFFFFFFFu
#define MAX_PATH_LEN 1024

static char g_install_dir[512] = ".";
static char g_current_dir[MAX_PATH_LEN];
static pthread_mutex_t g_path_lock = PTHREAD_MUTEX_INITIALIZER;

void win32_set_install_dir(const char *path) {
    snprintf(g_install_dir, sizeof(g_install_dir), "%s", path);
}

// ---------------------------------------------------------------------------
// Path translation
// ---------------------------------------------------------------------------
// The guest never sees an Android path. Its module path, working directory and
// every absolute path it builds are rooted at this Windows folder, which maps
// onto the install directory. One root keeps the two views consistent: a path
// the guest derives from GetModuleFileName resolves to the same file as a
// relative path it opens directly.
#define GUEST_ROOT_FOLDER "Battle Realms"

const char *win32_guest_root(void) { return "C:\\" GUEST_ROOT_FOLDER; }

static bool separator(char c) {
    return c == '\\' || c == '/';
}

// A drive-rooted path without the installation prefix is also relative to
// the mapped install root. The game uses both forms for its resources.
static bool relative_path(const char *guest, char *out, size_t capacity) {
    bool rooted = separator(*guest);
    if (*guest && guest[1] == ':') {
        if (guest[0] != 'C' && guest[0] != 'c') return false;
        guest += 2;
        rooted = !*guest || separator(*guest);
        while (separator(*guest)) ++guest;
        size_t root = sizeof(GUEST_ROOT_FOLDER) - 1;
        if (rooted && strncasecmp(guest, GUEST_ROOT_FOLDER, root) == 0 &&
            (!guest[root] || separator(guest[root])))
            guest += root;
    }

    size_t length = 0;
    if (!rooted) {
        pthread_mutex_lock(&g_path_lock);
        length = strlen(g_current_dir);
        memcpy(out, g_current_dir, length);
        pthread_mutex_unlock(&g_path_lock);
    }
    while (*guest) {
        while (separator(*guest)) ++guest;
        const char *component = guest;
        while (*guest && !separator(*guest)) ++guest;
        size_t size = (size_t)(guest - component);
        if (!size || (size == 1 && component[0] == '.')) continue;
        if (size == 2 && component[0] == '.' && component[1] == '.') {
            while (length && out[length - 1] != '/') --length;
            if (length) --length;
            continue;
        }
        if (length + (length != 0) + size >= capacity) return false;
        if (length) out[length++] = '/';
        memcpy(out + length, component, size);
        length += size;
    }
    out[length] = 0;
    return true;
}

// Resolves one path component case-insensitively inside `dir`, appending the
// real on-disk name to `out`. Returns 0 if no match exists.
static int resolve_component(const char *dir, const char *name,
                             char *out, size_t out_size) {
    DIR *handle = opendir(dir);
    if (!handle) return 0;
    struct dirent *entry;
    int found = 0;
    while ((entry = readdir(handle)) != NULL) {
        if (strcasecmp(entry->d_name, name) == 0) {
            snprintf(out, out_size, "%s", entry->d_name);
            found = 1;
            break;
        }
    }
    closedir(handle);
    return found;
}

// Builds a host path from a guest path. Tries the direct translation first,
// because that is the common case and costs no directory reads.
static int translate_path(const char *guest, char *out, size_t out_size) {
    char relative[MAX_PATH_LEN];
    out[0] = 0;
    if (!guest || !relative_path(guest, relative, sizeof(relative)) ||
        snprintf(out, out_size, "%s/%s", g_install_dir, relative) >= (int)out_size) {
        out[0] = 0;
        return 0;
    }
    if (access(out, F_OK) == 0) return 1;

    // Walk the components, resolving each case-insensitively.
    char built[MAX_PATH_LEN];
    size_t used = (size_t)snprintf(built, sizeof(built), "%s", g_install_dir);
    char *cursor = relative;
    while (cursor && *cursor) {
        char *slash = strchr(cursor, '/');
        if (slash) *slash = '\0';

        char actual[256];
        if (!resolve_component(built, cursor, actual, sizeof(actual))) {
            // A create may target a missing leaf beneath a differently cased
            // parent. Keep the prefixes that were resolved successfully.
            if (slash) *slash = '/';
            if (snprintf(out, out_size, "%s/%s", built, cursor) >= (int)out_size)
                out[0] = 0;
            return 0;
        }
        int added = snprintf(built + used, sizeof(built) - used, "/%s", actual);
        if (added >= (int)(sizeof(built) - used)) { out[0] = 0; return 0; }
        used += (size_t)added;

        cursor = slash ? slash + 1 : NULL;
    }
    if (snprintf(out, out_size, "%s", built) >= (int)out_size) { out[0] = 0; return 0; }
    return 1;
}

// Shared entry point for other Win32 files (profile, module) so there is one
// path translator, not one per API.
int win32_translate_path(const char *guest, char *out, size_t out_size) {
    return translate_path(guest, out, out_size);
}

static int guest_path(uint32_t addr, char *out, size_t out_size) {
    return translate_path(guest_ptr(addr), out, out_size);
}

static int guest_path_wide(uint32_t addr, char *out, size_t out_size) {
    if (!addr) { out[0] = 0; return 0; }
    char narrow[MAX_PATH_LEN];
    size_t i = 0;
    for (; i + 1 < sizeof(narrow); ++i) {
        uint16_t unit = recomp_read16(addr + (uint32_t)i * 2);
        if (!unit) break;
        narrow[i] = unit < 0x100 ? (char)unit : '?';
    }
    narrow[i] = '\0';
    return translate_path(narrow, out, out_size);
}

// ---------------------------------------------------------------------------
// Handle table (shared with win32_kernel32.c through these accessors)
// ---------------------------------------------------------------------------
uint32_t win32_handle_create_file(int fd);
int      win32_handle_fd(uint32_t handle);
void    *win32_handle_close_find(uint32_t handle);
uint32_t win32_handle_create_find(void *dir);
void    *win32_handle_find_dir(uint32_t handle);

// ---------------------------------------------------------------------------
// Opening
// ---------------------------------------------------------------------------
#define GENERIC_READ   0x80000000u
#define GENERIC_WRITE  0x40000000u

#define CREATE_NEW         1u
#define CREATE_ALWAYS      2u
#define OPEN_EXISTING      3u
#define OPEN_ALWAYS        4u
#define TRUNCATE_EXISTING  5u

static int open_flags(uint32_t access, uint32_t disposition) {
    int flags;
    if ((access & GENERIC_WRITE) && (access & GENERIC_READ)) flags = O_RDWR;
    else if (access & GENERIC_WRITE)                         flags = O_WRONLY;
    else                                                     flags = O_RDONLY;

    switch (disposition) {
        case CREATE_NEW:        flags |= O_CREAT | O_EXCL;  break;
        case CREATE_ALWAYS:     flags |= O_CREAT | O_TRUNC; break;
        case OPEN_ALWAYS:       flags |= O_CREAT;           break;
        case TRUNCATE_EXISTING: flags |= O_TRUNC;           break;
        case OPEN_EXISTING:     default:                    break;
    }
    return flags;
}

static void do_create_file(Cpu *cpu, const char *path, uint32_t access,
                           uint32_t disposition, unsigned argc) {
    int fd = open(path, open_flags(access, disposition), 0644);
    if (fd < 0) {
        win32_set_last_error(errno == ENOENT ? ERROR_FILE_NOT_FOUND
                                             : ERROR_ACCESS_DENIED);
        return_stdcall(cpu, INVALID_HANDLE_VALUE, argc);
        return;
    }
    uint32_t handle = win32_handle_create_file(fd);
    if (handle == INVALID_HANDLE_VALUE) close(fd);
    win32_set_last_error(handle == INVALID_HANDLE_VALUE
        ? ERROR_NOT_ENOUGH_MEMORY : ERROR_SUCCESS);
    return_stdcall(cpu, handle, argc);
}

WIN32_IMPORT(kernel32, CreateFileA) {
    char path[MAX_PATH_LEN];
    guest_path(ARG32(0), path, sizeof(path));
    do_create_file(cpu, path, ARG32(1), ARG32(4), 7);
}

WIN32_IMPORT(kernel32, CreateFileW) {
    char path[MAX_PATH_LEN];
    guest_path_wide(ARG32(0), path, sizeof(path));
    do_create_file(cpu, path, ARG32(1), ARG32(4), 7);
}

// ---------------------------------------------------------------------------
// Reading and writing
// ---------------------------------------------------------------------------
WIN32_IMPORT(kernel32, ReadFile) {
    uint32_t handle = ARG32(0), buffer = ARG32(1), count = ARG32(2);
    uint32_t read_out = ARG32(3);
    int fd = win32_handle_fd(handle);
    if (fd < 0) {
        win32_set_last_error(ERROR_INVALID_HANDLE);
        return_stdcall(cpu, 0, 5);
        return;
    }
    // Read straight into guest memory: no staging buffer, no copy.
    ssize_t got = read(fd, guest_ptr(buffer), count);
    if (got < 0) {
        win32_set_last_error(ERROR_ACCESS_DENIED);
        return_stdcall(cpu, 0, 5);
        return;
    }
    if (read_out) recomp_write32(read_out, (uint32_t)got);
    return_stdcall(cpu, 1, 5);
}

// ---------------------------------------------------------------------------
// Positioning and size
// ---------------------------------------------------------------------------
#define FILE_BEGIN   0u
#define FILE_CURRENT 1u
#define FILE_END     2u

static int whence_of(uint32_t method) {
    return method == FILE_CURRENT ? SEEK_CUR
         : method == FILE_END     ? SEEK_END
                                  : SEEK_SET;
}

WIN32_IMPORT(kernel32, SetFilePointer) {
    uint32_t handle = ARG32(0);
    int32_t low = (int32_t)ARG32(1);
    uint32_t high_ptr = ARG32(2), method = ARG32(3);
    int fd = win32_handle_fd(handle);
    if (fd < 0) {
        win32_set_last_error(ERROR_INVALID_HANDLE);
        return_stdcall(cpu, INVALID_HANDLE_VALUE, 4);
        return;
    }
    int64_t offset = high_ptr
        ? (int64_t)(((uint64_t)recomp_read32(high_ptr) << 32) | (uint32_t)low)
        : low;

    off_t result = lseek(fd, (off_t)offset, whence_of(method));
    if (result < 0) {
        win32_set_last_error(ERROR_INVALID_PARAMETER);
        return_stdcall(cpu, INVALID_HANDLE_VALUE, 4);
        return;
    }
    if (high_ptr) recomp_write32(high_ptr, (uint32_t)((uint64_t)result >> 32));
    return_stdcall(cpu, (uint32_t)result, 4);
}

WIN32_IMPORT(kernel32, SetFilePointerEx) {
    uint32_t handle = ARG32(0);
    uint64_t offset = arg64(cpu, 1);
    uint32_t new_ptr = ARG32(3), method = ARG32(4);
    int fd = win32_handle_fd(handle);
    if (fd < 0) {
        win32_set_last_error(ERROR_INVALID_HANDLE);
        return_stdcall(cpu, 0, 5);
        return;
    }
    off_t result = lseek(fd, (off_t)(int64_t)offset, whence_of(method));
    if (result < 0) {
        win32_set_last_error(ERROR_INVALID_PARAMETER);
        return_stdcall(cpu, 0, 5);
        return;
    }
    if (new_ptr) {
        recomp_write32(new_ptr, (uint32_t)result);
        recomp_write32(new_ptr + 4, (uint32_t)((uint64_t)result >> 32));
    }
    return_stdcall(cpu, 1, 5);
}

WIN32_IMPORT(kernel32, GetFileSize) {
    uint32_t handle = ARG32(0), high_ptr = ARG32(1);
    int fd = win32_handle_fd(handle);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0) {
        win32_set_last_error(ERROR_INVALID_HANDLE);
        return_stdcall(cpu, INVALID_HANDLE_VALUE, 2);
        return;
    }
    if (high_ptr) recomp_write32(high_ptr, (uint32_t)((uint64_t)st.st_size >> 32));
    return_stdcall(cpu, (uint32_t)st.st_size, 2);
}

WIN32_IMPORT(kernel32, GetFileSizeEx) {
    uint32_t handle = ARG32(0), size_ptr = ARG32(1);
    int fd = win32_handle_fd(handle);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0) {
        win32_set_last_error(ERROR_INVALID_HANDLE);
        return_stdcall(cpu, 0, 2);
        return;
    }
    recomp_write32(size_ptr, (uint32_t)st.st_size);
    recomp_write32(size_ptr + 4, (uint32_t)((uint64_t)st.st_size >> 32));
    return_stdcall(cpu, 1, 2);
}

WIN32_IMPORT(kernel32, FlushFileBuffers) {
    int fd = win32_handle_fd(ARG32(0));
    if (fd >= 0) fsync(fd);
    return_stdcall(cpu, fd >= 0, 1);
}

WIN32_IMPORT(kernel32, SetEndOfFile) {
    int fd = win32_handle_fd(ARG32(0));
    if (fd < 0) { return_stdcall(cpu, 0, 1); return; }
    off_t here = lseek(fd, 0, SEEK_CUR);
    return_stdcall(cpu, ftruncate(fd, here) == 0, 1);
}

// ---------------------------------------------------------------------------
// Attributes
// ---------------------------------------------------------------------------
#define FILE_ATTRIBUTE_READONLY  0x001u
#define FILE_ATTRIBUTE_DIRECTORY 0x010u
#define FILE_ATTRIBUTE_NORMAL    0x080u
#define INVALID_FILE_ATTRIBUTES  0xFFFFFFFFu

WIN32_IMPORT(kernel32, GetFileAttributesA) {
    char path[MAX_PATH_LEN];
    guest_path(ARG32(0), path, sizeof(path));
    struct stat st;
    if (stat(path, &st) != 0) {
        win32_set_last_error(ERROR_FILE_NOT_FOUND);
        return_stdcall(cpu, INVALID_FILE_ATTRIBUTES, 1);
        return;
    }
    uint32_t attributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY
                                              : FILE_ATTRIBUTE_NORMAL;
    if (!(st.st_mode & S_IWUSR)) attributes |= FILE_ATTRIBUTE_READONLY;
    return_stdcall(cpu, attributes, 1);
}

WIN32_IMPORT(kernel32, SetFileAttributesA) {
    return_stdcall(cpu, 1, 2);
}

WIN32_IMPORT(kernel32, GetFileTime) {
    uint32_t handle = ARG32(0);
    int fd = win32_handle_fd(handle);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0) { return_stdcall(cpu, 0, 4); return; }
    uint64_t ticks = 116444736000000000ull + (uint64_t)st.st_mtime * 10000000ull;
    for (unsigned i = 1; i <= 3; ++i) {
        uint32_t out = ARG32(i);
        if (!out) continue;
        recomp_write32(out, (uint32_t)ticks);
        recomp_write32(out + 4, (uint32_t)(ticks >> 32));
    }
    return_stdcall(cpu, 1, 4);
}

WIN32_IMPORT(kernel32, DeleteFileA) {
    char path[MAX_PATH_LEN];
    guest_path(ARG32(0), path, sizeof(path));
    int ok = unlink(path) == 0;
    if (!ok) win32_set_last_error(ERROR_FILE_NOT_FOUND);
    return_stdcall(cpu, (uint32_t)ok, 1);
}

static uint32_t directory_error(int error) {
    if (error == EEXIST) return ERROR_ALREADY_EXISTS;
    if (error == ENOENT || error == ENOTDIR) return ERROR_PATH_NOT_FOUND;
    return ERROR_ACCESS_DENIED;
}

static void create_directory(Cpu *cpu, uint32_t destination, mode_t mode, unsigned argc) {
    char path[MAX_PATH_LEN];
    guest_path(destination, path, sizeof(path));
    int ok = mkdir(path, mode) == 0;
    if (!ok) win32_set_last_error(directory_error(errno));
    return_stdcall(cpu, ok, argc);
}

WIN32_IMPORT(kernel32, CreateDirectoryA) {
    create_directory(cpu, ARG32(0), 0755, 2);
}

WIN32_IMPORT(kernel32, CreateDirectoryExA) {
    uint32_t template = ARG32(0);
    mode_t mode = 0755;
    if (template) {
        char path[MAX_PATH_LEN];
        struct stat st;
        guest_path(template, path, sizeof(path));
        if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
            win32_set_last_error(ERROR_PATH_NOT_FOUND);
            return_stdcall(cpu, 0, 3);
            return;
        }
        mode = st.st_mode & 0777;
    }
    create_directory(cpu, ARG32(1), mode, 3);
}

WIN32_IMPORT(kernel32, GetCurrentDirectoryA) {
    uint32_t size = ARG32(0), buffer = ARG32(1);
    char value[MAX_PATH_LEN + sizeof("C:\\Battle Realms\\")];
    pthread_mutex_lock(&g_path_lock);
    snprintf(value, sizeof(value), "%s%s%s", win32_guest_root(),
             *g_current_dir ? "\\" : "", g_current_dir);
    pthread_mutex_unlock(&g_path_lock);
    for (char *p = value; *p; ++p) if (*p == '/') *p = '\\';
    uint32_t length = (uint32_t)strlen(value);
    if (size <= length) { return_stdcall(cpu, length + 1, 2); return; }
    memcpy(recomp_ptr(buffer), value, length + 1);
    return_stdcall(cpu, length, 2);
}

WIN32_IMPORT(kernel32, SetCurrentDirectoryA) {
    const char *guest = guest_ptr(ARG32(0));
    char path[MAX_PATH_LEN];
    struct stat st;
    if (!guest || !*guest || !translate_path(guest, path, sizeof(path)) ||
        stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
        win32_set_last_error(ERROR_PATH_NOT_FOUND);
        return_stdcall(cpu, 0, 1);
        return;
    }
    pthread_mutex_lock(&g_path_lock);
    const char *relative = path + strlen(g_install_dir);
    if (*relative == '/') ++relative;
    snprintf(g_current_dir, sizeof(g_current_dir), "%s", relative);
    pthread_mutex_unlock(&g_path_lock);
    return_stdcall(cpu, 1, 1);
}

WIN32_IMPORT(kernel32, GetDriveTypeA) {
    return_stdcall(cpu, 3u, 1);   // DRIVE_FIXED
}

WIN32_IMPORT(kernel32, GetLogicalDrives) {
    return_stdcall(cpu, 1u << 2, 0);   // C: only
}

WIN32_IMPORT(kernel32, GetLogicalDriveStringsA) {
    static const char drives[] = "C:\\\0";
    uint32_t size = ARG32(0), buffer = ARG32(1);
    if (size < sizeof(drives)) { return_stdcall(cpu, sizeof(drives), 2); return; }
    if (!buffer) {
        win32_set_last_error(ERROR_INVALID_PARAMETER);
        return_stdcall(cpu, 0, 2);
        return;
    }
    memcpy(guest_ptr(buffer), drives, sizeof(drives));
    return_stdcall(cpu, sizeof(drives) - 1, 2);
}

WIN32_IMPORT(kernel32, GetVolumeInformationA) {
    const char *root = guest_ptr(ARG32(0));
    if (root && strcasecmp(root, "C:\\") != 0) {
        win32_set_last_error(ERROR_PATH_NOT_FOUND);
        return_stdcall(cpu, 0, 8);
        return;
    }
    const char label[] = "Battle Realms", fs[] = "NTFS";
    uint32_t volume = ARG32(1), filesystem = ARG32(6);
    if ((volume && ARG32(2) < sizeof(label)) || (filesystem && ARG32(7) < sizeof(fs))) {
        win32_set_last_error(ERROR_INSUFFICIENT_BUFFER);
        return_stdcall(cpu, 0, 8);
        return;
    }
    if (volume) memcpy(guest_ptr(volume), label, sizeof(label));
    if (filesystem) memcpy(guest_ptr(filesystem), fs, sizeof(fs));
    if (ARG32(3)) recomp_write32(ARG32(3), 1);
    if (ARG32(4)) recomp_write32(ARG32(4), 255);
    if (ARG32(5)) recomp_write32(ARG32(5), 6); // case preserving, Unicode names
    return_stdcall(cpu, 1, 8);
}

// ---------------------------------------------------------------------------
// Directory enumeration
// ---------------------------------------------------------------------------
// The guest scans its folders with patterns such as "Levels\*.h2o". Windows
// matches the wildcard case-insensitively against each name, and treats "*.*"
// as "everything", including names with no dot. The directory part goes
// through the same case-insensitive translation as file opens.
typedef struct {
    DIR  *dir;
    char  path[MAX_PATH_LEN];   // host directory
    char  pattern[256];         // wildcard, already normalised
} FindState;

static int wildcard_match(const char *pattern, const char *name) {
    // Iterative glob with backtracking on the last '*'.
    const char *star = NULL, *resume = NULL;
    while (*name) {
        char p = *pattern, n = *name;
        if (p >= 'A' && p <= 'Z') p = (char)(p - 'A' + 'a');
        if (n >= 'A' && n <= 'Z') n = (char)(n - 'A' + 'a');
        if (p == '*') {
            star = pattern++;
            resume = name;
        } else if (p == '?' || p == n) {
            ++pattern;
            ++name;
        } else if (star) {
            pattern = star + 1;
            name = ++resume;
        } else {
            return 0;
        }
    }
    while (*pattern == '*') ++pattern;
    // "name." in a pattern also matches "name" with no extension on Windows.
    if (*pattern == '.' && pattern[1] == '\0') return 1;
    return *pattern == '\0';
}

// Splits a guest search path into a translated host directory and a pattern.
static int open_find(const char *guest, FindState *state) {
    char copy[MAX_PATH_LEN];
    snprintf(copy, sizeof(copy), "%s", guest);
    for (char *p = copy; *p; ++p) if (*p == '/') *p = '\\';

    char *split = strrchr(copy, '\\');
    const char *pattern = split ? split + 1 : copy;
    if (split) *split = '\0';

    snprintf(state->pattern, sizeof(state->pattern), "%s",
             strcmp(pattern, "*.*") == 0 ? "*" : pattern);

    translate_path(split == copy ? "\\" : split ? copy : ".", state->path, sizeof(state->path));
    state->dir = opendir(state->path);
    return state->dir != NULL;
}

// Advances to the next entry matching the pattern; returns 0 at the end.
static int next_match(FindState *state, char *name, size_t name_size,
                      struct stat *st) {
    struct dirent *entry;
    while ((entry = readdir(state->dir)) != NULL) {
        if (!wildcard_match(state->pattern, entry->d_name)) continue;
        char full[MAX_PATH_LEN * 2];
        snprintf(full, sizeof(full), "%s/%s", state->path, entry->d_name);
        if (stat(full, st) != 0) continue;
        snprintf(name, name_size, "%s", entry->d_name);
        return 1;
    }
    return 0;
}

// The fields both WIN32_FIND_DATA variants share: 44 bytes of attributes,
// times and size, followed by the names.
static void write_find_header(uint32_t data, const struct stat *st) {
    uint32_t attributes = S_ISDIR(st->st_mode) ? FILE_ATTRIBUTE_DIRECTORY
                                               : FILE_ATTRIBUTE_NORMAL;
    if (!(st->st_mode & S_IWUSR)) attributes |= FILE_ATTRIBUTE_READONLY;
    uint64_t ticks = 116444736000000000ull + (uint64_t)st->st_mtime * 10000000ull;
    uint64_t size = S_ISDIR(st->st_mode) ? 0 : (uint64_t)st->st_size;

    recomp_write32(data + 0, attributes);
    for (uint32_t i = 0; i < 3; ++i) {        // creation, access, write
        recomp_write32(data + 4 + i * 8, (uint32_t)ticks);
        recomp_write32(data + 8 + i * 8, (uint32_t)(ticks >> 32));
    }
    recomp_write32(data + 28, (uint32_t)(size >> 32));  // nFileSizeHigh
    recomp_write32(data + 32, (uint32_t)size);          // nFileSizeLow
    recomp_write32(data + 36, 0);
    recomp_write32(data + 40, 0);
}

// WIN32_FIND_DATAA: header, cFileName[260], cAlternateFileName[14].
static void write_find_data_a(uint32_t data, const char *name, const struct stat *st) {
    write_find_header(data, st);
    memset(recomp_ptr(data + 44), 0, 260 + 14);
    snprintf((char *)recomp_ptr(data + 44), 260, "%s", name);
}

// WIN32_FIND_DATAW: header, cFileName[260] and cAlternateFileName[14] in UTF-16.
static void write_find_data_w(uint32_t data, const char *name, const struct stat *st) {
    write_find_header(data, st);
    memset(recomp_ptr(data + 44), 0, (260 + 14) * 2);
    for (uint32_t i = 0; name[i] && i < 259; ++i)
        recomp_write16(data + 44 + i * 2, (uint8_t)name[i]);
}

static void find_first(Cpu *cpu, const char *guest, uint32_t data, int wide,
                       unsigned argc) {
    FindState *state = calloc(1, sizeof(*state));
    char name[256];
    struct stat st;
    if (!state || !open_find(guest, state) ||
        !next_match(state, name, sizeof(name), &st)) {
        if (state && state->dir) closedir(state->dir);
        free(state);
        win32_set_last_error(ERROR_FILE_NOT_FOUND);
        return_stdcall(cpu, INVALID_HANDLE_VALUE, argc);
        return;
    }
    if (wide) write_find_data_w(data, name, &st);
    else      write_find_data_a(data, name, &st);

    uint32_t handle = win32_handle_create_find(state);
    if (handle == INVALID_HANDLE_VALUE) {
        closedir(state->dir);
        free(state);
    }
    win32_set_last_error(handle == INVALID_HANDLE_VALUE
        ? ERROR_NOT_ENOUGH_MEMORY : ERROR_SUCCESS);
    return_stdcall(cpu, handle, argc);
}

static void find_next(Cpu *cpu, uint32_t handle, uint32_t data, int wide) {
    FindState *state = win32_handle_find_dir(handle);
    char name[256];
    struct stat st;
    if (!state) {
        win32_set_last_error(ERROR_INVALID_HANDLE);
        return_stdcall(cpu, 0, 2);
        return;
    }
    if (!next_match(state, name, sizeof(name), &st)) {
        win32_set_last_error(ERROR_NO_MORE_FILES);
        return_stdcall(cpu, 0, 2);
        return;
    }
    if (wide) write_find_data_w(data, name, &st);
    else      write_find_data_a(data, name, &st);
    return_stdcall(cpu, 1, 2);
}

WIN32_IMPORT(kernel32, FindFirstFileA) {
    uint32_t pattern = ARG32(0), data = ARG32(1);
    find_first(cpu, pattern ? (const char *)recomp_ptr(pattern) : "", data, 0, 2);
}

// (lpFileName, fInfoLevelId, lpFindFileData, fSearchOp, lpSearchFilter, flags)
WIN32_IMPORT(kernel32, FindFirstFileExW) {
    uint32_t pattern = ARG32(0), data = ARG32(2);
    char narrow[MAX_PATH_LEN] = "";
    if (pattern) {
        size_t i = 0;
        for (; i + 1 < sizeof(narrow); ++i) {
            uint16_t unit = recomp_read16(pattern + (uint32_t)i * 2);
            if (!unit) break;
            narrow[i] = unit < 0x100 ? (char)unit : '?';
        }
        narrow[i] = '\0';
    }
    find_first(cpu, narrow, data, 1, 6);
}

WIN32_IMPORT(kernel32, FindNextFileA) {
    find_next(cpu, ARG32(0), ARG32(1), 0);
}

WIN32_IMPORT(kernel32, FindNextFileW) {
    find_next(cpu, ARG32(0), ARG32(1), 1);
}

WIN32_IMPORT(kernel32, FindClose) {
    uint32_t handle = ARG32(0);
    FindState *state = win32_handle_close_find(handle);
    if (!state) {
        win32_set_last_error(ERROR_INVALID_HANDLE);
        return_stdcall(cpu, 0, 1);
        return;
    }
    closedir(state->dir);
    free(state);
    return_stdcall(cpu, 1, 1);
}
