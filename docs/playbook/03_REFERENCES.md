# 03 — Dependencies & Open-Source Reference Repositories

A clear breakdown of what in this project is **written from scratch**, what
**open-source tools/libraries** it directly uses, and which **community GitHub
repositories** are worth studying as references for other static recompilation
or graphics-translation projects.

---

## 1. Written From Scratch (No External Translation Layer)

These subsystems were written directly in Python/C for this repository without
embedding Wine, DXVK, ANGLE, or Mesa:

- **x86-to-C Static Lifter** (`recomp/recompile.py`, `lift.py`, `emit*.py`)
- **Direct3D 9 FFP → OpenGL ES 3.0 Graphics Layer** (`recomp/runtime/d3d9_*.c`, `gles_platform.c`)
- **Win32 / COM / PE Loader / Guest Heap Runtime** (`recomp/runtime/win32_*.c`, `pe_loader.c`, `guest_heap.c`, `com.c`)
- **DirectSound 8 + DirectSound3D + MSACM ADPCM Mixer** (`recomp/runtime/dsound.c`, `win32_acm.c`)
- **Workbook / Script-Command Heap Snapshot Cache** (`recomp/runtime/game_workbook.c`)
- **Native Mobile Touch Controls** (`recomp/runtime/game_touch.c`)

---

## 2. Open-Source Libraries & Tools Directly Used Here

| Project | Repository | Role in this port |
| --- | --- | --- |
| **Capstone** | https://github.com/capstone-engine/capstone | Disassembles x86 instructions during static lifting (`recomp/lift.py`) |
| **pefile** | https://github.com/erocarrera/pefile | Parses Windows PE headers, sections, imports, and relocations (`tools/rebase_pe.py`, `recomp/`) |
| **Goldberg Steam Emulator** | https://github.com/Detanup01/gbe_fork | Open-source `steam_api.dll` replacement enabling offline LAN multiplayer in app-private `runtimeDir` |
| **Android NDK (r28c)** | https://github.com/android/ndk | ARM64 Clang toolchain (`-O3`), EGL, OpenGL ES 3.0, OpenSL ES, and ADPF (`APerformanceHintManager`) |

---

## 3. Useful Community Reference Repositories (For Future Recomp Projects)

If you are porting another Windows PC game to Android and want reference
implementations for heavier graphics APIs or different CPU architectures:

### Graphics Compatibility Layers (Reference)
- **DXVK** — https://github.com/doitsujin/dxvk
  Direct3D 8/9/10/11 → Vulkan translation layer (gold standard reference for D3D9 shader bytecode / state semantics).
- **Wine / WineD3D** — https://github.com/wine-mirror/wine
  Reference implementations for Win32 APIs, COM, Direct3D 1–11 (OpenGL/Vulkan backends), DirectSound, and MSACM.
- **gl4es** — https://github.com/ptitSeb/gl4es
  Desktop OpenGL 1.x/2.1 → OpenGL ES 2.0/3.0 translator (great reference for fixed-function pipeline shader generation on mobile GPUs).
- **ANGLE** — https://github.com/google/angle
  OpenGL ES → Vulkan/D3D/Metal translation layer (great reference for mobile driver workarounds and buffer streaming).

### Static Recompilation Projects (Reference)
- **N64Recomp** — https://github.com/N64Recomp/N64Recomp
  Static MIPS-to-C recompiler for N64 games; popularized modern static recomp workflows.
- **XenonRecomp** — https://github.com/hedge-dev/XenonRecomp
  Static PowerPC-to-C++ recompiler for Xbox 360 titles (great reference for large-scale codegen, function dispatch, and host shims).
- **recomp-modern / Win32 x86 tips** — For 32-bit Windows games, pairing **IDA Pro (`idalib`)** (accurate function boundaries, jump tables, and symbol/chunk recovery) with a clean Capstone lifter + fixed 32-bit `mmap` guest address space avoids 64-bit pointer thunking entirely.
