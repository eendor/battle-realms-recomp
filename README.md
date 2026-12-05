# Battle Realms static recompilation for ARM64 Android

Work in progress. A static recompiler that translates the original Windows
build of *Battle Realms: Zen Edition* (`Battle_Realms_F.exe`) from x86 to C and
runs it natively on ARM64 Android, so the game logic is the original code
rather than a reimplementation. A host runtime provides the Win32, COM,
Direct3D 9, DirectSound and ACM APIs the game imports; Direct3D 9 is
translated to OpenGL ES 3.

**No game files are included.** This repository holds only the tools and the
runtime. Everything derived from the game (IDA databases, the generated C,
binaries and assets) is produced locally under `build/` from your own
installation and is ignored by git.

## Download

A prebuilt ARM64 APK with the game data bundled (about 2 GB, debug build) is
shared with the developer's permission:
[BattleRealmsRecomp-debug.apk on Google Drive](https://drive.google.com/file/d/1RhpycV4tSScyIiIWs2QVdhGxFrnz3uDE/view?usp=sharing)

Install it with `adb install -r BattleRealmsRecomp-debug.apk`, or open it on the
phone and allow installs from unknown sources. Android 7.0 (API 24) or newer on
a 64-bit ARM device is required.

## Status

Checkpoint: Skirmish is playable on a phone (tested on a Redmi with a Mali-G76).

- The original game code runs recompiled: it boots to the main menu (about
  1 min 45 s on the test phone), loads a Skirmish match, and units move,
  gather, build and train.
- Direct3D 9 is translated to OpenGL ES 3 in an aspect-matched widescreen
  mode; matches run at a steady 60 fps on the test phone.
- Touch controls call the game's own commands: tap to select and order, drag
  to box-select, tap your own building with units selected to send them in
  (double-tap selects it), pinch to zoom, two-finger twist to rotate, and
  1–9 group chips.
- The Goldberg emulator (gbe_fork) `steam_api.dll` is recompiled as a second
  guest module at `0x51000000` for offline LAN play; the 67 campaign script
  DLLs load on demand from `0x52000000`.
- Known issues: slow boot; OK buttons on some pop-up dialogs do not respond
  to touch; black off-map area visible at the map edges; campaign missions
  and LAN play are not verified yet.

## Layout

| Path | What it is |
| --- | --- |
| `tools/ida_make_db.py`, `tools/recomp_export.py`, `tools/rebase_pe.py` | IDA database creation; export of functions, chunks, switches and relocated code pointers; PE rebasing |
| `recomp/gen_entrypoints.py` | Mid-function entries from relocations, chunk starts and cross-function branches |
| `recomp/recompile.py`, `recomp/lift.py`, `recomp/emit*.py` | Capstone-based x86 ΓåÆ C lifter: lazy flags, x87, SSE/SSE2, string ops |
| `recomp/gen_dispatch.py`, `gen_imports.py`, `gen_modules.py`, `gen_nls.py` | Shared dispatch table, import stubs, guest module tables, code page tables |
| `recomp/runtime/` | Guest memory and CPU state, PE loader for the exe and guest DLLs, threads, sync and TLS, Win32 APIs, COM, D3D9 ΓåÆ GLES3, DirectSound on OpenSL ES, ACM |
| `recomp/build_recomp.ps1`, `recomp/run_on_device.ps1` | ARM64 build with NDK r28c; run on a device over adb |
| `recompapp/` | Android app shell (`org.battlerealms.recomp`) |
| `tools/input_re/`, `tools/recomp_rtti.py`, `tools/recomp_gameplay_xrefs.py` | IDA scripts for input, RTTI and gameplay cross-references |
| `tests/test_recomp_*.py` | Lifter checks: generated C is compiled with a host compiler and compared against Python models |

## Requirements

- Your own copy of Battle Realms: Zen Edition
- IDA Pro with idalib (`import idapro`)
- Python 3 with `pefile` and `capstone`
- Android NDK r28c
