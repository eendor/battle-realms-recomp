# Battle Realms static recompilation for ARM64 Android

[![Release](https://img.shields.io/github/v/release/eendor/battle-realms-recomp?include_prereleases&style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![Android API 24+](https://img.shields.io/badge/Android-7.0%2B%20(API%2024)-3DDC84?style=flat-square&logo=android&logoColor=white)](https://github.com/eendor/battle-realms-recomp/releases)
[![ABI](https://img.shields.io/badge/ABI-arm64--v8a-blue?style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![Issues](https://img.shields.io/github/issues/eendor/battle-realms-recomp?style=flat-square)](https://github.com/eendor/battle-realms-recomp/issues)
[![License](https://img.shields.io/github/license/eendor/battle-realms-recomp?style=flat-square)](LICENSE)
[![Status](https://img.shields.io/badge/status-work%20in%20progress-orange?style=flat-square)](#checkpoint-fast-boot-cutscene-skip-and-map-edge-camera-fix)

Work in progress. This project translates the original Windows
*Battle Realms: Zen Edition* executable (`Battle_Realms_F.exe`) and its guest
DLLs from x86 to C, then builds them for ARM64 Android. It runs the original
game logic. The host runtime provides Win32, COM, Direct3D 9, DirectSound and
ACM. Direct3D 9 is translated to OpenGL ES 3.

**No game files are included in this source repository.** IDA databases,
generated C, compiled game binaries, pre-built workbook caches and assets are
built or staged locally under `build/` from your own installation.

## Download

- [BattleRealmsRecomp-debug.apk — Google Drive](https://drive.google.com/file/d/1RhpycV4tSScyIiIWs2QVdhGxFrnz3uDE/view?usp=sharing)
- [BattleRealmsRecomp-debug.apk — Pixeldrain (mirror)](https://pixeldrain.com/u/HChGhU1Z)
- [BattleRealmsRecomp-debug.apk — Patrins (mirror)](https://patrins.com/f/20a077efd4d0)
- [GitHub Releases](https://github.com/eendor/battle-realms-recomp/releases)

The bundled debug APK is about 2 GB and requires Android 7.0 (API 24) or newer
on a 64-bit ARM device (`arm64-v8a`). Install it with
`adb install -r BattleRealmsRecomp-debug.apk` or open the APK on the device.
Use an in-place update rather than uninstalling or clearing app data if you
want to keep local files.

> **First launch note:** The very first launch after installing or updating
> extracts the bundled game data into the app's private storage (and builds
> compact workbook caches if not pre-bundled), so **first initialization takes
> longer than normal**. Subsequent launches skip asset scanning and load the
> compact CRC32-verified workbook caches in under 60 ms.

## Checkpoint: fast boot, cutscene skip, and map-edge camera fix

- **Fast startup:** Both `Battle Realms.xlsx` workbook loads (`fn_00606bb3`
  and `fn_005bf055`) are now cached into compact CRC32-keyed live-span
  snapshots (`~3.9 MiB` + `~31 KiB`), cutting workbook loading from ~110 s to
  under 60 ms on the test Redmi (first frame at ~5 s, main menu at ~19–21 s
  including the intro Yin Yang splash; previously ~97–125 s). Pre-built caches
  placed under `build/recomp/cache/` are automatically bundled into the APK by
  `tools/stage_recomp_assets.py`.
- **Clean quit:** Pressing **Quit** in-game now closes the activity cleanly on
  `ExitProcess(0)` instead of showing the debug exit report screen.
- **Hold-to-skip cutscenes & Android Back:** Hold a single finger on screen for
  ~0.75 s during any skippable in-engine cutscene to skip it. Android Back
  (gesture or button) now maps to Escape in-game—going back in menus, closing
  dialogs, skipping cutscenes, or opening/closing the pause menu.
- **Soft keyboard & text input:** Editable in-game text fields (Save Game name,
  multiplayer player name, chat) automatically open Android's soft keyboard and
  route characters, Backspace, Delete, and Enter directly to the focused UI
  control.
- **Full-map camera panning:** Removed the viewport-frustum pan restriction in
  `game_camera.c` so two-finger panning and minimap jumps reach 100% of the map,
  including edge and corner Skirmish spawns. (Just like on PC *Battle Realms*,
  panning all the way to a map border shows the black off-map void past the
  terrain edge.)
- **Ultrawide main menu layout fix:** Keeps the *Multiplayer* and *Load Game*
  labels clear of the central Yin Yang medallion on >16:9 phone displays.
- **Touch & dialogs:** Main menu, Skirmish, and settings dialogs all route
  directly to original game commands. With units selected, tap a friendly
  building to issue the contextual order or double-tap to select it; two-finger
  pan/pinch/twist controls the camera.
- **Campaign & LAN bundle:** Includes the supplied Goldberg `steam_api.dll` for
  offline LAN and all **67** campaign script DLLs. Full campaign progression,
  save/load after relaunch, and a complete LAN match with Windows still need a
  full playtest pass.

## Layout

| Path | What it is |
| --- | --- |
| `tools/ida_make_db.py`, `tools/recomp_export.py`, `tools/rebase_pe.py` | IDA database creation, code export and PE rebasing |
| `recomp/gen_entrypoints.py` | Mid-function entries from relocations, chunk starts and cross-function branches |
| `recomp/recompile.py`, `recomp/lift.py`, `recomp/emit*.py` | Capstone-based x86-to-C lifter: lazy flags, x87, SSE/SSE2 and string operations |
| `recomp/gen_dispatch.py`, `gen_imports.py`, `gen_modules.py`, `gen_nls.py` | Shared dispatch, import stubs, guest modules and code-page data |
| `recomp/runtime/` | Guest memory, workbook snapshot cache, PE loading, threads, Win32, COM, D3D9-to-GLES3 and DirectSound on OpenSL ES |
| `recomp/build_recomp.ps1`, `recomp/run_on_device.ps1` | ARM64 build with NDK r28c and device harness |
| `recompapp/` | Android app shell (`org.battlerealms.recomp`) |
| `tools/prepare_recomp_scripts.py`, `tools/prepare_recomp_artwork.py` | Local campaign lifting and optional launcher/loading artwork |
| `tools/stage_recomp_assets.py`, `tools/verify_recomp_apk.py` | Asset/cache staging and bundled APK audit |
| `tests/test_recomp_*.py` | Recompiler regression tests |

See [touch controls](docs/TOUCH_UX.md) and [guest input bindings](docs/RECOMP_INPUT.md).

## Requirements

- Your own copy of Battle Realms: Zen Edition
- IDA Pro with idalib (`import idapro`)
- Python 3 with `pefile` and `capstone` (Pillow for optional artwork)
- Android NDK r28c
