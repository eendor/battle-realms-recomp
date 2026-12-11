# ⚔️ Battle Realms static recompilation for ARM64 Android — Bring-Your-Own-Folder Edition

[![Release](https://img.shields.io/github/v/release/eendor/battle-realms-recomp?include_prereleases&style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![Android API 24+](https://img.shields.io/badge/Android-7.0%2B%20(API%2024)-3DDC84?style=flat-square&logo=android&logoColor=white)](https://github.com/eendor/battle-realms-recomp/releases)
[![ABI](https://img.shields.io/badge/ABI-arm64--v8a-blue?style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![License](https://img.shields.io/github/license/eendor/battle-realms-recomp?style=flat-square)](LICENSE)

> [!IMPORTANT]
> ⚠️ **Starting around December 17, 2026,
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

™️ **Trademark notice:** Battle Realms and Battle Realms: Zen Edition are
trademarks of their respective owners. This project is unofficial and
unaffiliated with Ed Del Castillo or Liquid Entertainment.

🎯 **Target Game Version:** **Battle Realms: Zen Edition `1.60.1` (32-bit x86, DirectX 9)**
(`Battle_Realms_F.exe`, `4,523,008` bytes, SHA-256 `05a1572b7befa6854875171f4e2a777eb9ce8188ade2249bf809c2b1578e51e3`).

> ⚠️ **Important (Steam DX11 Update):** Newer Steam builds updated to **DirectX 11** are **not** compatible with this DirectX 9 static recompilation. You must supply the **DirectX 9 (`1.60.1`)** PC folder.

You supply the PC game folder on your phone. BYO reads it in place without downloading the base game or making a second copy. Imported mods are kept separately in app storage.

> [!NOTE]
> 🛡️ **Google Play Protect.** These APKs are installed from GitHub, not Google Play, so Play Protect may offer to scan the app or warn that it comes from an unknown developer. Tap **Scan app**, or **More details → Install anyway**. The app is built from the source in this repository and contains no game files. v0.11.4 was blocked as a "Harmful app"; v0.11.5 and later remove the two v0.11.4 additions behind that block and install normally. If Play Protect blocks a release, report the exact message in an issue.

> [!TIP]
> 🌐 **Help fund online multiplayer.** Many players have asked for internet matches. Today multiplayer works only on the same Wi-Fi or hotspot. Mobile networks don't let phones accept incoming connections, so playing over the internet needs a server. The plan is a public game list where you can host or join a match from anywhere, plus a relay that carries the match traffic between players.
>
> Building it starts once donations can cover the server for the long term (hosting, bandwidth and upkeep). If you'd like online play, please support it on **[Ko-fi](https://ko-fi.com/X0E22BZ8QV)** and mention "online server" in your message. Progress will be posted here.

## 📥 Download (Bring-Your-Own-Folder Edition)

- **[BattleRealmsRecomp-v0.11.6-byo-folder.apk (~76 MB)](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11.6-byo-folder/BattleRealmsRecomp-v0.11.6-byo-folder.apk)** — clean edition: once your PC folder is set, boots straight into the game with no launcher popup and no HUD buttons
- **[BattleRealmsRecomp-v0.11.6-byo-folder-hud.apk (~76 MB)](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11.6-byo-folder/BattleRealmsRecomp-v0.11.6-byo-folder-hud.apk)** — Launcher Hub on startup plus the customizable shortcut HUD
- [All GitHub Releases & Release Notes](https://github.com/eendor/battle-realms-recomp/releases)

Requires Android 7.0 (API 24) or newer on a 64-bit ARM device (`arm64-v8a`).

## 📁 How to use (Bring Your Own Folder)

1. Copy your PC **Battle Realms: Zen Edition `1.60.1` (DirectX 9)** folder onto your Android phone (for example `/sdcard/BattleRealms/` or `/sdcard/Download/BattleRealms/`).
   - Select the folder that contains `Battle_Realms_F.exe` and `Battle Realms.xlsx`, not an archive or a data subfolder. Keep the original game folders when copying the installation.
2. Install one of the `BattleRealmsRecomp-v0.11.6-byo-folder*.apk` files and open it.
3. Tap **1. Grant Storage** to allow direct in-place reading of your game folder.
4. Tap **2. Browse Folder** and select your Battle Realms folder (or let the launcher auto-detect `/sdcard/BattleRealms`).
5. Tap **Play**.
   - Folder validation is read-only. The game can still write saves and settings
     to the Android copy during play, so keep your original PC folder separate.
   - The bundled Steam runtime, newly written workbook caches and saved game
     settings (`registry.txt`) are stored in app-private storage.

### 🧩 Importing a mod or map

Both BYO editions have an **Import Mod** button on the folder launcher. On Android 7.1+ long-press the app icon and choose **Import Mod** to open the picker even when BYO-Folder skips the launcher. **Display settings → Mods and custom maps** also opens the manager.

Choose a compatible data ZIP, loose map (`.bre` or `.sam`), or Zen 1.60.1 gameplay workbook (`.xlsx`). Tap **Choose active pack**, select the pack, then quit and relaunch. Select **Unmodified game** to turn it off. Windows executables, DLLs, and mods requiring newer game logic are unsupported. For ModDB or Nexus Mods, use a local data file.

### 🔄 Updating

Install the v0.11.6 BYO APK over the previous version to retain the folder selection, settings and saves. BYO does not include the standard editions’ in-app APK updater, so an earlier BYO install is not notified of this update.

### ❌ If the folder is rejected

The version label alone is not enough. The executable must match the build
the port was compiled against: `4,523,008` bytes and CRC32 `6f1745ed`. You can
also compare its SHA-256 against the one above. Changing `steam_api.dll` does
not change this check. BYO uses its own runtime DLL from app-private storage;
leave the Windows installation files alone. If your folder is still rejected,
share the exact launcher error (including the size or checksum it reports),
not your game files.

## 📺 Display mode

**Fit** is the default. To remove the port's display padding
(#14), choose
**Stretch to fill** from **Display settings** in the launcher or on the
loading screen, or from **⚙ HUD → Display mode** in Launcher+HUD. On supported
Android launchers (7.1+), you can also long-press the app icon and open
**Display settings**. Stretch fills the window without cropping, but it can
distort the image. A physical notch or rounded corners may still cover the
edges.

## 🆕 What's new in v0.11.6-byo-folder

- ⚡ **Faster game code:** v0.11.5 diagnostics reports from a Helio G95 phone show the game thread, not graphics, limiting busy scenes such as the burning huts in Kenji's first journey. There the graphics thread is busy about 5–6.5 ms per frame, and most slow frames are game-thread frames. The game's translated code was built with plain `-O2` for a generic ARMv8 core. It is now built with `-O3`, tuned for Cortex-A76-class fast cores (Helio G9x, Snapdragon 7xx/8xx, Dimensity). Tuning only changes instruction scheduling, so the APK still runs on every 64-bit ARM phone. Floating-point results and gameplay are unchanged: no fast-math, and the same strict-overflow and aliasing rules.
- 🔁 **Render queue:** the queue counters shared by the game and GL threads are on separate CPU cache lines, so a command no longer bounces one line between the two cores. The GL thread no longer writes freeze-report bookkeeping for every command. The freeze report reads the same information from the queue position.
- ✅ **Kept from v0.11.5:** sending only changed render state, background threads off the fast cores, and the "Recent frame split" report line.

## 🎮 Controls

- 🎯 **Orders:** tap terrain or a target with units selected for the contextual order. Tap the same spot again within 0.4 s (or double right click) to repeat it as a run.
- 🛡️ **Guard and Force Attack:** after **G** or **F**, the next tap is an order even on your own unit. Select healers, tap **G**, then tap the unit they should follow. **F** attacks the unit, building or object you tap next. The original game has no order to attack bare ground. Both buttons are in the BYO-Folder+HUD shortcut HUD; with a hardware keyboard the G and F keys work in both editions.
- 📖 **Reading buttons:** press and hold a command or technique button in a match to read its description. Lifting after about 0.6 s does not press it.
- 🖱️ **Mouse:** left click selects, left drag draws a selection box, right click orders (and cancels an armed ability cursor), middle drag pans, and the wheel zooms. Pushing the pointer to the screen edge scrolls the camera. While placing a building, the outline follows the pointer and left click places it.
- ⚙️ **Settings:** **Display settings** has 60%, 75%, native or automatic render resolution, an FPS limit (Unlimited by default), the graphics driver (ANGLE/Vulkan, Mesa Zink or Android GLES), **Test mouse and keyboard**, and **Share performance diagnostics**.

## 🛠️ Building from source

```powershell
# 1. Clean BYO-Folder APK (default)
.\gradlew.bat assembleRelease -PbundleGameData=launcher -PuiEdition=clean

# 2. Launcher + Shortcut HUD BYO-Folder APK
.\gradlew.bat assembleRelease -PbundleGameData=launcher -PuiEdition=hud
```

## 🧰 Requirements (for building from source)

- Your own copy of Battle Realms: Zen Edition (`1.60.1`, DirectX 9)
- IDA Pro with idalib (`import idapro`)
- Python 3 with `pefile` and `capstone` (Pillow for optional artwork)
- Android NDK r28c
