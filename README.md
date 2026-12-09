# Battle Realms static recompilation for ARM64 Android — Bring-Your-Own-Folder Edition

[![Release](https://img.shields.io/github/v/release/eendor/battle-realms-recomp?include_prereleases&style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![Android API 24+](https://img.shields.io/badge/Android-7.0%2B%20(API%2024)-3DDC84?style=flat-square&logo=android&logoColor=white)](https://github.com/eendor/battle-realms-recomp/releases)
[![ABI](https://img.shields.io/badge/ABI-arm64--v8a-blue?style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![License](https://img.shields.io/github/license/eendor/battle-realms-recomp?style=flat-square)](LICENSE)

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
**GOG edition:** [Battle Realms + Winter of the Wolf](https://www.gog.com/en/game/battle_realms_winter_of_the_wolf) is the classic release. This port requires the Zen Edition 1.60.1 executable identified above (Steam app ID 1025600).

> **Important (Steam DX11 Update):** Newer Steam builds updated to **DirectX 11** are **not** compatible with this DirectX 9 static recompilation. You must supply the **DirectX 9 (`1.60.1`)** PC folder.

You supply the PC game folder on your phone. BYO reads it in place without downloading the base game or making a second copy. Imported mods are kept separately in app storage.

## Download (Bring-Your-Own-Folder Edition)

- **[BattleRealmsRecomp-v0.11-byo-folder.apk (~76 MB)](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11-byo-folder/BattleRealmsRecomp-v0.11-byo-folder.apk)** — clean edition: once your PC folder is set, boots straight into the game with no launcher popup and no HUD buttons
- **[BattleRealmsRecomp-v0.11-byo-folder-hud.apk (~76 MB)](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11-byo-folder/BattleRealmsRecomp-v0.11-byo-folder-hud.apk)** — Launcher Hub on startup plus the customizable shortcut HUD
- [All GitHub Releases & Release Notes](https://github.com/eendor/battle-realms-recomp/releases)

Requires Android 7.0 (API 24) or newer on a 64-bit ARM device (`arm64-v8a`).

## How to use (Bring Your Own Folder)

1. Copy your PC **Battle Realms: Zen Edition `1.60.1` (DirectX 9)** folder onto your Android phone (for example `/sdcard/BattleRealms/` or `/sdcard/Download/BattleRealms/`).
   - Select the folder that contains `Battle_Realms_F.exe` and `Battle Realms.xlsx`, not an archive or a data subfolder. Keep the original game folders when copying the installation.
2. Install one of the `BattleRealmsRecomp-v0.11-byo-folder*.apk` files and open it.
3. Tap **1. Grant Storage** to allow direct in-place reading of your game folder.
4. Tap **2. Browse Folder** and select your Battle Realms folder (or let the launcher auto-detect `/sdcard/BattleRealms`).
5. Tap **Play**.
   - Folder validation is read-only. The game can still write saves and settings
     to the Android copy during play, so keep your original PC folder separate.
   - The bundled Steam runtime, newly written workbook caches and saved game
     settings (`registry.txt`) are stored in app-private storage.

### Importing a mod or map

Both BYO editions have an **Import Mod** button on the folder launcher. On Android 7.1+ long-press the app icon and choose **Import Mod** to open the picker even when BYO-Folder skips the launcher. **Display settings → Mods and custom maps** also opens the manager.

Choose a compatible data ZIP, loose map (`.bre` or `.sam`), or Zen 1.60.1 gameplay workbook (`.xlsx`). Tap **Choose active pack**, select the pack, then quit and relaunch. Select **Unmodified game** to turn it off. Windows executables, DLLs, and mods requiring newer game logic are unsupported. For ModDB or Nexus Mods, use a local data file; for Steam Workshop, transfer the compatible file from your PC. There is no subscription sync.

### Updating

Install the v0.11 BYO APK over the previous version to retain the folder selection, settings and saves. BYO does not include the standard editions’ in-app APK updater.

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

## What's new in v0.11-byo-folder

- Import one data pack for the next session without overwriting the original folder. BYO-Folder still boots directly after setup.
- Both editions now expose 60%, 75%, native or automatic render resolution, FPS limits, and frame-time diagnostics in **Display settings**. A render-thread handoff fix addresses a startup stall.
- Improved mouse and keyboard event handling. **Display settings → Test mouse and keyboard** reports the events Android delivers. Physical USB/Bluetooth gameplay and performance on low-end phones still need handset testing.

## What's new in v0.10-byo-folder

These were the changes in the public v0.10 release.

- **Mouse and keyboard (#15):** A connected mouse shows a pointer. Left click selects and presses buttons, right click gives the contextual order, and the wheel zooms. Keys from a physical keyboard reach the game. Touch keeps working, and the pointer hides when a finger touches the screen.
- **Display mode (#14):** Choose **Fit** (the default) or **Stretch to fill**. See [Display mode](#display-mode).
- **Saved settings (#18):** Brightness, difficulty, audio volumes and other game options are kept after the app restarts. They are saved in app-private storage, not in your game folder.
- **FPS limit and counter (#23):** In Launcher+HUD, the **⚙** HUD menu sets an FPS limit (Auto, 30, 45, 60, 90 or 120) and shows an on-screen FPS counter. Both settings are saved.
- **Steadier frame rate (#16):** The game's render threads run on the phone's fast CPU cores.
- **Background audio (#19):** Game audio pauses while the app is in the background.
- **Control groups (#22):** Buildings can no longer join a control group. A building in a group left the group's troops uncontrollable.
- **Well construction crash (#13):** A failed texture update no longer crashes the game while a well is built.
- **Quit:** Quitting from the game menu closes the app instead of restarting it.
- **Folder validation:** Folders are no longer rejected because of upper/lower case differences in file names.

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
