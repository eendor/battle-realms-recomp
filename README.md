# Battle Realms static recompilation for ARM64 Android

[![Release](https://img.shields.io/github/v/release/eendor/battle-realms-recomp?include_prereleases&style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![Android API 24+](https://img.shields.io/badge/Android-7.0%2B%20(API%2024)-3DDC84?style=flat-square&logo=android&logoColor=white)](https://github.com/eendor/battle-realms-recomp/releases)
[![ABI](https://img.shields.io/badge/ABI-arm64--v8a-blue?style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![Issues](https://img.shields.io/github/issues/eendor/battle-realms-recomp?style=flat-square)](https://github.com/eendor/battle-realms-recomp/issues)
[![License](https://img.shields.io/github/license/eendor/battle-realms-recomp?style=flat-square)](LICENSE)
[![Status](https://img.shields.io/badge/status-work%20in%20progress-orange?style=flat-square)](#whats-new-in-v08-recomp)

Work in progress. This project translates the original Windows
*Battle Realms: Zen Edition* executable (`Battle_Realms_F.exe`) and its guest
DLLs from x86 to C, then builds them for ARM64 Android. It runs the original
game logic. The host runtime provides Win32, COM, Direct3D 9, DirectSound and
ACM. Direct3D 9 is translated to OpenGL ES 3.

**Target Game Version:** **Battle Realms: Zen Edition `1.60.1` (32-bit x86, DirectX 9)**
(`Battle_Realms_F.exe`, `4,523,008` bytes, SHA-256 `05a1572b7befa6854875171f4e2a777eb9ce8188ade2249bf809c2b1578e51e3`).
> **Note on Steam updates:** Newer Steam builds updated to **DirectX 11** are **not** compatible with this DirectX 9 static recompilation.

**No copyrighted game files are included in this source repository or in the
Launcher APK.** IDA databases, generated C, compiled game binaries, pre-built
workbook caches and game data archives are built or staged locally under
`build/` from your own installation.

## Download

- **[BattleRealmsRecomp-v0.8-clean.apk (~76 MB)](https://github.com/eendor/battle-realms-recomp/releases/download/v0.8-recomp/BattleRealmsRecomp-v0.8-clean.apk)** — default: boots straight into the game, no launcher popup, no HUD buttons
- **[BattleRealmsRecomp-v0.8-launcher-hud.apk (~76 MB)](https://github.com/eendor/battle-realms-recomp/releases/download/v0.8-recomp/BattleRealmsRecomp-v0.8-launcher-hud.apk)** — Launcher Hub on startup plus the customizable shortcut HUD
- [All GitHub Releases & Release Notes](https://github.com/eendor/battle-realms-recomp/releases)

Requires Android 7.0 (API 24) or newer on a 64-bit ARM device (`arm64-v8a`).
Install with `adb install -r <apk>` or by opening the APK on your phone. Both
APKs share the package name `org.battlerealms.recomp`, so you can switch
editions without losing saves or downloaded game data. Updating in-place—or
choosing **"Keep app data"** on Android 10+ when uninstalling—keeps all your
downloaded game data and saves with zero re-downloading. Future updates are
also delivered automatically via the built-in in-app updater, which follows the
edition you installed.

> **First launch note:** Both APKs contain zero game assets (~76 MB). On first
> launch the app automatically downloads the game data archive (~1.84 GB) with
> mirror failover and HTTP resume support, extracts it into app-private storage
> (including the pre-built boot caches), and deletes the temporary archive
> automatically so your phone never wastes double storage. Later launches
> restore those caches and boot straight into *Battle Realms*.

## What's new in v0.8-recomp

- **Two APK editions, one package name (`org.battlerealms.recomp`)**, so you can
  switch between them without losing saves or downloaded game data:
  - **`clean`** boots directly into *Battle Realms* with zero launcher popup and
    zero on-screen HUD buttons (full-screen touch controls only).
  - **`launcher-hud`** adds the Launcher Hub (Play, 📁 Local Folder, 📊
    Diagnostics, ⚙ HUD) and a customizable in-game shortcut HUD: left scrollable
    rail or floating draggable pad, collapsible ◀/▶ edge tab, adjustable size,
    opacity and visibility, 28 PC shortcuts with CTRL / ALT / SHIFT order
    modifiers, and *Battle Realms* control-group handling (`C1`–`C0`).
- **Boot cache fix:** a stale archive link made `Battle Realms.xlsx` re-parse
  from scratch (~44 s) on every launch. The workbook loader now restores its
  snapshot in tens of milliseconds instead of re-running the importer (see
  [Startup and boot caches](#startup-and-boot-caches)).
- **Exact 1.60.1 (DX9) validator:** choosing a newer DirectX 11 Steam folder now
  fails with a clear, actionable message instead of a PE loader error.
- 100% native resolution, the Mali-G76 FPS boost, and the chaotic-battle
  anti-stutter pass are included in both APKs.

## Startup and boot caches

Two deterministic loaders dominate startup: the workbook importer
(`Battle Realms.xlsx` → guest heap objects) and the script-command table. Parsing
them costs tens of seconds on a phone CPU, and the results are identical every
launch, so the runtime snapshots them instead of repeating the work.

- `recomp/runtime/guest_heap.c` gives each loader a dedicated arena at a fixed
  guest address, so a restore writes the same addresses a parse would.
- `recomp/runtime/game_workbook.c` records the loader's live arena pages plus
  only the changed `.data` byte spans and its return value, as
  `workbook.cache` / `scriptcmd.cache`.
- Every cache is keyed by the size and CRC32 of `Battle Realms.xlsx` **and**
  `Battle_Realms_F.exe`. A different game revision or an edited spreadsheet
  fails the header check, so the loader rebuilds the cache rather than
  restoring data that no longer matches the installation.
- `tools/stage_recomp_assets.py` bundles the pre-built snapshots with the game
  data, so a fresh install restores them on the very first launch.

A restore takes milliseconds; the parse takes tens of seconds. Total cold-start
time is still dominated by asset loading and engine initialisation, and the
remaining work is tracked in
[issue #1](https://github.com/eendor/battle-realms-recomp/issues/1).

## Earlier highlights (v0.7-recomp)

- **Smart Control Groups (`1`–`9`, `0`) restored & upgraded (native GLES bar, zero Android View overlay):**
  - Tap an empty slot with units selected to assign (`C1`–`C0`).
  - Tap an occupied slot while other units are selected to **add** them to the group.
  - Tap an occupied slot to select (double-tap to center camera).
  - **Hold** an unselected occupied slot to remove/clear the control group.
- **Chained Building Rally Points:** Selecting a training building (e.g., Hut / Dojo) and tapping another friendly building now sets a rally point directly onto it (double-tap the second building to select it), restoring Battle Realms's chained unit production workflow.
- **100% Native Resolution & Clean Instant Boot:** Runs directly at crisp native display resolution with zero extra boot buttons or overlays.

## Earlier highlights (v0.6-recomp)

- **Chaotic-battle anti-stutter pass:**
  - **Mali-safe dynamic buffer uploads:** Uses exact-size `glBufferData(..., GL_STREAM_DRAW)` for `DrawPrimitiveUP` and `glBufferSubData` + `D3DLOCK_DISCARD` orphaning for dynamic VBs/IBs (avoids Mali per-unmap `glMapBufferRange` DMA-BUF stalls), plus a reusable texture decode scratch buffer.
  - **Native OS shader caching:** Relies on Android's asynchronous `EGL_ANDROID_blob_cache` with zero synchronous render-thread disk I/O.
  - **Per-program uniform dirty tracking:** Epoch-tracked uniform uploads + cached CPU `normal_mat3`, `eye`, and compacted light arrays cut ~18 redundant `glUniform*` calls per unit draw down to 2.
  - **Faster lock-light DirectSound mixer:** O(1) silent/out-of-range 3D voice skip, specialized 16-bit PCM inner loop (~5× faster mix, much shorter `audio_lock` hold time), and triple-buffered OpenSL ES output.
- **Smooth frame pacer & selectable FPS limit (`Auto / 30 / 60 / 90 / 120`):** Hybrid `clock_nanosleep` + yield-spin pacer with dynamic ADPF target updates and a subtle loading-screen **"FPS Limit"** picker (eliminates VSync 60↔30 judder and reduces thermal throttling).
- **5-mirror high-speed auto-downloader:** Hugging Face CDN + Internet Archive + Dropbox + Google Drive + Pixeldrain failover.
- **Developer Playbook (`docs/playbook/`):** Documents our bare-metal Direct3D 9 → OpenGL ES 3.0 graphics layer and all proven static recompilation & Android optimization tricks.

## Earlier highlights (v0.5-recomp / v0.4-recomp)

- **4-mirror high-speed auto-downloader & data preservation:** Upgraded the
  launcher's mirror pool with fast global CDN + Dropbox + Google Drive +
  Pixeldrain failover (full HTTP Range resume across mirrors), added
  `android:hasFragileUserData="true"` so Android 10+ offers to keep your
  downloaded game data and saves if you ever uninstall/reinstall, and made the
  README download link a direct 1-tap APK download.

## Highlights from v0.4-recomp

- **Major FPS & rendering optimizations for big battles:**
  - Eliminated per-draw FBO re-attachments and `glCheckFramebufferStatus()`
    checks in `d3d9_resource.c` (preventing tiled-GPU render-pass splits on
    Mali/Adreno).
  - Removed per-draw `glGetError()` pipeline stalls and per-vertex
    `inverse(mat3)` / `inverse(mat4)` shader math (precomputed once on CPU per
    draw with compacted active light loops).
  - Added GLES3 state caching (programs, uniforms, textures, samplers, raster
    state, vertex attribute masks) plus 4 MiB / 1 MiB `glMapBufferRange`
    streaming ring buffers for `DrawPrimitiveUP` / `DrawIndexedPrimitiveUP`.
  - Added Android **ADPF Performance Hints** (`android_perfhint.c`) and
    upgraded runtime compilation to **`-O3`** to keep big CPU cores boosted
    during heavy battles.
- **Refined touch controls:**
  - **1-finger swipe** pans the camera smoothly across the entire map.
  - **Press & hold (~0.24 s) + drag** box-selects units.
  - **Two-finger quick tap anywhere** immediately deselects all selected units
    and buildings (double-tapping a selected unit/building also works).
  - **Building placement rotation:** Touch & hold to lock position, drag to
    rotate facing direction live in 360°, release to build when valid.
- **In-app launcher auto-updater:** Automatically checks for newer releases on
  startup and downloads + installs updates in-place (preserving downloaded game
  data and saved games).
- **Post-Skirmish ultrawide menu fix:** Keeps *Multiplayer* and *Load Game*
  clear of the Yin Yang medallion even after returning from a Skirmish or
  Campaign match.
- **Lightweight ~89 MB Launcher APK + fast startup:** First-launch automatic
  game data downloader with temp-ZIP cleanup, ~16 s cold boot to Main Menu via
  pre-built workbook caches, soft keyboard for Save Game / text boxes,
  hold-to-skip cutscenes, Android Back → Escape, clean quit, and all **67**
  campaign DLLs + Goldberg offline LAN.

Thanks to [@shietgrupe-cpu13](https://github.com/shietgrupe-cpu13) for the
launcher architecture, building rotation, and double-tap deselect suggestions!

## Layout

| Path | What it is |
| --- | --- |
| `tools/ida_make_db.py`, `tools/recomp_export.py`, `tools/rebase_pe.py` | IDA database creation, code export and PE rebasing |
| `recomp/gen_entrypoints.py` | Mid-function entries from relocations, chunk starts and cross-function branches |
| `recomp/recompile.py`, `recomp/lift.py`, `recomp/emit*.py` | Capstone-based x86-to-C lifter: lazy flags, x87, SSE/SSE2 and string operations |
| `recomp/gen_dispatch.py`, `gen_imports.py`, `gen_modules.py`, `gen_nls.py` | Shared dispatch, import stubs, guest modules and code-page data |
| `recomp/runtime/` | Guest memory, workbook snapshot cache, PE loading, threads, Win32, COM, D3D9-to-GLES3 and DirectSound on OpenSL ES |
| `recomp/build_recomp.ps1`, `recomp/run_on_device.ps1` | ARM64 build with NDK r28c and device harness |
| `recompapp/` | Android app shell & auto-downloading launcher (`org.battlerealms.recomp`) |
| `tools/prepare_recomp_scripts.py`, `tools/prepare_recomp_artwork.py` | Local campaign lifting and optional launcher/loading artwork |
| `tools/stage_recomp_assets.py`, `tools/pack_game_data.py`, `tools/verify_recomp_apk.py` | Asset/runtime staging, game data archive packager, and APK audit |
| `tests/test_recomp_*.py` | Recompiler regression tests |

See [touch controls](docs/TOUCH_UX.md), [guest input bindings](docs/RECOMP_INPUT.md), and the [Static Recompilation & Graphics Playbook](docs/playbook/README.md).

## Requirements

- Your own copy of Battle Realms: Zen Edition
- IDA Pro with idalib (`import idapro`)
- Python 3 with `pefile` and `capstone` (Pillow for optional artwork)
- Android NDK r28c
