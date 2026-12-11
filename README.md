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

> [!NOTE]
> **Google Play Protect.** These APKs are installed from GitHub, not Google Play, so Play Protect may offer to scan the app or warn that it comes from an unknown developer. Tap **Scan app**, or **More details → Install anyway**. The app is built from the source in this repository and contains no game files. v0.11.4 was blocked as a "Harmful app"; v0.11.5 removes the two v0.11.4 additions behind that block and installs normally. If Play Protect blocks a release, report the exact message in an issue.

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

- **Heavy scenes:** at the farthest zoom in a large battle, the game can issue over 900 draw calls per frame. On a Mali-G76 phone the frame rate there fell to about 60 FPS. Two changes reduce the work per frame:
  - **Render state:** when a draw changes blending, depth, stencil or culling, the port now sends only the settings that changed, instead of all of them (about 20 GL calls).
  - **CPU cores:** the archive read-ahead, shader-cache, diagnostics and freeze-watchdog threads no longer run on the fast CPU cores kept for the game and GL threads. On phones with only two fast cores they competed with the game for them.

  These changes have not yet been measured on a handset. The diagnostics report has a new **Recent frame split** line: how long the GL thread was busy per frame, and how long the game thread waited for it. It shows which thread limits a heavy scene.
- **Play Protect:** v0.11.4 was blocked ("Harmful app blocked"); v0.11.3 was not. This release removes the two v0.11.4 additions that query the system: the "Previous app exit" diagnostics line, which asked Android for the app's past process exits, and the native read of `/proc/self/status`. Peak memory now comes from `getrusage`. The APKs are signed with the same key as v0.11.3, and the app no longer allows unencrypted (HTTP) connections.
- **Run (#33):** tap the same spot again within 0.4 s to repeat the order as a run, like a double click on PC. Further quick taps keep running. A double right click with a mouse also runs.
- **Mouse (#32):** a right click while an ability or command cursor is armed now cancels it, as on PC; before, an armed cursor could turn every left click into an order so nothing could be selected. Pushing the pointer past the edge of the game image (black bars or a display cutout) now keeps the cursor on that edge, so the camera scrolls.
- **Memory (#31):** when the game's 384 MB main heap fills (for example a modded 8-player match on a 512×512 map), it continues into 288 MB of unused address space instead of failing. The report shows heap use and freezes (no frame for 5 s).

If you installed v0.11.5 before it was re-released with the frame-rate changes, install it again from the links above.

## Controls

- **Orders:** tap terrain or a target with units selected for the contextual order. Tap the same spot again within 0.4 s (or double right click) to repeat it as a run.
- **Guard and Force Attack:** after **G** or **F**, the next tap is an order even on your own unit. Select healers, tap **G**, then tap the unit they should follow. **F** attacks the unit, building or object you tap next. The original game has no order to attack bare ground. Both buttons are in the BYO-Folder+HUD shortcut HUD; with a hardware keyboard the G and F keys work in both editions.
- **Reading buttons:** press and hold a command or technique button in a match to read its description. Lifting after about 0.6 s does not press it.
- **Mouse:** left click selects, left drag draws a selection box, right click orders (and cancels an armed ability cursor), middle drag pans, and the wheel zooms. Pushing the pointer to the screen edge scrolls the camera. While placing a building, the outline follows the pointer and left click places it.
- **Settings:** **Display settings** has 60%, 75%, native or automatic render resolution, an FPS limit (Unlimited by default), the graphics driver (ANGLE/Vulkan, Mesa Zink or Android GLES), **Test mouse and keyboard**, and **Share performance diagnostics**.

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
