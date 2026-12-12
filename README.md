# ⚔️ Battle Realms static recompilation for ARM64 Android

[![Release](https://img.shields.io/github/v/release/eendor/battle-realms-recomp?include_prereleases&style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![Android API 24+](https://img.shields.io/badge/Android-7.0%2B%20(API%2024)-3DDC84?style=flat-square&logo=android&logoColor=white)](https://github.com/eendor/battle-realms-recomp/releases)
[![ABI](https://img.shields.io/badge/ABI-arm64--v8a-blue?style=flat-square)](https://github.com/eendor/battle-realms-recomp/releases)
[![License](https://img.shields.io/github/license/eendor/battle-realms-recomp?style=flat-square)](LICENSE)
[![Android build](https://img.shields.io/badge/Android-v0.11.10-blue?style=flat-square)](#android-v01110)

<a href='https://ko-fi.com/X0E22BZ8QV' target='_blank'><img height='36' style='border:0px;height:36px;' src='https://storage.ko-fi.com/cdn/kofi6.png?v=6' border='0' alt='Buy Me a Coffee at ko-fi.com' /></a>

<p align="center">
  <img src="docs/media/tour.gif" width="720" alt="Animated tour: main menu, skirmish lobby and a match running on an Android phone">
  <br><sub>🎬 Running on a Xiaomi phone (Helio G95, Mali-G76) at its native 2400×1080 resolution.</sub>
</p>

📱 **Android v0.11.10:** [Download an APK](#android-downloads) or read [what changed](#android-v01110).

> [!NOTE]
> 🛡️ **Google Play Protect.** These APKs are installed from GitHub, not Google Play, so Play Protect may offer to scan the app before installing. Tap **Scan app** — starting with v0.11.7, Standard editions remove the high-risk `REQUEST_INSTALL_PACKAGES` and `MANAGE_EXTERNAL_STORAGE` permissions and scan as safe. The app is built from the source in this repository and contains no game files.

> [!IMPORTANT]
> 🌐 **Online PvP (Beta) server limit & v0.11.9 update notice:**
> - **v0.11.9 users — please update to v0.11.10:** Early `v0.11.9` builds send unbatched relay packets and reconnect every 15 seconds, which burns through the shared Online PvP relay quota very quickly. **v0.11.10** adds packet batching, broadcast throttling, and backoff so everyone can play longer.
> - **Cloudflare Workers free-tier cap ($5/month to remove):** Online PvP currently runs on Cloudflare Workers' free plan (capped at 100,000 requests/day, resetting daily at `00:00 UTC` / `8:00 AM PHT`). When the daily cap is hit, the app automatically falls back to local Wi-Fi LAN until the next reset.
> - **Help keep Online PvP online 24/7:** Keeping the relay on **Cloudflare Workers Paid costs $5/month** and removes the tight daily free-tier cap. If you'd like to help cover the monthly relay upkeep, please support it on **[Ko-fi](https://ko-fi.com/X0E22BZ8QV)** and mention `"online server"` in your message.

The public project was built with paid development tool subscriptions. If you'd like to support that work, see [Ko-fi](https://ko-fi.com/X0E22BZ8QV).

> [!IMPORTANT]
> ⚠️ **Starting around December 17, 2026,
> this project will no longer be actively maintained.** Issues are closed and locked.
> Anyone who wants to keep maintaining it can fork the repository.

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

The launcher APK contains the ARM64 recompiled runtime and the compatibility files, but not the PC game executable or the downloadable game-data archive. The lift, caches and data pack are staged locally under `build/`.

## 📸 Screenshots

<table>
<tr><td align="center"><img src="docs/media/main-menu.jpg" width="400" alt="Main menu"><br><sub>🏯 Main menu</sub></td><td align="center"><img src="docs/media/skirmish-lobby.jpg" width="400" alt="Skirmish lobby"><br><sub>⚔️ Skirmish setup, 8 players</sub></td></tr>
<tr><td align="center"><img src="docs/media/gameplay.jpg" width="400" alt="Gameplay"><br><sub>🌾 In a match, full HUD at native resolution</sub></td><td align="center"><img src="docs/media/launcher-download.jpg" width="400" alt="Game data download"><br><sub>📥 First launch: one-time game-data download</sub></td></tr>
</table>

## ✨ Features at a glance

| | Feature | Details |
| :---: | --- | --- |
| 🧠 | **The original game** | `Battle_Realms_F.exe` and its DLLs translated from x86 to C and compiled for ARM64. The original game logic runs; there is no emulator. |
| 🎨 | **Graphics** | Direct3D 9 translated to OpenGL ES 3, on ANGLE/Vulkan, Mesa Zink or Android GLES, selectable in **Display settings**. |
| 📐 | **Native resolution** | Renders at your screen's resolution by default, with 60% and 75% render scales for slower phones. |
| 🚀 | **Unlimited FPS** | No frame cap by default; VSync and 30–120 FPS limits are available. Rendering runs on its own thread, one frame behind the game. |
| 👆 | **Touch controls** | Tap to select and order, tap again to run, hold and drag for a selection box, hold a button to read it. HUD editions add shortcut buttons (G, F, SA, SC, control groups). |
| 🖱️ | **Mouse and keyboard** | USB or Bluetooth: click to select, right click to order, middle drag to pan, wheel to zoom, physical hotkeys. |
| 🧩 | **Mods and maps** | **Import Mod** takes data ZIPs, `.bre`/`.sam` maps and gameplay workbooks without touching the base game. |
| 🤝 | **LAN & Online PvP (Beta)** | Auto-connects to the shared public Online PvP lobby when internet is available (falls back silently to local LAN when offline). Toggle ON/OFF with 1 tap from the Launcher Hub, **⚙ HUD**, or **Display settings**, then host or join directly in Battle Realms' **Multiplayer** screen. |
| 📊 | **Diagnostics** | **Share performance diagnostics** reports FPS, frame times, draw calls, memory and freezes. |

## 🏗️ How it works

```mermaid
flowchart LR
  A["🗡️ Battle_Realms_F.exe<br/>x86 · Win32 · DirectX 9"] -->|"lifted to C"| B["📄 C source"]
  B -->|"clang · ARM64"| C["⚙️ Native game code"]
  C --> D["🪟 Host runtime<br/>Win32 · COM · DirectSound · ACM"]
  C --> E["🎨 Direct3D 9 calls<br/>recorded into a command queue"]
  E --> F["🧵 GL thread<br/>OpenGL ES 3"]
  F --> G["🖥️ ANGLE/Vulkan · Mesa Zink · Android GLES"]
```

The game thread runs the translated game and records its drawing commands. A separate GL thread replays them on the GPU while the game prepares the next frame.

<a id="android-downloads"></a>

## 📥 Android downloads

| v0.11.10 APK | What happens on launch | Import Mod |
| --- | --- | --- |
| 🧹 [Clean](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11.10-recomp/BattleRealmsRecomp-v0.11.10-clean.apk) | Downloads game data if needed, then boots directly. | No |
| 🎮 [Launcher+HUD](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11.10-recomp/BattleRealmsRecomp-v0.11.10-launcher-hud.apk) | Downloads missing game data automatically; opens the hub on subsequent launches. | Yes |
| 📁 [BYO-Folder](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11.10-byo-folder/BattleRealmsRecomp-v0.11.10-byo-folder.apk) | Select your PC game folder once; subsequent launches boot directly. | Yes |
| 🗂️ [BYO-Folder+HUD](https://github.com/eendor/battle-realms-recomp/releases/download/v0.11.10-byo-folder/BattleRealmsRecomp-v0.11.10-byo-folder-hud.apk) | Opens the folder launcher with the shortcut HUD available in game. | Yes |

[Standard release](https://github.com/eendor/battle-realms-recomp/releases/tag/v0.11.10-recomp) · [BYO-Folder release](https://github.com/eendor/battle-realms-recomp/releases/tag/v0.11.10-byo-folder)

Requires Android 7.0 (API 24) or newer on a 64-bit ARM device (`arm64-v8a`).
Install the APK over the existing app to keep downloaded data, saves and the mod library. The four APKs share an application ID and signing certificate. Only one edition can be installed at a time. Standard Clean ignores any selected mod pack without deleting it.

🔄 **Updates:** Standard Clean and Launcher+HUD check for a newer standard release at startup and offer **Download Update**, which opens the matching GitHub release APK in your browser. Install it over the existing app to keep your game data and saves. BYO-Folder editions are updated by installing the matching BYO APK manually.

🚀 **First launch:** The standard editions use three direct ZIP mirrors (Hugging Face, Internet Archive, and Google Drive) with HTTP resume and failover. When no usable game folder is present, setup starts automatically. The temporary ZIP is removed after extraction. BYO editions read the supplied game folder in place and do not download the base game.

<a id="android-v01110"></a>

## 🆕 Android v0.11.10

- 🖤 **Black screen on resume fixed (#38):** Always detaches and recreates the `EGLSurface` on surface resume/reattach (even when Android reuses the same `ANativeWindow` handle after locking the screen, minimizing, or switching apps), invalidates cached GL/FBO bindings on surface generation changes, coalesces `WM_ACTIVATEAPP` wake-up messages, and uses `singleTask` launch mode so returning to an active session never shows a black screen or resets overlays.
- 🖱️ **Sideways mouse camera movement fixed (#37):** Uses window-relative hover coordinates (`getLocationInWindow`), pins near-border `ACTION_HOVER_EXIT` events instead of recentering the cursor, and snaps left/right edges against both viewport and display-cutout safe bounds so sideways mouse camera scrolling works alongside up/down on notched and widescreen phones.
- ⚡ **Additional FPS improvements:** Caches the `Present` read-framebuffer attachment (eliminating per-frame `glCheckFramebufferStatus` stalls), skips redundant per-draw `ProgramKey` / `raster_state` / binding checks via state serials, and trims texture-stage uniform uploads (`u_tm`, `u_const`, `u_borders`, `u_bias`) to active stages.
- 🌐 **Online PvP relay batching & quota protection:** Coalesces bursty outbound WebSocket frames (`proto = 5`), throttles duplicate Goldberg UDP discovery broadcasts over WAN (3.5 s), lengthens idle keepalives, and adds exponential quota-aware reconnect backoff (`15s → 300s`).
- 🔢 **All v0.11.9 features & fixes included (`versionCode 25`):** 1-tap global Online PvP (250 slots) with silent offline LAN fallback, custom LAN player names, multi-pack mod + map mounting, custom-map `BitSet` crash guards, Clean diagnostics fix, touch HUD upgrade tooltips, peasant harvesting fix, and Play Protect-safe permissions.

🔄 **Updating (#34):** **All v0.11.9 users should update to v0.11.10** to pick up Online PvP relay batching/throttling (reducing free-tier server limit hits), plus the #37 mouse and #38 resume fixes. v0.11 and later notify you of this release at startup. Install over your existing app to keep your downloaded game data, saves and mods. If Android shows **"App not installed"** when updating from the brief initial v0.11.5 upload (which used a different signing key before v0.11.5 was re-released), uninstall that build completely (leave "Keep app data" unchecked) and install v0.11.10 cleanly.

## 🎮 Controls

- 🛡️ **Guard and Force Attack:** after **G** (guard) or **F** (force attack), the next tap is an order even on your own unit. Select healers, tap **G**, then tap the unit they should follow. **F** attacks the unit, building or object you tap next, including your own. The original game has no order to attack bare ground, and this port does not add one. Both buttons are in the shortcut HUD (Launcher+HUD and BYO-Folder+HUD). With a hardware keyboard, the G and F keys work in every edition.
- 🏃 **Running:** tap the same spot again within 0.4 s (or double right click) to repeat the order as a run.
- 📖 **Reading buttons:** press and hold a command or technique button in a match to read its description. Lifting after about 0.6 s does not press the button; a normal tap does.
- 🖱️ **Mouse:** left drag draws a selection box at once, left click selects, right click gives the contextual order (and cancels an armed ability cursor), middle drag pans, and the wheel zooms. While placing a building, the outline follows the pointer and left click places it.
- 👥 **Selecting an army:** drag a box with the mouse, or press and hold one finger, then drag. The HUD's **SA** (Shift+A) selects all units on screen and **SC** (Shift+C) all combat units; control groups **C1–C0** keep a selection.

## 🖼️ Graphics and frame pacing

Community (Launcher+HUD) uses native render resolution on Auto. Clean uses 75% on low-RAM devices or devices with up to 4 GiB, otherwise native resolution. Display settings lets you choose 60%, 75%, or 100%; an explicit selection takes precedence. Resolution changes apply at the next game start. The FPS limit defaults to Unlimited. VSync and 30, 45, 60, 90 or 120 FPS caps remain selectable.

All four editions include ANGLE/Vulkan and Mesa Zink. Auto tries Zink when Android exposes a Turnip, PanVK or RADV Vulkan driver, and ANGLE on other hardware Vulkan devices. If a provider cannot initialize, the launcher tries the next one, ending with Android GLES. The APKs use the Vulkan driver available on the device; they do not install a new kernel or Vulkan driver. You can also select a provider in **Display settings → Graphics driver**. **Display settings → Share performance diagnostics** reports the renderer, resolution, 95th- and 99th-percentile frame times, worst frame, draw count and camera zoom range.

## 🧩 Mods and maps

Tap **Import Mod** in the Launcher+HUD hub or on either BYO-Folder launcher screen to open Android’s file picker. On Android 7.1+ you can also long-press the app icon and choose **Import Mod**; this works even when BYO-Folder boots directly. After importing, tap **Choose primary pack** and optionally **Choose additional map pack**, then restart the game. **Display settings → Mods and custom maps** lets you manage packs later. Deselect either slot to turn that pack off. The additional map pack must contain only Levels data, and takes precedence on duplicate map paths; both layers are mounted without modifying the base game or saves. Standard Clean has no mod manager or import shortcut and never mounts an imported pack.

- **[ModDB](https://www.moddb.com/games/battle-realms/mods) / [Nexus Mods](https://www.nexusmods.com/battlerealmszenedition):** use a data-only ZIP for Zen 1.60.1, a loose `.bre` / `.sam` map, or a compatible gameplay `.xlsx`. For 7z/RAR, extract on your computer and ZIP the game data folders. A ZIP may have a wrapper folder; for example `MyMod/Textures/Textures.H2O` replaces the stock archive, while `Levels/My Map.bre` adds a map. Supported asset folders are `Levels`, `AIProfiles`, `Effects`, `Interface`, `Models`, `Sound`, `Terrain` and `Textures`.
- A gameplay workbook is mounted as `Battle Realms.xlsx`. Its first boot may take longer while the game builds that pack's own caches. Windows EXEs, DLLs, trainers, installers, replacement engines and classic-version database mods are not supported. A successful import confirms file layout, not gameplay compatibility. Use the same game data on every device in multiplayer.

## 🖱️ Mouse and keyboard

Use **Display settings → Test mouse and keyboard** to check the buttons, wheel, and physical key codes Android delivers. In game, left click selects, left drag draws a selection box, right click issues a contextual order, middle drag pans the camera, and the wheel zooms. Hovering moves the building outline while placing. Physical Shift/Ctrl/Alt are captured with right clicks; keyboard events support both DirectInput record sizes. Leaving the app or disconnecting an active device releases held inputs. On the ARM64 Android 8.1 emulator, the panel recognized injected mouse taps and keyboard events. Android's file picker imported a real map pack, and mouse clicks opened New Game and started a skirmish. Physical USB/Bluetooth gameplay remains unverified.

## 📺 Display mode

**Fit** is the default. To remove the port's display padding
(#14), choose
**Stretch to fill** from **Display settings** on the loading screen or from
**⚙ HUD → Display mode** in Launcher+HUD. On supported Android launchers
(7.1+), you can also long-press the app icon and open **Display settings**.
Stretch fills the window without cropping, but it can distort the image.
A physical notch or rounded corners may still cover the edges.

## 🚀 Startup and boot caches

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

## 🗂️ Layout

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

## ❓ FAQ

<details>
<summary><b>📦 Is the game included?</b></summary>

No game files are in the APK. The standard editions download the game data on first launch (with resume and three mirrors). BYO-Folder editions use your own PC game folder instead.

</details>

<details>
<summary><b>🛡️ Play Protect warns me. Is it safe?</b></summary>

The APKs come from GitHub, not Google Play, so Play Protect may offer a scan or warn about an unknown developer. Tap **Scan app**, or **More details → Install anyway**. The app is built from the source in this repository.

</details>

<details>
<summary><b>📱 Will it run on my phone?</b></summary>

Android 7.0 (API 24) or newer on a 64-bit ARM (`arm64-v8a`) phone. Faster CPU cores matter most, because the game's own code runs on one core.

</details>

<details>
<summary><b>🐢 The frame rate is low. What helps?</b></summary>

In **Display settings**, lower the render scale to 75% or 60%, keep the FPS limit on Unlimited, and try another **Graphics driver**. Phones also slow down when hot, so let it cool. **Share performance diagnostics** shows whether graphics or the game itself is the limit.

</details>

<details>
<summary><b>⬛ Black screen or crash at start?</b></summary>

Open **Display settings → Graphics driver** and pick another provider (ANGLE/Vulkan, Mesa Zink or Android GLES). The launcher already falls back automatically when a provider fails to start.

</details>

<details>
<summary><b>🌐 Can I play online?</b></summary>

Not yet. Multiplayer works on the same Wi-Fi or hotspot. Internet play needs a server, which is planned once donations can cover it.

</details>

## 🧰 Requirements

- Your own copy of Battle Realms: Zen Edition
- IDA Pro with idalib (`import idapro`)
- Python 3 with `pefile` and `capstone` (Pillow for optional artwork)
- Android NDK r28c

---

<sub>📸 Screenshots and the animated tour are from Battle Realms: Zen Edition running on this port.</sub>
