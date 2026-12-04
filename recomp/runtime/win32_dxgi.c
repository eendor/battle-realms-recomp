// The game uses DXGI to choose an adapter before creating its D3D9Ex device.
#include "d3d9_internal.h"

#define DXGI_NOT_FOUND 0x887a0002u

GUID_D3D(iid_factory, 0x7b7166ec, 0x21c7, 0x44ae, 0xb2,0x1a,0xc9,0xae,0x32,0x1a,0xe3,0x69);
GUID_D3D(iid_factory1, 0x770aae78, 0xf26f, 0x4dba, 0xa8,0x29,0x25,0x3c,0x83,0xd1,0xb3,0x87);
GUID_D3D(iid_factory6, 0xc1b6694f, 0xff09, 0x44a9, 0xb0,0x3c,0x77,0x90,0x0a,0x0a,0x1d,0x17);
GUID_D3D(iid_adapter, 0x2411e7e1, 0x12ac, 0x4ccf, 0xbd,0x14,0x97,0x98,0xe8,0x53,0x4d,0xc0);
GUID_D3D(iid_adapter1, 0x29038f61, 0x3839, 0x4626, 0x91,0xfd,0x08,0x68,0x79,0x01,0x1a,0x05);

D3D_UNSUPPORTED(DXGI, SetPrivateData, 4)
D3D_UNSUPPORTED(DXGI, SetPrivateDataInterface, 3)
D3D_UNSUPPORTED(DXGI, GetPrivateData, 4)
D3D_UNSUPPORTED(DXGI, GetParent, 3)
D3D_UNSUPPORTED(DXGI, CheckInterfaceSupport, 3)

COM_METHOD(Adapter, EnumOutputs) {
    if (ARG32(2)) recomp_write32(ARG32(2), 0);
    return_stdcall(cpu, DXGI_NOT_FOUND, 3);
}

static uint32_t adapter_description(uint32_t out, bool extended) {
    if (!out) return E_POINTER;
    static const char description[] = "Android OpenGL ES adapter";
    memset(guest_ptr(out), 0, extended ? 296 : 292);
    for (unsigned i = 0; i < sizeof(description); ++i)
        recomp_write16(out + i * 2, description[i]);
    recomp_write32(out + 280, 256 * 1024 * 1024);  // shared system memory
    recomp_write32(out + 284, 1);                 // same LUID as D3D9Ex
    return S_OK;
}

COM_METHOD(Adapter, GetDesc) { return_stdcall(cpu, adapter_description(ARG32(1), false), 2); }
COM_METHOD(Adapter, GetDesc1) { return_stdcall(cpu, adapter_description(ARG32(1), true), 2); }

#define DXGI_OBJECT_SLOTS com_QueryInterface, com_AddRef, com_Release, \
    DXGI_SetPrivateData, DXGI_SetPrivateDataInterface, DXGI_GetPrivateData, DXGI_GetParent
static const RecompFn adapter_slots[] = {
    DXGI_OBJECT_SLOTS, Adapter_EnumOutputs, Adapter_GetDesc, DXGI_CheckInterfaceSupport, Adapter_GetDesc1
};
static const ComGuid *const adapter_iids[] = { &iid_adapter, &iid_adapter1, NULL };
static ComClass adapter_class = {
    "IDXGIAdapter1", adapter_slots, ARRAY_COUNT(adapter_slots), adapter_iids, NULL, 0
};

static uint32_t enum_adapter(uint32_t index, uint32_t iid, uint32_t out) {
    if (!out) return E_POINTER;
    recomp_write32(out, 0);
    if (index) return DXGI_NOT_FOUND;
    if (iid && !com_guid_equals(iid, &iid_adapter1) && !com_guid_equals(iid, &iid_adapter))
        return E_NOINTERFACE;
    uint32_t object = com_new(&adapter_class, NULL);
    recomp_write32(out, object);
    return object ? S_OK : E_OUTOFMEMORY;
}

