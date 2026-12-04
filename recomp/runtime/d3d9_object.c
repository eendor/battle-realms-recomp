#include "d3d9_internal.h"

static ComClass d3d9_class;

typedef struct { uint32_t width, height; } ModeSize;
static const ModeSize desktop_modes[] = {
    {640, 480}, {800, 600}, {1024, 576}, {1024, 768}, {1280, 720}, {1280, 800},
    {1280, 960}, {1280, 1024}, {1366, 768}, {1440, 900}, {1600, 900}, {1600, 1200},
    {1680, 1050}, {1920, 1080}, {1920, 1200}, {2048, 1080}, {2560, 1080}, {2560, 1440},
    {3440, 1440}, {3840, 2160}
};

void d3d_caps(uint32_t out) {
    if (!out) return;
    // D3DCAPS9 is 76 aligned DWORDs on x86, including the float fields.
    uint32_t caps[76] = {
        [0] = 1,             // HAL, adapter 0
        [3] = 0x60000000,    // dynamic textures and autogen mipmaps
        [5] = 0x80000001,    // immediate and 1 refresh
        [7] = 0x0009a670,    // DrawPrimitives2, video/sysmem, HW raster and T&L
        [8] = 0x000202f2,    // culling, masks, blend ops and separate alpha
        [9] = 0x00310191,    // depth, vertex/table/range fog
        [10] = 0xff, [11] = 0x3fff, [12] = 0x3fff, [13] = 0xff,
        [14] = 0x84208,     // Gouraud diffuse, specular, alpha and fog
        [15] = 0x22005,     // perspective, alpha, cube and volume textures
        [16] = 0x03030300, [17] = 0x03030300, [18] = 0x03030300,
        [19] = 7, [20] = 7, // wrap, mirror, clamp
        [21] = 0x1f,
        [22] = 4096, [23] = 4096, [24] = 256,
        [25] = 8192, [26] = 4096, [27] = 1, [28] = 0x4f000000,
        [34] = 0x1ff,       // stencil ops + two-sided
        [35] = 8,           // FVF texture coordinate sets
        [36] = 0x039e7fff,  // fixed-function stage ops
        [37] = D3D_STAGES, [38] = D3D_STAGES,
        [39] = 0x13b, [40] = D3D_LIGHTS, [41] = 6, [42] = 1,
        [44] = 0x42800000,  // point size 64
        [45] = 0xfffff, [46] = 0xffffff, [47] = D3D_STREAMS, [48] = 2048,
        [59] = 1, [60] = 0x3ff, [61] = 1, [62] = 0x03000300,
    };
    memcpy(guest_ptr(out), caps, sizeof(caps));
}

void d3d_mode(uint32_t out, uint32_t width, uint32_t height, uint32_t format, bool ex) {
    if (!out) return;
    uint32_t classic[] = {width, height, 60, format};
    uint32_t extended[] = {24, width, height, 60, format, 1};
    memcpy(guest_ptr(out), ex ? extended : classic, ex ? sizeof(extended) : sizeof(classic));
}

static unsigned modes(ModeSize *out) {
    uint32_t width, height;
    gles_display_size(&width, &height);
    unsigned count = 0;
    for (unsigned i = 0; i < ARRAY_COUNT(desktop_modes); ++i) {
        ModeSize mode = desktop_modes[i];
        if (mode.width <= width && mode.height <= height &&
            (mode.width != width || mode.height != height)) out[count++] = mode;
    }
    out[count++] = (ModeSize){width, height};
    return count;
}

static bool adapter_format(uint32_t format) {
    return format == 21 || format == 22 || format == 23 || format == 24 || format == 25;
}

