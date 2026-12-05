#include "game_video.h"
#include "gles_platform.h"
#include "win32_abi.h"

// The Zen executable accepts only mode IDs 1..32. Reuse its 3840x2160 entry
// on mobile for the display mode advertised by the adapter. Keep all three
// consumers in agreement: the menu's mode list, the renderer's dimensions,
// and the globals used for projection, viewport, and picking.
enum { MOBILE_MODE = 32, VideoMode = 0x7da358, VideoWidth = 0x7d8b94,
       VideoHeight = 0x7d8b98 };

bool recomp_mobile_mode_encode(Cpu *cpu) {
    uint32_t width, height;
    if (!gles_mobile_display_size(&width, &height)) return false;
    uint32_t w = recomp_read32(cpu->ecx), h = recomp_read32(cpu->edx);
    if (w == width && h == height) {
        return_stdcall(cpu, MOBILE_MODE, 0); // caller cleans the stack
        return true;
    }
    // The borrowed desktop entry cannot also describe a second resolution.
    if (w == 3840 && h == 2160) {
        return_stdcall(cpu, 0, 0);
        return true;
    }
    return false;
}

bool recomp_mobile_mode_decode(Cpu *cpu, bool render_abi) {
    uint32_t mode = render_abi ? cpu->ecx : ARG32(0);
    uint32_t width, height;
    if (mode != MOBILE_MODE || !gles_mobile_display_size(&width, &height)) return false;
    uint32_t out_w = render_abi ? cpu->edx : cpu->ecx;
    uint32_t out_h = render_abi ? ARG32(0) : cpu->edx;
    recomp_write32(out_w, width);
    recomp_write32(out_h, height);
    return_stdcall(cpu, render_abi ? out_h : MOBILE_MODE - 1, 0);
    return true;
}

bool recomp_mobile_mode_apply(Cpu *cpu) {
    uint32_t width, height;
    if (recomp_read32(VideoMode) != MOBILE_MODE ||
        !gles_mobile_display_size(&width, &height)) return false;
    recomp_write32(VideoWidth, width);
    recomp_write32(VideoHeight, height);
    return_stdcall(cpu, MOBILE_MODE - 1, 0);
    return true;
}
