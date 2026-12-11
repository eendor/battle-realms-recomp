# Battle Realms static recompilation for ARM64 Android — Bring-Your-Own-Folder Edition

[![Release](https://img.shields.io/github/v/release/eendor/battle-realms-recomp?include_prereleases&style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![Android API 24+](https://img.shields.io/badge/Android-7.0%2B%20(API%2024)-3DDC84?style=flat-square&logo=android&logoColor=white)](https://github.com/eendor/battle-realms-recomp/releases)
[![ABI](https://img.shields.io/badge/ABI-arm64--v8a-blue?style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![License](https://img.shields.io/github/license/eendor/battle-realms-recomp?style=flat-square)](LICENSE)

> [!IMPORTANT]
> **Starting around December 17, 2026,
> this project will no longer be actively maintained.** Issues are closed and locked.
> Anyone who wants to keep maintaining it can fork the repository.

> **Branch note:** This is the **Bring-Your-Own-Folder (in-place, zero-download, zero-copy)**
> branch of `battle-realms-recomp`. Looking for the 1-tap auto-downloading edition?
> See the [`master`](https://github.com/eendor/battle-realms-recomp/tree/master) branch.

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

> **Important (Steam DX11 Update):** Newer Steam builds updated to **DirectX 11** are **not** compatible with this DirectX 9 static recompilation. You must supply the **DirectX 9 (`1.60.1`)** PC folder.

You supply the PC game folder on your phone. BYO reads it in place without downloading the base game or making a second copy. Imported mods are kept separately in app storage.

## Download (Bring-Your-Own-Folder Edition)

- **[BattleRealmsRecomp-v0.11.5-byo-folder.apk (~76 MB)](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11.5-byo-folder/BattleRealmsRecomp-v0.11.5-byo-folder.apk)** — clean edition: once your PC folder is set, boots straight into the game with no launcher popup and no HUD buttons
- **[BattleRealmsRecomp-v0.11.5-byo-folder-hud.apk (~76 MB)](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11.5-byo-folder/BattleRealmsRecomp-v0.11.5-byo-folder-hud.apk)** — Launcher Hub on startup plus the customizable shortcut HUD
- [All GitHub Releases & Release Notes](https://github.com/eendor/battle-realms-recomp/releases)

Requires Android 7.0 (API 24) or newer on a 64-bit ARM device (`arm64-v8a`).

## How to use (Bring Your Own Folder)

1. Copy your PC **Battle Realms: Zen Edition `1.60.1` (DirectX 9)** folder onto your Android phone (for example `/sdcard/BattleRealms/` or `/sdcard/Download/BattleRealms/`).
   - Select the folder that contains `Battle_Realms_F.exe` and `Battle Realms.xlsx`, not an archive or a data subfolder. Keep the original game folders when copying the installation.
2. Install one of the `BattleRealmsRecomp-v0.11.5-byo-folder*.apk` files and open it.
3. Tap **1. Grant Storage** to allow direct in-place reading of your game folder.
4. Tap **2. Browse Folder** and select your Battle Realms folder (or let the launcher auto-detect `/sdcard/BattleRealms`).
5. Tap **Play**.
   - Folder validation is read-only. The game can still write saves and settings
     to the Android copy during play, so keep your original PC folder separate.
   - The bundled Steam runtime, newly written workbook caches and saved game
     settings (`registry.txt`) are stored in app-private storage.

### Importing a mod or map

Both BYO editions have an **Import Mod** button on the folder launcher. On Android 7.1+ long-press the app icon and choose **Import Mod** to open the picker even when BYO-Folder skips the launcher. **Display settings → Mods and custom maps** also opens the manager.

Choose a compatible data ZIP, loose map (`.bre` or `.sam`), or Zen 1.60.1 gameplay workbook (`.xlsx`). Tap **Choose active pack**, select the pack, then quit and relaunch. Select **Unmodified game** to turn it off. Windows executables, DLLs, and mods requiring newer game logic are unsupported. For ModDB or Nexus Mods, use a local data file.

### Updating

Install the v0.11.5 BYO APK over the previous version to retain the folder selection, settings and saves. BYO does not include the standard editions’ in-app APK updater, so an earlier BYO install is not notified of this update.

### If the folder is rejected

The version label alone is not enough. The executable must match the build
the port was compiled against: `4,523,008` bytes and CRC32 `6f1745ed`. You can
also compare its SHA-256 against the one above. Changing `steam_api.dll` does
not change this check. BYO uses its own runtime DLL from app-private storage;
leave the Windows installation files alone. If your folder is still rejected,
share the exact launcher error (including the size or checksum it reports),
not your game files.

## Display mode

**Fit** is the default. To remove the port's display padding
(#14), choose
**Stretch to fill** from **Display settings** in the launcher or on the
loading screen, or from **⚙ HUD → Display mode** in Launcher+HUD. On supported
Android launchers (7.1+), you can also long-press the app icon and open
**Display settings**. Stretch fills the window without cropping, but it can
distort the image. A physical notch or rounded corners may still cover the
edges.

## What's new in v0.11.5-byo-folder

- **Play Protect.** v0.11.4 was blocked by Play Protect ("Harmful app blocked"); v0.11.3 was not. Of the two v0.11.4 additions that touch Android, this release removes both: the "Previous app exit" diagnostics line, which asked Android for the app's past process exits, and the native read of `/proc/self/status`. The report keeps peak memory (from `getrusage`) and every other v0.11.4 line. The APKs are signed with the same key as v0.11.3 and earlier, so they update in place. The app also no longer allows unencrypted (HTTP) connections; every download already used HTTPS.
- **Run (#33):** tap the same spot again within 0.4 s to repeat the order as a run, like a double click on PC (the game's own double-click handler). Further quick taps keep running. A double right click with a mouse also runs.
- **Mouse (#32):**
  - A right click while an ability or command cursor is armed now cancels it, as on PC. Before, it was sent as an order. If that order had no valid target, the cursor stayed armed, every left click then became an order too, and nothing could be selected.
  - Pushing the pointer past the edge of the game image (black bars or a display cutout) keeps the game cursor on that edge, so the camera scrolls. Before, the cursor was cleared there and edge scrolling stopped.

### Included from v0.11.4-byo-folder

- **Large modded matches (#31).** The game is a 32-bit program. On Windows it can use about 2 GB; this port gave its main heap a fixed 384 MB, which a modded match with 8 players on a 512×512 map can outgrow. The session then froze. The heap now continues into two unused parts of the game's address space (240 MB and 48 MB, 672 MB in total). Start-up and the boot caches still use only the original heap, so existing caches stay valid.
- **Diagnostics.** The report now shows memory use (game heap, extra heap, failed game allocations, app memory and peak) and freezes. When no frame is drawn for 5 s in the foreground, the report is saved at once and every 5 s after, with how long the freeze lasted, what the game thread is waiting for and the GL command being run. It also shows how Android says the previous session ended (Android 11 and later), such as low memory, a native crash or not responding.

### Included from v0.11.3-byo-folder

The v0.11.2.1 build, renumbered to match the standard release.

- **Remaining slow frames.** Shader programs built in earlier sessions are rebuilt at the first draw (the boot screen) instead of when an effect first appears. The game also records which parts of each archive it reads, and the next session reads those parts into memory in the background (at most 160 MB per archive, 512 MB in total), so a first read in a battle does not wait for flash. Diagnostics now split other slow frames into file reads, game thread, GPU and other. On a Mali-G76 phone (ANGLE/Vulkan, 2280×1026), the first v0.11.2 build averaged 140.6 FPS with a 99th-percentile frame of 18 ms, against 44.1 FPS and 64 ms under v0.11.1.
- **Main menu labels (#28).** On screens wider than 16:9 the labels sat right of their icons and crept toward the centre each time you returned to the menu. They are now placed from their original positions, centred under the icons.
- **Campaign cutscenes (#30).** While a cutscene could be skipped, every touch became a skip attempt, so buttons on panels shown during it (such as the campaign scroll) could not be tapped. Taps now reach the control; holding still for 0.75 s still skips.

### Included from v0.11.2-byo-folder

- **Frame rate in battles.** When the game updates the fog of war, it refreshes a small texture once for each unit. Each refresh copied the texture with `UpdateSurface`, which made the game wait for the GPU to finish all queued drawing, so a large battle meant many waits in one frame. The copy now runs in the game's own copy of the texture and is uploaded with the next draw. On ANGLE/Vulkan, the streaming vertex buffers place their fences once per frame instead of ending the render pass in the middle of a frame. ANGLE also keeps compiled shaders and Vulkan pipelines in the app cache between sessions (at most 96 MB). Render resolution and the FPS limit are unchanged. These changes have not been measured on a handset.
- **Guard and Force Attack.** After **G** or **F**, the next tap is an order even on your own unit; before, that tap selected the unit. Select healers, tap **G**, then tap the unit they should follow. **F** attacks the unit, building or object you tap next. The original game has no order to attack bare ground, and this port does not add one. G and F are in the BYO-Folder+HUD shortcut HUD; with a hardware keyboard the keys work in both editions.
- **Reading buttons.** Press and hold a command or technique button in a match to read its description. Lifting after about 0.6 s does not press it.
- **Mouse.** Left drag draws a selection box at once, left click selects, right click orders, middle drag pans, and the wheel zooms. While placing a building, the outline follows the pointer and left click places it.

### Included from v0.11.1-byo-folder

- The game thread no longer waits for the GL thread after every draw call. Draws, clears and presents are queued and drawn while the game prepares the next frame, at most one frame ahead. Texture, vertex and index data are copied into the queue when the game submits them, so the GL thread never reads memory the game may still change. Fixed-function shaders blend colors at medium precision (texture coordinates, clip planes and fog stay at high precision) and skip unused vertex outputs, and whole-target clears no longer use a scissor. Render resolution is unchanged. Updating switches a saved VSync limit to Unlimited once; numeric caps are kept. These changes have not yet been measured on a handset.

### Included from v0.11-byo-folder

- Import one data pack for the next session without overwriting the original folder. BYO-Folder still boots directly after setup.
- Both editions now expose 60%, 75%, native or automatic render resolution, frame-time diagnostics, and an FPS limit in **Display settings**. Unlimited is the default. A render-thread handoff fix addresses a startup stall.
- Improved mouse and keyboard event handling. **Display settings → Test mouse and keyboard** reports the events Android delivers. The APKs include ANGLE/Vulkan and Mesa Zink, with Android GLES as the fallback. **Display settings → Graphics driver** selects the provider for the next game start. Diagnostics report the renderer, frame times and zoom range. See the [standard release](https://github.com/eendor/battle-realms-recomp/releases/tag/v0.11-recomp) for the handset measurement.

## Building from source

```powershell
# 1. Clean BYO-Folder APK (default)
.\gradlew.bat assembleRelease -PbundleGameData=launcher -PuiEdition=clean

# 2. Launcher + Shortcut HUD BYO-Folder APK
.\gradlew.bat assembleRelease -PbundleGameData=launcher -PuiEdition=hud
```

## Requirements (for building from source)

- Your own copy of Battle Realms: Zen Edition (`1.60.1`, DirectX 9)
- IDA Pro with idalib (`import idapro`)
- Python 3 with `pefile` and `capstone` (Pillow for optional artwork)
- Android NDK r28c
