#ifndef RECOMP_GLES_DRIVER_ORDER_H
#define RECOMP_GLES_DRIVER_ORDER_H

#include "gles_provider.h"

// Auto only prefers Zink when Android exposes a compatible Mesa Vulkan driver.
// An explicitly requested frontend that cannot present falls back to GLES.
static inline unsigned gles_driver_order(GpuProvider preference, bool hardware_vk,
                                         bool mesa_vk, GpuProvider out[3]) {
    unsigned count = 0;
    if (hardware_vk) {
        if (preference == GPU_ZINK || (preference == GPU_AUTO && mesa_vk))
            out[count++] = GPU_ZINK;
        if (preference == GPU_ANGLE || preference == GPU_AUTO || preference == GPU_ZINK)
            out[count++] = GPU_ANGLE;
    }
    out[count++] = GPU_SYSTEM;
    return count;
}
#endif