COM_METHOD(Factory, EnumAdapters) { return_stdcall(cpu, enum_adapter(ARG32(1), 0, ARG32(2)), 3); }
COM_METHOD(Factory, MakeWindowAssociation) { return_stdcall(cpu, S_OK, 3); }
COM_METHOD(Factory, GetWindowAssociation) {
    if (ARG32(1)) recomp_write32(ARG32(1), 0x00010001);
    return_stdcall(cpu, ARG32(1) ? S_OK : E_POINTER, 2);
}
D3D_UNSUPPORTED(Factory, CreateSwapChain, 4)
D3D_UNSUPPORTED(Factory, CreateSoftwareAdapter, 3)
COM_METHOD(Factory, IsCurrent) { return_stdcall(cpu, 1, 1); }
COM_METHOD(Factory, IsWindowedStereoEnabled) { return_stdcall(cpu, 0, 1); }
D3D_UNSUPPORTED(Factory, CreateSwapChainForHwnd, 7)
D3D_UNSUPPORTED(Factory, CreateSwapChainForCoreWindow, 6)
D3D_UNSUPPORTED(Factory, GetSharedResourceAdapterLuid, 3)
D3D_UNSUPPORTED(Factory, RegisterStereoStatusWindow, 4)
D3D_UNSUPPORTED(Factory, RegisterStereoStatusEvent, 3)
COM_METHOD(Factory, UnregisterStereoStatus) { return_stdcall_void(cpu, 2); }
D3D_UNSUPPORTED(Factory, RegisterOcclusionStatusWindow, 4)
D3D_UNSUPPORTED(Factory, RegisterOcclusionStatusEvent, 3)
COM_METHOD(Factory, UnregisterOcclusionStatus) { return_stdcall_void(cpu, 2); }
D3D_UNSUPPORTED(Factory, CreateSwapChainForComposition, 5)
COM_METHOD(Factory, GetCreationFlags) { return_stdcall(cpu, 0, 1); }
COM_METHOD(Factory, EnumAdapterByLuid) {
    return_stdcall(cpu, enum_adapter(ARG32(1) == 1 && ARG32(2) == 0 ? 0 : 1,
                                     ARG32(3), ARG32(4)), 5);
}
D3D_UNSUPPORTED(Factory, EnumWarpAdapter, 3)
D3D_UNSUPPORTED(Factory, CheckFeatureSupport, 4)
COM_METHOD(Factory, EnumAdapterByGpuPreference) {
    return_stdcall(cpu, enum_adapter(ARG32(1), ARG32(3), ARG32(4)), 5);
}

static const RecompFn factory_slots[] = {
    DXGI_OBJECT_SLOTS, Factory_EnumAdapters, Factory_MakeWindowAssociation,
    Factory_GetWindowAssociation, Factory_CreateSwapChain, Factory_CreateSoftwareAdapter,
    Factory_EnumAdapters, Factory_IsCurrent, Factory_IsWindowedStereoEnabled,
    Factory_CreateSwapChainForHwnd, Factory_CreateSwapChainForCoreWindow,
    Factory_GetSharedResourceAdapterLuid, Factory_RegisterStereoStatusWindow,
    Factory_RegisterStereoStatusEvent, Factory_UnregisterStereoStatus,
    Factory_RegisterOcclusionStatusWindow, Factory_RegisterOcclusionStatusEvent,
    Factory_UnregisterOcclusionStatus, Factory_CreateSwapChainForComposition,
    Factory_GetCreationFlags, Factory_EnumAdapterByLuid, Factory_EnumWarpAdapter,
    Factory_CheckFeatureSupport, Factory_EnumAdapterByGpuPreference
};
static const ComGuid *const factory_iids[] = { &iid_factory, &iid_factory1, &iid_factory6, NULL };
static ComClass factory_class = {
    "IDXGIFactory6", factory_slots, ARRAY_COUNT(factory_slots), factory_iids, NULL, 0
};

static uint32_t create_factory(uint32_t iid, uint32_t out) {
    if (!out) return E_POINTER;
    recomp_write32(out, 0);
    if (!com_guid_equals(iid, &iid_factory) && !com_guid_equals(iid, &iid_factory1) &&
        !com_guid_equals(iid, &iid_factory6)) return E_NOINTERFACE;
    uint32_t object = com_new(&factory_class, NULL);
    recomp_write32(out, object);
    return object ? S_OK : E_OUTOFMEMORY;
}

WIN32_IMPORT(dxgi, CreateDXGIFactory1) {
    return_stdcall(cpu, create_factory(ARG32(0), ARG32(1)), 2);
}
