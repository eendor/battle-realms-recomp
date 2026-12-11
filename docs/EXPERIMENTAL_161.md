# Zen Edition 1.61 experimental static recompilation

This branch is a source-only development branch, not an Android release.
The 1.60.1 production branch and game files remain separate.

## Current diagnostic gate

- Input: Steam 1.61, 3,950,080 bytes, PE32 x86.
- SHA-256: `fc13ee3debe93c87ce57c02f473cbf564562dde1be4991d7a347e566763350d7`.
- Fresh IDA export: 19,376 functions, 302 imported symbols.
- Lift: 908,354 of 908,457 instructions translated; 19,358 complete functions.
- Dispatch: 1,457 emitted mid-function wrappers; no missing stored code-pointer entries.
- Android NDK r28c: all 96 diagnostic translation units compiled with `-O0`.
- A standalone ARM64 fixture on a physical Android device checks the new Win32 imports,
  including the D3D11 unsupported-device response and x86 stdcall stack cleanup.

The diagnostic archive excludes guest DLLs and campaign modules. A successful
archive build does not establish complete linkage or successful guest startup.
There are 103 untranslated instructions, and one branch-boundary discrepancy
in entrypoint analysis. Reachability has not been established for all of them.

## Reproduce locally

From this branch's root, with IDA/idapro, pefile, Capstone and the Android NDK:

```powershell
New-Item -ItemType Directory -Force build/recomp/input
Copy-Item '<owned Steam installation>/Battle_Realms_F.exe' build/recomp/input/
$exe = 'build/recomp/input/Battle_Realms_F.exe'
python -I tools/ida_make_db.py $exe
python tools/recomp_export.py "$exe.i64" build/recomp/game.json --pe $exe
python recomp/gen_entrypoints.py build/recomp/game.json $exe build/recomp/entrypoints.json
python recomp/recompile.py build/recomp/game.json $exe --entries build/recomp/entrypoints.json --out build/recomp/src --report build/recomp/coverage.json
./recomp/build_recomp.ps1 -Ndk '<NDK r28c path>' -GameExe $exe -Modules @() -WithoutCampaign -Opt '-O0' -Lib build/recomp/librecomp-diagnostic.a
```

Keep all original binaries, analysis databases, generated C, and archives local
under ignored build directories. Regenerate exports and lifts when changing
executables; the pipeline now rejects stale SHA-256 identities.

## Graphics and runtime scope

The [official 1.61 announcement](https://steamcommunity.com/app/1025600/announcements/)
of November 20, 2026 describes D3D11 as the default renderer and D3D9 as
the supported fallback. The host returns DXGI_ERROR_UNSUPPORTED from
D3D11CreateDevice; it does not create a fictitious device. Actual renderer
selection and frames still need guest execution tests.

Legacy address-specific optimization hooks, workbook snapshots, touch
bindings, profiling reads and fixed cookie initialization are disabled for
the new executable. Revalidate new addresses and data layouts before enabling
those features. Other open work includes newly imported Windows APIs, legitimate
guest module integration, campaign lifts, application linkage, and boot and
gameplay validation. Do not use this diagnostic archive as a production APK.

## Android startup probe

The lean diagnostic APK now links and installs under the separate package
`org.battlerealms.recomp.experimental161`. Build it using the diagnostic
archive above and these additional Gradle properties:

```text
assembleDebug -Pdiagnostic161=true -PbundleGameData=false -PuiEdition=clean
-PgameDir=<owned Steam installation> -PrecompLib=../build/recomp/librecomp-diagnostic.a
-PrecompNdk=<NDK r28c path> -PrecompBuildDir=../build/recomp/apk161
```

On the physical ARM64 Android device, the original executable reached its
entry point at 0x006c3913. The first two observed missing imports
(GetPrivateProfileIntW and lstrcmpiW) are now implemented and tested. The
Unicode profile string API also passes its standalone ARM64 fixture.
The latest guest run exits with ExitProcess(0) before presenting a frame.
The reason for the early exit is not established. The lean probe does not
include full game data or integrated guest DLLs. Full game startup and
rendering remain unverified.
