# Battle Realms static recompilation for ARM64 Android — Bring-Your-Own-Folder Edition

[![Release](https://img.shields.io/github/v/release/eendor/battle-realms-recomp?include_prereleases&style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![Android API 24+](https://img.shields.io/badge/Android-7.0%2B%20(API%2024)-3DDC84?style=flat-square&logo=android&logoColor=white)](https://github.com/eendor/battle-realms-recomp/releases)
[![ABI](https://img.shields.io/badge/ABI-arm64--v8a-blue?style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![License](https://img.shields.io/github/license/eendor/battle-realms-recomp?style=flat-square)](LICENSE)

> **Branch note:** This is the **Bring-Your-Own-Folder (in-place, zero-download, zero-copy)**
> branch of `battle-realms-recomp`. Looking for the 1-tap auto-downloading edition?
> See the [`master`](https://github.com/eendor/battle-realms-recomp/tree/master) branch.

Work in progress. This project translates the original Windows
*Battle Realms: Zen Edition* executable (`Battle_Realms_F.exe`) and its guest
DLLs from x86 to C, then builds them for ARM64 Android. It runs the original
game logic. The host runtime provides Win32, COM, Direct3D 9, DirectSound and
ACM. Direct3D 9 is translated to OpenGL ES 3.

**Target Game Version:** **Battle Realms: Zen Edition `1.60.1` (32-bit x86, DirectX 9)**
(`Battle_Realms_F.exe`, `4,523,008` bytes, SHA-256 `05a1572b7befa6854875171f4e2a777eb9ce8188ade2249bf809c2b1578e51e3`).
> **Important (Steam DX11 Update):** Newer Steam builds updated to **DirectX 11** are **not** compatible with this DirectX 9 static recompilation. You must supply the **DirectX 9 (`1.60.1`)** PC folder.

**Zero copyrighted game files and zero download URLs are included in this branch
or in the BYO-Folder APK.** You supply your own PC *Battle Realms: Zen Edition*
folder on your phone and the launcher runs it directly in-place without copying
or modifying your game files.

## Download (Bring-Your-Own-Folder Edition)

- **[Direct Download: BattleRealmsRecomp-v0.7-byo-folder.apk (~89 MB)](https://github.com/eendor/battle-realms-recomp/releases/download/v0.7-byo-folder/BattleRealmsRecomp-v0.7-byo-folder.apk)**
- [All GitHub Releases & Release Notes](https://github.com/eendor/battle-realms-recomp/releases)

## How to use (In-Place, Zero Copy, Zero Download)

1. Copy your PC **Battle Realms: Zen Edition** installation folder onto your
   Android phone (for example, `/storage/emulated/0/BattleRealms` or anywhere on
   internal storage).
2. Install and open **`BattleRealmsRecomp-v0.7-byo-folder.apk`**.
3. Tap **"1. Grant Storage"** to grant All Files Access (required on Android 11+
   so native code can read your game folder directly in-place without copying).
4. Tap **"2. Browse Folder"** to pick your folder using the built-in in-app
   folder browser (avoids Android SAF's *"Can't use this folder"* restriction),
   or let it auto-detect `BattleRealms` / `Battle Realms` / `Games/BattleRealms`
   / `Download/BattleRealms`.
5. Tap **"Play"**!
   - Runs directly in-place from your folder — zero copying, zero downloads,
     zero modifications to your Steam/PC files.
   - Only the open-source Goldberg `steam_api.dll` runtime and one-time
     first-launch workbook caches (`workbook.cache`, `scriptcmd.cache`) are
     stored in app-private storage.
   - First launch takes ~1 minute to build the workbook cache; every launch
     after that boots straight to the Main Menu in ~16 seconds.

## Required files in your PC folder

- `Battle_Realms_F.exe`
- `Battle Realms.xlsx`
- `Interface/`, `Levels/`, `Models/`, `Sound/`, `Terrain/`, `Textures/`, `Scripts/`

## What's new in v0.7-byo-folder

- **Launcher-first workflow with Share Diagnostics & Render Scale:** Opens on the Launcher screen first (Folder Picker + Play + Render Scale `55%–100%` + Share Diagnostics with FPS metrics, worst frame time, draw calls/frame, and `workbook.cache` / `scriptcmd.cache` HIT/MISS details).
- **Smart Control Groups (`1`–`9`, `0`) restored & upgraded (native GLES bar, zero overlay):** Tap empty to assign, tap occupied with other units selected to add, tap occupied to select (double-tap center), hold unselected occupied slot to clear/remove group.
- **Chained Building Rally Points:** With a training building selected, tapping another friendly building sets a rally point directly onto it for continuous unit production (double-tap to select the second building).

## Earlier highlights (v0.6-byo-folder)

- **Mali-safe anti-stutter pass:** Exact-size `glBufferData(GL_STREAM_DRAW)` for `DrawPrimitiveUP` and `glBufferSubData` + `D3DLOCK_DISCARD` orphaning (avoids Mali per-unmap `glMapBufferRange` stalls), per-program uniform dirty tracking, reusable texture decode scratch buffer, and faster lock-light DirectSound mixer.
- **Smooth frame pacer & FPS Limit (`Auto / 30 / 60 / 90 / 120`):** Built right into both the launcher and loading screen with dynamic ADPF CPU target updates.
- **Developer Playbook (`docs/playbook/`):** Full breakdown of the custom Direct3D 9 → OpenGL ES 3.0 graphics layer and proven static recompilation tricks.

## Highlights (v0.6-recomp / v0.4-recomp engine)

- **Big-battle FPS optimizations:** Cached FBO attachments, zero per-draw
  `glGetError()` stalls, CPU-side normal/eye matrix precompute, GLES3 state
  caching, `glMapBufferRange` streaming vertex/index ring buffers, Android ADPF
  Performance Hints, and `-O3` runtime builds.
- **Refined touch controls:** 1-finger swipe camera pan, hold (~0.24 s) + drag
  box-select, 2-finger quick tap anywhere (or double-tap) to deselect, and
  hold-and-drag 360° building placement rotation.
- **All 67 campaign DLLs + Goldberg offline LAN.**

Thanks to [@shietgrupe-cpu13](https://github.com/shietgrupe-cpu13) for the
bring-your-own-folder launcher idea, building rotation, and double-tap deselect
suggestions!

See [touch controls](docs/TOUCH_UX.md), [guest input bindings](docs/RECOMP_INPUT.md), and the [Static Recompilation & Graphics Playbook](docs/playbook/README.md).

## Building the BYO-Folder APK from source

```powershell
.\recompapp\gradlew.bat -p recompapp assembleDebug -PbundleGameData=launcher -PrecompLib=D:\path\to\librecomp.a
```
