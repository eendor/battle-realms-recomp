# Battle Realms static recompilation for ARM64 Android

[![Release](https://img.shields.io/github/v/release/eendor/battle-realms-recomp?include_prereleases&style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![Android API 24+](https://img.shields.io/badge/Android-7.0%2B%20(API%2024)-3DDC84?style=flat-square&logo=android&logoColor=white)](https://github.com/eendor/battle-realms-recomp/releases)
[![ABI](https://img.shields.io/badge/ABI-arm64--v8a-blue?style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![License](https://img.shields.io/github/license/eendor/battle-realms-recomp?style=flat-square)](LICENSE)
[![Status](https://img.shields.io/badge/status-last%20development%20release-lightgrey?style=flat-square)](#whats-new-in-v010-recomp)

<a href='https://ko-fi.com/X0E22BZ8QV' target='_blank'><img height='36' style='border:0px;height:36px;' src='https://storage.ko-fi.com/cdn/kofi6.png?v=6' border='0' alt='Buy Me a Coffee at ko-fi.com' /></a>

> [!IMPORTANT]
> **v0.10 is the last development release. Starting around December 17, 2026,
> this project will no longer be actively maintained.** Issues are closed and locked.
> Anyone who wants to keep maintaining it can fork the repository.
>
> It's built with paid development tool subscriptions. If you'd like work to continue,
> please support it on [Ko-fi](https://ko-fi.com/X0E22BZ8QV). Donations keep those subscriptions running.

This project translates the original Windows
*Battle Realms: Zen Edition* executable (`Battle_Realms_F.exe`) and its guest
DLLs from x86 to C, then builds them for ARM64 Android. It runs the original
game logic. The host runtime provides Win32, COM, Direct3D 9, DirectSound and
ACM. Direct3D 9 is translated to OpenGL ES 3.

**Trademark notice:** Battle Realms and Battle Realms: Zen Edition are
trademarks of their respective owners. This project is unofficial and
unaffiliated with Ed Del Castillo or Liquid Entertainment.

**Target Game Version:** **Battle Realms: Zen Edition `1.60.1` (32-bit x86, DirectX 9)**
(`Battle_Realms_F.exe`, `4,523,008` bytes, SHA-256 `05a1572b7befa6854875171f4e2a777eb9ce8188ade2249bf809c2b1578e51e3`).
> **Note on Steam updates:** Newer Steam builds updated to **DirectX 11** are **not** compatible with this DirectX 9 static recompilation.

**No copyrighted game files are included in this source repository or in the
Launcher APK.** IDA databases, generated C, compiled game binaries, pre-built
workbook caches and game data archives are built or staged locally under
`build/` from your own installation.

## Download

- **[BattleRealmsRecomp-v0.10-clean.apk (~76 MB)](https://github.com/eendor/battle-realms-recomp/releases/download/v0.10-recomp/BattleRealmsRecomp-v0.10-clean.apk)** — default: boots straight into the game, no launcher popup, no HUD buttons
- **[BattleRealmsRecomp-v0.10-launcher-hud.apk (~76 MB)](https://github.com/eendor/battle-realms-recomp/releases/download/v0.10-recomp/BattleRealmsRecomp-v0.10-launcher-hud.apk)** — Launcher Hub on startup plus the customizable shortcut HUD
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

## Display mode

**Fit** is the default. To remove the port's display padding
(#14), choose
**Stretch to fill** from **Display settings** on the loading screen or from
**⚙ HUD → Display mode** in Launcher+HUD. On supported Android launchers
(7.1+), you can also long-press the app icon and open **Display settings**.
Stretch fills the window without cropping, but it can distort the image.
A physical notch or rounded corners may still cover the edges.

## What's new in v0.10-recomp

This is the last development release.

- **Mouse and keyboard (#15):** A connected mouse shows a pointer. Left click selects and presses buttons, right click gives the contextual order, and the wheel zooms. Keys from a physical keyboard reach the game. Touch keeps working, and the pointer hides when a finger touches the screen.
- **Display mode (#14):** Choose **Fit** (the default) or **Stretch to fill**. See [Display mode](#display-mode).
- **Saved settings (#18):** Brightness, difficulty, audio volumes and other game options are kept after the app restarts.
- **FPS limit and counter (#23):** In Launcher+HUD, the **⚙** HUD menu sets an FPS limit (Auto, 30, 45, 60, 90 or 120) and shows an on-screen FPS counter. Both settings are saved.
- **Steadier frame rate (#16):** The game's render threads run on the phone's fast CPU cores.
- **Background audio (#19):** Game audio pauses while the app is in the background.
- **Control groups (#22):** Buildings can no longer join a control group. A building in a group left the group's troops uncontrollable.
- **Well construction crash (#13):** A failed texture update no longer crashes the game while a well is built.
- **Quit:** Quitting from the game menu closes the app instead of restarting it.

## What's new in v0.9-recomp

- **Fixed Game Speed, Settings sliders & scrollable menus (#8):** Wired touch cursor updates and panel per-frame ticking (`fn_0064d827`) with pillarboxed 4:3 X-remapping, so Game Speed, Scroll Speed, audio sliders, Settings scrollbars/scroll arrows, and Skirmish list scrollbars all respond smoothly to taps and drags.
- **Fixed Pause & Resume from HUD (#11):** The HUD stays visible while paused via `P` (switching to `▶ RESM`) and tapping `P` or pressing Android Back now cleanly unpauses the match.
- **Added In-Game `ESC` Menu button to HUD (#12):** New `ESC` button on the customizable HUD (and Android Back during a match) invokes the in-game System/Options Menu (`fn_0051ab58`), and closes open menus or skips cutscenes when a menu/cutscene is active.
- **Map Rotation Toggle (#10):** Added a toggle in the HUD settings dialog (`⚙`) to enable or disable two-finger map rotation when zooming.
- **Fixed Floating 1-Column HUD Header Layout:** Prevented `◀` and `⚙` from clipping off the sides in 1-column Floating mode by placing the `✥` drag bar cleanly underneath and tightening max scroll height clear of the bottom-left game HUD.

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
issue #1.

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
