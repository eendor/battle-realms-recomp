# Battle Realms static recompilation for ARM64 Android

Work in progress. This project translates the original Windows
*Battle Realms: Zen Edition* executable (`Battle_Realms_F.exe`) and its guest
DLLs from x86 to C, then builds them for ARM64 Android. It runs the original
game logic. The host runtime provides Win32, COM, Direct3D 9, DirectSound and
ACM. Direct3D 9 is translated to OpenGL ES 3.

**No game files are included in this source repository.** IDA databases,
generated C, compiled game binaries and assets are built or staged locally
under `build/` from your own installation.

## Download

[BattleRealmsRecomp-debug.apk on Google Drive](https://drive.google.com/file/d/1RhpycV4tSScyIiIWs2QVdhGxFrnz3uDE/view?usp=sharing)

The bundled debug APK is about 2 GB and requires Android 7.0 (API 24) or newer
on a 64-bit ARM device. Install it with `adb install -r BattleRealmsRecomp-debug.apk`
or open the APK on the device. Use an in-place update rather than uninstalling
or clearing app data if you want to keep local files. The first launch extracts
the bundled data into the app's private storage.

## Checkpoint: touch dialogs and loading screen

- The original main menu and Skirmish run on the test Redmi. Peasant movement
  and training were playtested. With units selected, tap a friendly
  building to issue the original contextual order; double-tap to select it.
- Settings dialogs now use the active game panel for touch. The VSync restart
  notice's **OK** was confirmed by finger on the Redmi. The same routing
  handles Story's difficulty prompt, but the Story **Yes/No** paths still need
  a device pass.
- The APK has a new launcher logo and a loading screen until the first game
  frame. On the staged-data test, launch to the original menu took about
  **97 seconds**. The loading screen is feedback, not a startup speedup.
- The compact **1–9** group chips sit in the top-left safe area. Touch invokes
  original game commands and reverses the actual presented-frame transform.
  The two-finger rotation has a twist threshold so small pinch changes do not
  rotate the view.
- The bundle includes the supplied Goldberg `steam_api.dll` for offline LAN
  and all **67** campaign script DLLs. Story reaches the original difficulty
  prompt. Campaign progression, save/load after relaunch, and a complete LAN
  match with Windows have not yet been verified.

Known issues: startup exceeds the 30-second target, and black off-map wedges
are still visible near some map edges.

## Layout

| Path | What it is |
| --- | --- |
| `tools/ida_make_db.py`, `tools/recomp_export.py`, `tools/rebase_pe.py` | IDA database creation, code export and PE rebasing |
| `recomp/gen_entrypoints.py` | Mid-function entries from relocations, chunk starts and cross-function branches |
| `recomp/recompile.py`, `recomp/lift.py`, `recomp/emit*.py` | Capstone-based x86-to-C lifter: lazy flags, x87, SSE/SSE2 and string operations |
| `recomp/gen_dispatch.py`, `gen_imports.py`, `gen_modules.py`, `gen_nls.py` | Shared dispatch, import stubs, guest modules and code-page data |
| `recomp/runtime/` | Guest memory, PE loading, threads, Win32, COM, D3D9-to-GLES3 and DirectSound on OpenSL ES |
| `recomp/build_recomp.ps1`, `recomp/run_on_device.ps1` | ARM64 build with NDK r28c and device harness |
| `recompapp/` | Android app shell (`org.battlerealms.recomp`) |
| `tools/prepare_recomp_scripts.py`, `tools/prepare_recomp_artwork.py` | Local campaign lifting and optional launcher/loading artwork |
| `tools/verify_recomp_apk.py` | Bundled asset, guest DLL and ABI audit |
| `tests/test_recomp_*.py` | Recompiler regression tests |

See [touch controls](docs/TOUCH_UX.md) and [guest input bindings](docs/RECOMP_INPUT.md).

## Requirements

- Your own copy of Battle Realms: Zen Edition
- IDA Pro with idalib (`import idapro`)
- Python 3 with `pefile` and `capstone` (Pillow for optional artwork)
- Android NDK r28c
