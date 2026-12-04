// DLLs that are statically recompiled as guest code (see recomp/gen_modules.py).
//
// Each one is lifted at a fixed base in the guest module region. The loader
// maps the original file there, applies its base relocations and binds its
// imports, which reproduces the bytes the lifter saw; the generated table
// supplies the base, the file's identity and the export directory.
#ifndef RECOMP_MODULES_H
#define RECOMP_MODULES_H

#include <stddef.h>
#include <stdint.h>

#include "x86_state.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;      // NULL for an export by ordinal only
    uint32_t    ordinal;
    uint32_t    address;   // guest address; 0 for a forwarder
} GuestExport;

typedef struct {
    const char        *name;          // lowercase file name: "steam_api.dll"
    uint32_t           base;          // the base it was lifted at
    uint32_t           size_of_image;
    uint32_t           file_base;     // ImageBase in the file's own header
    uint32_t           crc32;         // of the exact file that was lifted
    uint32_t           file_size;
    const GuestExport *exports;       // named exports first, sorted by name
    uint32_t           named_count;
    uint32_t           export_count;
} GuestModuleInfo;

extern const GuestModuleInfo kGuestModules[];
extern const size_t kGuestModuleCount;

// Maps every guest module from the directory holding the executable. Must run
// after the executable is loaded and before any guest code. Returns 0 or -1.
int recomp_load_guest_modules(const char *exe_path);

// Handle (= base) of a loaded guest module by normalized file name, or 0.
uint32_t recomp_guest_module_handle(const char *normalized_name);

// Normalized file name of the guest module with this handle, or NULL.
const char *recomp_guest_module_name(uint32_t handle);

// Handle of the guest image (executable or module) containing addr, or 0.
uint32_t recomp_image_containing(uint32_t addr);

// Guest address of an export, by name or by ordinal; 0 if absent.
uint32_t recomp_guest_export(uint32_t handle, const char *name);
uint32_t recomp_guest_export_ordinal(uint32_t handle, uint32_t ordinal);

// Process attach: each module's TLS callbacks and DllMain in load order, then
// the executable's TLS callbacks. Returns false if a DllMain refused to load.
bool recomp_attach_process(Cpu *cpu);

// DisableThreadLibraryCalls for a guest module handle.
bool recomp_disable_thread_calls(uint32_t handle);

#ifdef __cplusplus
}
#endif
#endif
