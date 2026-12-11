# Battle Realms static recompilation for ARM64 Android

[![Release](https://img.shields.io/github/v/release/eendor/battle-realms-recomp?include_prereleases&style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![Android API 24+](https://img.shields.io/badge/Android-7.0%2B%20(API%2024)-3DDC84?style=flat-square&logo=android&logoColor=white)](https://github.com/eendor/battle-realms-recomp/releases)
[![ABI](https://img.shields.io/badge/ABI-arm64--v8a-blue?style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![License](https://img.shields.io/github/license/eendor/battle-realms-recomp?style=flat-square)](LICENSE)
[![Android build](https://img.shields.io/badge/Android-v0.11.5-blue?style=flat-square)](#android-v0115)

<a href='https://ko-fi.com/X0E22BZ8QV' target='_blank'><img height='36' style='border:0px;height:36px;' src='https://storage.ko-fi.com/cdn/kofi6.png?v=6' border='0' alt='Buy Me a Coffee at ko-fi.com' /></a>

**Android v0.11.5:** [Download an APK](#android-downloads) or read [what changed](#android-v0115).

The public project was built with paid development tool subscriptions. If you'd like to support that work, see [Ko-fi](https://ko-fi.com/X0E22BZ8QV).

> [!IMPORTANT]
> **Starting around December 17, 2026,
> this project will no longer be actively maintained.** Issues are closed and locked.
> Anyone who wants to keep maintaining it can fork the repository.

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

The launcher APK contains the ARM64 recompiled runtime and the compatibility files, but not the PC game executable or the downloadable game-data archive. The lift, caches and data pack are staged locally under `build/`.

## Android downloads

| v0.11.5 APK | What happens on launch | Import Mod |
| --- | --- | --- |
| [Clean](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11.5-recomp/BattleRealmsRecomp-v0.11.5-clean.apk) | Downloads game data if needed, then boots directly. | No |
| [Launcher+HUD](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11.5-recomp/BattleRealmsRecomp-v0.11.5-launcher-hud.apk) | Downloads missing game data automatically; opens the hub on subsequent launches. | Yes |
| [BYO-Folder](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11.5-byo-folder/BattleRealmsRecomp-v0.11.5-byo-folder.apk) | Select your PC game folder once; subsequent launches boot directly. | Yes |
| [BYO-Folder+HUD](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11.5-byo-folder/BattleRealmsRecomp-v0.11.5-byo-folder-hud.apk) | Opens the folder launcher with the shortcut HUD available in game. | Yes |

[Standard release](https://github.com/eendor/battle-realms-recomp/releases/tag/v0.11.5-recomp) · [BYO-Folder release](https://github.com/eendor/battle-realms-recomp/releases/tag/v0.11.5-byo-folder)

Requires Android 7.0 (API 24) or newer on a 64-bit ARM device (`arm64-v8a`).
Install the APK over the existing app to keep downloaded data, saves and the mod library. The four APKs share an application ID and signing certificate. Only one edition can be installed at a time. Standard Clean ignores any selected mod pack without deleting it.

**Updates:** Standard Clean and Launcher+HUD check for a newer standard release at startup and offer **Update Now** for the matching edition. Android asks you to confirm installation. BYO-Folder editions are updated by installing the matching BYO APK manually.

**First launch:** The standard editions use four direct ZIP mirrors with HTTP resume and failover. When no usable game folder is present, setup starts automatically. The temporary ZIP is removed after extraction. BYO editions read the supplied game folder in place and do not download the base game.

## Android v0.11.5

### Play Protect

v0.11.4 was blocked by Play Protect ("Harmful app blocked"); v0.11.3 was not. Of the two v0.11.4 additions that touch Android, this release removes both: the "Previous app exit" diagnostics line, which asked Android for the app's past process exits, and the native read of `/proc/self/status`. The report keeps peak memory (from `getrusage`) and every other v0.11.4 line. The APKs are signed with the same key as v0.11.3 and earlier, so they update in place. The app also no longer allows unencrypted (HTTP) connections; every download already used HTTPS.

### Controls

- **Run (#33):** tap the same spot again within 0.4 s to repeat the order as a run, like a double click on PC (the game's own double-click handler). Further quick taps keep running. A double right click with a mouse also runs.
- **Mouse (#32):**
  - A right click while an ability or command cursor is armed now cancels it, as on PC. Before, it was sent as an order. If that order had no valid target, the cursor stayed armed, every left click then became an order too, and nothing could be selected.
  - Pushing the pointer past the edge of the game image (black bars or a display cutout) keeps the game cursor on that edge, so the camera scrolls. Before, the cursor was cleared there and edge scrolling stopped.

**Updating:** v0.11 and later offer this release at startup with **Update Now**.

## Android v0.11.4

### Large modded matches (#31)

The game is a 32-bit program. On Windows it can use about 2 GB; this port gave its main heap a fixed 384 MB. A modded match with 8 players on a 512×512 map can outgrow that. When the heap was full, the game's next allocation failed and the session froze.

The main heap now continues into two unused parts of the game's address space when it fills: 240 MB below it and 48 MB above the game's DLLs, 672 MB in total. Start-up and the boot caches still use only the original heap, so existing `workbook.cache` and `scriptcmd.cache` files stay valid. Memory is only used when the game asks for it.

### Diagnostics

A freeze or a kill used to leave the last 5-second report behind, with "Stop Reason: none". The report now also shows:

- **Memory:** how far the game heap and the extra heap have grown, game allocations that failed, and the app's memory use and peak.
- **Freezes:** when no frame is drawn for 5 s while the game is in the foreground, the report is saved straight away and every 5 s after. It records how long the freeze has lasted and what the game thread is doing: running game code or waiting for the GL thread, the GPU or room in the command queue. It also records the GL command being run. The hub summary shows the freeze count.
- **Previous app exit:** how Android says the last session ended (Android 11 and later). For example: low on memory, native crash, not responding, or closed by the user.

**Updating:** v0.11 and later offer this release at startup with **Update Now**.

## Android v0.11.3

v0.11.3 is the v0.11.2.1 build renumbered, so v0.11.2 installs offer it as an update.


On a Mali-G76 phone (ANGLE/Vulkan, 2280×1026, Unlimited), the first v0.11.2 build averaged **140.6 FPS** in recent frames, with a 99th-percentile frame of 18 ms. Under v0.11.1 on the same phone those were 44.1 FPS and 64 ms. Frames over 33 ms fell from 1.05% to 0.35% (the sessions played different scenes). With the changes below (as v0.11.2.1), the same phone averaged **153.0 FPS** with a 14 ms 99th-percentile frame. No slow frame came from a shader build or a file read; 31 of the 46 frames over 50 ms were the game thread itself.

### Remaining slow frames

This release goes after the frames that are still slow:

- **Shaders:** programs built in earlier sessions are rebuilt at the first draw (the boot screen) instead of when an effect first appears. With the cache above, this mostly loads stored binaries. The list is kept in the app cache.
- **Game files:** the archives are read from flash the first time the game needs a model, effect or sound, which can stall a frame in a battle. The game now records which parts of each archive it reads. The next session reads those parts into memory in the background (at most 160 MB per archive and 512 MB in total). Android can drop that memory again when it needs it.
- **Diagnostics:** slow frames not caused by a shader, readback or large upload are now split into file reads, waiting for the game thread, waiting for the GPU, and other.

Render resolution and the FPS limit are unchanged.

### Fixes

- **Main menu labels (#28):** on screens wider than 16:9 the game pulls the labels toward the centre by moving their left edge, so the text sat to the right of its icon. It did this again each time you returned to the menu, until "Quit" touched "Options". The labels are now placed from their original position, centred under their icons.
- **Campaign cutscenes (#30):** while a cutscene could be skipped, every touch became a skip attempt, so buttons on panels shown during it (such as the campaign scroll) could not be tapped. A tap on a control now reaches it; holding still for 0.75 s still skips, without pressing the control.

**Updating:** v0.11, v0.11.1, v0.11.2 and v0.11.2.1 offer this release at startup with **Update Now**. The updater now compares four version numbers, so later point releases are offered too.

## Android v0.11.2

### Frame rate in battles

When the game updates the fog of war, it refreshes a small texture once for each unit. Each refresh copied the texture with `UpdateSurface`, which made the game wait for the GPU to finish all queued drawing, so a large battle meant many waits in one frame. That is why the frame rate dropped when armies fought. The copy now runs in the game's own copy of the texture and is uploaded with the next draw, so the game no longer waits. Copies whose source the GPU drew still wait, as before.

On ANGLE/Vulkan (the Auto choice on most phones), a fence placed in the middle of a frame ended the GPU's render pass early, so the frame was written to memory and read back. The streaming vertex buffers now place their fences once per frame, at present.

ANGLE now keeps its compiled shaders and Vulkan pipelines in the app's cache folder between sessions (at most 96 MB; old entries are removed first). The first time an effect appears it is still compiled; after that it loads from the cache. Android already does this for its own GLES driver.

Render resolution and the FPS limit are unchanged.

### Controls

- **Guard and Force Attack:** after **G** (guard) or **F** (force attack), the next tap is an order even on your own unit. Before, that tap selected the unit instead. Select healers, tap **G**, then tap the unit they should follow. **F** attacks the unit, building or object you tap next, including your own. The original game has no order to attack bare ground, and this port does not add one. Both buttons are in the shortcut HUD (Launcher+HUD and BYO-Folder+HUD). With a hardware keyboard, the G and F keys work in every edition.
- **Reading buttons:** press and hold a command or technique button in a match to read its description. Lifting after about 0.6 s does not press the button; a normal tap does.
- **Mouse:** left drag draws a selection box at once, left click selects, right click gives the contextual order, middle drag pans, and the wheel zooms. While placing a building, the outline follows the pointer and left click places it.
- **Selecting an army:** drag a box with the mouse, or press and hold one finger, then drag. The HUD's **SA** (Shift+A) selects all units on screen and **SC** (Shift+C) all combat units; control groups **C1–C0** keep a selection.

### Graphics and frame pacing

Community (Launcher+HUD) uses native render resolution on Auto. Clean uses 75% on low-RAM devices or devices with up to 4 GiB, otherwise native resolution. Display settings lets you choose 60%, 75%, or 100%; an explicit selection takes precedence. Resolution changes apply at the next game start. The FPS limit defaults to Unlimited. VSync and 30, 45, 60, 90 or 120 FPS caps remain selectable.

All four editions include ANGLE/Vulkan and Mesa Zink. Auto tries Zink when Android exposes a Turnip, PanVK or RADV Vulkan driver, and ANGLE on other hardware Vulkan devices. If a provider cannot initialize, the launcher tries the next one, ending with Android GLES. The APKs use the Vulkan driver available on the device; they do not install a new kernel or Vulkan driver. You can also select a provider in **Display settings → Graphics driver**. **Display settings → Share performance diagnostics** reports the renderer, resolution, 95th- and 99th-percentile frame times, worst frame, draw count and camera zoom range.

A pre-release Community build on the Mali-G76 phone using ANGLE/Vulkan at 2280×1026 averaged **38.9 displayed FPS** across 225 seconds at full zoom. That measurement predates the v0.11 animation optimization and the v0.11.1 render queue.

### Mods and maps

Tap **Import Mod** in the Launcher+HUD hub or on either BYO-Folder launcher screen to open Android’s file picker. On Android 7.1+ you can also long-press the app icon and choose **Import Mod**; this works even when BYO-Folder boots directly. After importing, tap **Choose active pack** and restart the game. **Display settings → Mods and custom maps** lets you manage packs later. Choose **Unmodified game** to turn a pack off. Only one pack is active at a time; importing does not overwrite the base game or saves. Standard Clean has no mod manager or import shortcut and never mounts an imported pack.

- **[ModDB](https://www.moddb.com/games/battle-realms/mods) / [Nexus Mods](https://www.nexusmods.com/battlerealmszenedition):** use a data-only ZIP for Zen 1.60.1, a loose `.bre` / `.sam` map, or a compatible gameplay `.xlsx`. For 7z/RAR, extract on your computer and ZIP the game data folders. A ZIP may have a wrapper folder; for example `MyMod/Textures/Textures.H2O` replaces the stock archive, while `Levels/My Map.bre` adds a map. Supported asset folders are `Levels`, `AIProfiles`, `Effects`, `Interface`, `Models`, `Sound`, `Terrain` and `Textures`.
- A gameplay workbook is mounted as `Battle Realms.xlsx`. Its first boot may take longer while the game builds that pack's own caches. Windows EXEs, DLLs, trainers, installers, replacement engines and classic-version database mods are not supported. A successful import confirms file layout, not gameplay compatibility. Use the same game data on every device in multiplayer.

### Mouse and keyboard

Use **Display settings → Test mouse and keyboard** to check the buttons, wheel, and physical key codes Android delivers. In game, left click selects, left drag draws a selection box, right click issues a contextual order, middle drag pans the camera, and the wheel zooms. Hovering moves the building outline while placing. Physical Shift/Ctrl/Alt are captured with right clicks; keyboard events support both DirectInput record sizes. Leaving the app or disconnecting an active device releases held inputs. On the ARM64 Android 8.1 emulator, the panel recognized injected mouse taps and keyboard events. Android's file picker imported a real map pack, and mouse clicks opened New Game and started a skirmish. Physical USB/Bluetooth gameplay remains unverified.

## Display mode

**Fit** is the default. To remove the port's display padding
(#14), choose
**Stretch to fill** from **Display settings** on the loading screen or from
**⚙ HUD → Display mode** in Launcher+HUD. On supported Android launchers
(7.1+), you can also long-press the app icon and open **Display settings**.
Stretch fills the window without cropping, but it can distort the image.
A physical notch or rounded corners may still cover the edges.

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