D3D_UNSUPPORTED(D3D9, RegisterSoftwareDevice, 2)
COM_METHOD(D3D9, GetAdapterCount) { return_stdcall(cpu, 1, 1); }
COM_METHOD(D3D9, GetAdapterIdentifier) {
    uint32_t out = ARG32(3);
    if (ARG32(1) || !out) { return_stdcall(cpu, D3D_INVALIDCALL, 4); return; }
    char *id = guest_ptr(out);
    // D3DADAPTER_IDENTIFIER9: two 512-byte strings, device[32], driver
    // version, 4 IDs, device GUID and WHQL level. Final alignment is 8.
    memset(id, 0, 1104);
    strcpy(id, "OpenGL ES 3");
    strcpy(id + 512, "Android GLES renderer");
    strcpy(id + 1024, "\\\\.\\DISPLAY1");
    return_stdcall(cpu, S_OK, 4);
}
COM_METHOD(D3D9, GetAdapterModeCount) {
    ModeSize list[ARRAY_COUNT(desktop_modes) + 1];
    return_stdcall(cpu, !ARG32(1) && adapter_format(ARG32(2)) ? modes(list) : 0, 3);
}
COM_METHOD(D3D9, EnumAdapterModes) {
    ModeSize list[ARRAY_COUNT(desktop_modes) + 1];
    unsigned index = ARG32(3);
    if (ARG32(1) || !adapter_format(ARG32(2)) || index >= modes(list) || !ARG32(4)) {
        return_stdcall(cpu, D3D_INVALIDCALL, 5);
        return;
    }
    d3d_mode(ARG32(4), list[index].width, list[index].height, ARG32(2), false);
    return_stdcall(cpu, S_OK, 5);
}
COM_METHOD(D3D9, GetAdapterDisplayMode) {
    uint32_t width, height;
    gles_display_size(&width, &height);
    if (!ARG32(1)) d3d_mode(ARG32(2), width, height, D3D_X8R8G8B8, false);
    return_stdcall(cpu, !ARG32(1) && ARG32(2) ? S_OK : D3D_INVALIDCALL, 3);
}
COM_METHOD(D3D9, CheckDeviceType) {
    bool supported = !ARG32(1) && ARG32(2) == 1 && adapter_format(ARG32(3)) &&
                     (adapter_format(ARG32(4)) || (!ARG32(4) && ARG32(5)));
    return_stdcall(cpu, supported ? S_OK : D3D_NOTAVAILABLE, 6);
}
COM_METHOD(D3D9, CheckDeviceFormat) {
    const D3dFormat *format = d3d_format(ARG32(6));
    unsigned usage = ARG32(4), type = ARG32(5);
    bool ok = !ARG32(1) && ARG32(2) == 1 && adapter_format(ARG32(3)) && format;
    if (ok && (usage & D3D_USAGE_DEPTH)) ok = format->depth && type == 1;
    else if (ok) ok = !format->depth && (!(usage & D3D_USAGE_TARGET) || format->block == 1);
    return_stdcall(cpu, ok ? S_OK : D3D_NOTAVAILABLE, 7);
}
COM_METHOD(D3D9, CheckDeviceMultiSampleType) {
    const D3dFormat *format = d3d_format(ARG32(3));
    bool ok = !ARG32(1) && ARG32(2) == 1 && format && ARG32(5) == 0;
    if (ARG32(6)) recomp_write32(ARG32(6), ok);
    return_stdcall(cpu, ok ? S_OK : D3D_NOTAVAILABLE, 7);
}
COM_METHOD(D3D9, CheckDepthStencilMatch) {
    const D3dFormat *depth = d3d_format(ARG32(5));
    bool ok = !ARG32(1) && ARG32(2) == 1 && adapter_format(ARG32(3)) &&
              d3d_texture_format(d3d_format(ARG32(4))) && depth && depth->depth;
    return_stdcall(cpu, ok ? S_OK : D3D_NOTAVAILABLE, 6);
}
COM_METHOD(D3D9, CheckDeviceFormatConversion) {
    bool ok = !ARG32(1) && ARG32(2) == 1 && d3d_texture_format(d3d_format(ARG32(3))) &&
              d3d_texture_format(d3d_format(ARG32(4)));
    return_stdcall(cpu, ok ? S_OK : D3D_NOTAVAILABLE, 5);
}
COM_METHOD(D3D9, GetDeviceCaps) {
    bool ok = !ARG32(1) && ARG32(2) == 1 && ARG32(3);
    if (ok) d3d_caps(ARG32(3));
    return_stdcall(cpu, ok ? S_OK : D3D_INVALIDCALL, 4);
}
COM_METHOD(D3D9, GetAdapterMonitor) {
    return_stdcall(cpu, ARG32(1) ? 0 : 0x00020001, 2);
}
D3D_GPU_METHOD(D3D9, CreateDevice, 7) {
    D3dCreation c = { ARG32(2), ARG32(1), ARG32(3), ARG32(4) };
    return_stdcall(cpu, d3d_create_device(ARG32(0), &c, ARG32(5), ARG32(6)), 7);
}

static uint32_t mode_filter(uint32_t filter) {
    if (!filter || recomp_read32(filter) != 12 || recomp_read32(filter + 8) > 1) return 0;
    uint32_t format = recomp_read32(filter + 4);
    return adapter_format(format) ? format : 0;
}

