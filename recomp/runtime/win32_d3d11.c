// The Android runtime currently implements D3D9, not D3D11.
// Report a real device-creation failure so the guest can choose its supported
// D3D9 renderer. Do not create a dummy COM device or report success.
#include "recomp_runtime.h"
#include "win32_abi.h"

WIN32_IMPORT(d3d11, D3D11CreateDevice) {
    // ppDevice, pFeatureLevel, ppImmediateContext (optional outputs).
    for (unsigned i = 7; i <= 9; ++i) {
        if (ARG32(i)) recomp_write32(ARG32(i), 0);
    }
    return_stdcall(cpu, 0x887A0004u, 10); // DXGI_ERROR_UNSUPPORTED
}
