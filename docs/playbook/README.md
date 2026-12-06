# Static Recompilation & Android Porting Playbook

A distilled compilation of the architecture, compatibility layers, and proven
optimization tricks built while statically recompiling **Battle Realms: Zen
Edition** (Win32 x86, Direct3D 9, DirectSound, 67 campaign DLLs) to native
**ARM64 Android**.

Designed as a reusable reference & prompt context for future Windows-to-Android
static recompilation projects.

## Contents

1. [`01_GRAPHICS_LAYER.md`](01_GRAPHICS_LAYER.md) — **Graphics Compatibility Layer**:
   Our custom bare-metal **Direct3D 9 FFP → OpenGL ES 3.0** translator (no Wine,
   no DXVK, no ANGLE, no Mesa) and every GPU / anti-stutter optimization that
   actually moved the needle on mobile tiled GPUs (Mali / Adreno).
2. [`02_RECOMP_TRICKS.md`](02_RECOMP_TRICKS.md) — **Proven Recomp & Android Tricks**:
   Heap/data snapshot caching (100+ s → ~16 s cold boot), `-O3` + ADPF CPU
   boosting, lock-light DirectSound on OpenSL ES, frame pacing / FPS caps,
   touch UX injection, and Android APK packaging patterns.
3. [`03_REFERENCES.md`](03_REFERENCES.md) — **Dependencies & Reference Repos**:
   What is written from scratch here, the exact open-source libraries we use
   (Capstone, `pefile`, Goldberg Steam Emulator), and community reference repos
   (DXVK, WineD3D, gl4es, ANGLE, N64Recomp, XenonRecomp).

## High-Level Stack Summary

| Layer | What we used (zero third-party translation layers) |
| --- | --- |
| **CPU / Binary** | IDA Pro (`idalib`) export + Capstone x86-to-C static lifter → NDK r28c `clang -O3` ARM64 native `.so` |
| **OS / Win32** | Custom C host runtime (`win32_*.c`, `pe_loader.c`, `guest_heap.c`, `com.c`) with 32-bit guest memory arena |
| **Graphics** | **Custom Direct3D 9 → OpenGL ES 3.0** translator (`d3d9_*.c` + `gles_platform.c`) |
| **Audio** | Custom **DirectSound 8 + DirectSound3D + MSACM ADPCM** software mixer → Android **OpenSL ES** (`dsound.c`, `win32_acm.c`) |
| **Multiplayer** | Open-source **Goldberg Steam Emulator** (`steam_api.dll`) isolated in app-private `runtimeDir` for offline LAN |
| **Input** | Native touch gesture engine (`game_touch.c`) mapped directly to guest Win32 mouse/keyboard + camera addresses |