COM_METHOD(D3D9, GetAdapterModeCountEx) {
    ModeSize list[ARRAY_COUNT(desktop_modes) + 1];
    return_stdcall(cpu, !ARG32(1) && mode_filter(ARG32(2)) ? modes(list) : 0, 3);
}
COM_METHOD(D3D9, EnumAdapterModesEx) {
    ModeSize list[ARRAY_COUNT(desktop_modes) + 1];
    unsigned index = ARG32(3), format = mode_filter(ARG32(2));
    if (ARG32(1) || !format || index >= modes(list) || !ARG32(4)) {
        return_stdcall(cpu, D3D_INVALIDCALL, 5);
        return;
    }
    d3d_mode(ARG32(4), list[index].width, list[index].height, format, true);
    return_stdcall(cpu, S_OK, 5);
}
COM_METHOD(D3D9, GetAdapterDisplayModeEx) {
    if (ARG32(1) || !ARG32(2)) { return_stdcall(cpu, D3D_INVALIDCALL, 4); return; }
    uint32_t width, height;
    gles_display_size(&width, &height);
    d3d_mode(ARG32(2), width, height, D3D_X8R8G8B8, true);
    if (ARG32(3)) recomp_write32(ARG32(3), 1);
    return_stdcall(cpu, S_OK, 4);
}
D3D_GPU_METHOD(D3D9, CreateDeviceEx, 8) {
    D3dCreation c = { ARG32(2), ARG32(1), ARG32(3), ARG32(4) };
    return_stdcall(cpu, d3d_create_device(ARG32(0), &c, ARG32(5), ARG32(7)), 8);
}
COM_METHOD(D3D9, GetAdapterLUID) {
    uint32_t out = ARG32(2);
    if (!ARG32(1) && out) {
        recomp_write32(out, 1);
        recomp_write32(out + 4, 0);
    }
    return_stdcall(cpu, !ARG32(1) && out ? S_OK : D3D_INVALIDCALL, 3);
}

GUID_D3D(iid_d3d9, 0x81bdcbca, 0x64d4, 0x426d, 0xae,0x8d,0xad,0x01,0x47,0xf4,0x27,0x5c);
GUID_D3D(iid_d3d9ex, 0x02177241, 0x69fc, 0x400c, 0x8f,0xf1,0x93,0xa4,0x4d,0xf6,0x86,0x1d);
static const ComGuid *const d3d9_iids[] = { &iid_d3d9, &iid_d3d9ex, NULL };
static const RecompFn d3d9_slots[] = {
    D3D_IUNKNOWN, D3D9_RegisterSoftwareDevice, D3D9_GetAdapterCount, D3D9_GetAdapterIdentifier,
    D3D9_GetAdapterModeCount, D3D9_EnumAdapterModes, D3D9_GetAdapterDisplayMode, D3D9_CheckDeviceType,
    D3D9_CheckDeviceFormat, D3D9_CheckDeviceMultiSampleType, D3D9_CheckDepthStencilMatch,
    D3D9_CheckDeviceFormatConversion, D3D9_GetDeviceCaps, D3D9_GetAdapterMonitor, D3D9_CreateDevice,
    D3D9_GetAdapterModeCountEx, D3D9_EnumAdapterModesEx, D3D9_GetAdapterDisplayModeEx,
    D3D9_CreateDeviceEx, D3D9_GetAdapterLUID
};
static ComClass d3d9_class = {
    "IDirect3D9Ex", d3d9_slots, ARRAY_COUNT(d3d9_slots), d3d9_iids, NULL, 0
};
_Static_assert(ARRAY_COUNT(d3d9_slots) == 22, "IDirect3D9Ex ABI");

WIN32_IMPORT(d3d9, Direct3DCreate9) {
    uint32_t sdk = ARG32(0) & 0x7fffffffu;
    return_stdcall(cpu, sdk == 32 ? com_new(&d3d9_class, NULL) : 0, 1);
}
WIN32_IMPORT(d3d9, Direct3DCreate9Ex) {
    uint32_t sdk = ARG32(0) & 0x7fffffffu, out = ARG32(1);
    if (!out) { return_stdcall(cpu, D3D_INVALIDCALL, 2); return; }
    uint32_t object = sdk == 32 ? com_new(&d3d9_class, NULL) : 0;
    recomp_write32(out, object);
    return_stdcall(cpu, object ? S_OK : sdk == 32 ? E_OUTOFMEMORY : D3D_NOTAVAILABLE, 2);
}
