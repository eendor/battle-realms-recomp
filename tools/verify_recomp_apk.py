"""Audit a locally built full APK without unpacking the game or its settings."""
from __future__ import annotations

import argparse
from configparser import ConfigParser, Error as ConfigError
from pathlib import Path, PurePosixPath
import struct
import zipfile
import zlib

from game_assets import GAME_DATA_DIRS
from stage_recomp_assets import GUEST_EXE, STEAM_DLL, STEAM_SETTINGS

ASSET_ROOT = "assets/game/"
RUNTIME_ROOT = "assets/runtime/"
ARM64_LIB = "lib/arm64-v8a/librecompjni.so"



def verify_native_libraries(archive: zipfile.ZipFile) -> None:
    libraries = {name for name in archive.namelist() if name.startswith("lib/") and name.endswith(".so")}
    expected = {ARM64_LIB}
    # Older launchers used only the system EGL/GLES libraries.
    if b"nativeConfigureGraphics" in archive.read("classes.dex"):
        expected.update("lib/arm64-v8a/" + name for name in (
            "libEGL_angle.so", "libGLESv2_angle.so", "libEGL_mesa.so",
            "libgallium_dri.so", "libbrglue.so",
        ))
    if libraries != expected:
        raise ValueError(f"unexpected or missing APK native libraries: {sorted(libraries ^ expected)}")
    for name in libraries:
        with archive.open(name) as stream:
            elf = stream.read(64)
        if len(elf) != 64 or elf[:6] != b"\x7fELF\x02\x01" or struct.unpack_from("<H", elf, 18)[0] != 183:
            raise ValueError(f"{name} is not an ARM64 ELF")


def crc32(path: Path) -> int:
    crc = 0
    with path.open("rb") as stream:
        while data := stream.read(1024 * 1024):
            crc = zlib.crc32(data, crc)
    return crc


def verify(apk: Path, game: Path, scripts: int) -> tuple[int, int]:
    with zipfile.ZipFile(apk) as archive:
        entries = archive.namelist()
        if len(set(entries)) != len(entries):
            raise ValueError("duplicate APK entries")
        assets = {
            name.removeprefix(ASSET_ROOT): archive.getinfo(name)
            for name in entries if name.startswith(ASSET_ROOT) and not name.endswith("/")
        }
        if any(PurePosixPath(name).name.casefold() == "configs.user.ini" for name in entries):
            raise ValueError("the APK contains private Steam user settings")
        if any(any(part in {"", ".", ".."} for part in name.split("/")) or "\\" in name
               for name in assets):
            raise ValueError("unsafe bundled asset path")
        roots = {name.split("/", 1)[0] for name in assets}
        if not (set(GAME_DATA_DIRS) | {STEAM_SETTINGS}) <= roots:
            raise ValueError("the full bundle is missing a game data directory")
        bundled_scripts = {
            name for name in assets if name.startswith("Scripts/") and name.casefold().endswith(".dll")
        }
        if len(bundled_scripts) != scripts:
            raise ValueError(f"expected {scripts} campaign DLLs, found {len(bundled_scripts)}")
        for name in (GUEST_EXE, STEAM_DLL, *sorted(bundled_scripts)):
            original = game.joinpath(*PurePosixPath(name).parts)
            entry = assets.get(name)
            if not entry or entry.file_size != original.stat().st_size or entry.CRC != crc32(original):
                raise ValueError(f"{name} does not match the selected installation")

        overlay = ConfigParser()
        overlay.read_string(archive.read(f"{ASSET_ROOT}{STEAM_SETTINGS}/configs.overlay.ini")
                            .decode("utf-8-sig"))
        if overlay.getint("overlay::general", "enable_experimental_overlay") != 0:
            raise ValueError("the bundled overlay is enabled")
        if f"{STEAM_SETTINGS}/configs.main.ini" not in assets:
            raise ValueError("the bundled Steam main settings are missing")

        verify_native_libraries(archive)

        return len(assets), sum(entry.file_size for entry in assets.values())


def verify_launcher(apk: Path, game: Path) -> tuple[int, int]:
    with zipfile.ZipFile(apk) as archive:
        entries = archive.namelist()
        if len(set(entries)) != len(entries):
            raise ValueError("duplicate APK entries")
        if any(name.startswith(ASSET_ROOT) for name in entries):
            raise ValueError("launcher APK must not contain assets/game/")
        if any(PurePosixPath(name).name.casefold() == "configs.user.ini" for name in entries):
            raise ValueError("the APK contains private Steam user settings")
        forbidden_ext = (".exe", ".xlsx", ".h2o")
        for name in entries:
            if name.startswith("assets/") and name.lower().endswith(forbidden_ext):
                raise ValueError(f"launcher APK contains copyrighted game asset: {name}")
        assets = {
            name.removeprefix(RUNTIME_ROOT): archive.getinfo(name)
            for name in entries if name.startswith(RUNTIME_ROOT) and not name.endswith("/")
        }
        original = game / STEAM_DLL
        entry = assets.get(STEAM_DLL)
        if not entry or entry.file_size != original.stat().st_size or entry.CRC != crc32(original):
            raise ValueError(f"{STEAM_DLL} does not match the selected Goldberg build")
        overlay = ConfigParser()
        overlay.read_string(archive.read(f"{RUNTIME_ROOT}{STEAM_SETTINGS}/configs.overlay.ini")
                            .decode("utf-8-sig"))
        if overlay.getint("overlay::general", "enable_experimental_overlay") != 0:
            raise ValueError("the bundled overlay is enabled")
        if f"{STEAM_SETTINGS}/configs.main.ini" not in assets:
            raise ValueError("the bundled Steam main settings are missing")
        verify_native_libraries(archive)
        return len(assets), sum(e.file_size for e in assets.values())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apk", type=Path)
    parser.add_argument("--game-dir", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--scripts", type=int, default=67)
    parser.add_argument("--launcher", action="store_true",
                        help="verify a clean launcher APK (zero game files)")
    args = parser.parse_args()
    try:
        if args.launcher:
            count, size = verify_launcher(args.apk, args.game_dir)
        else:
            count, size = verify(args.apk, args.game_dir, args.scripts)
    except (OSError, ValueError, KeyError, ConfigError, zipfile.BadZipFile) as exc:
        parser.exit(1, f"APK audit failed: {exc}\n")
    if args.launcher:
        print(f"Clean launcher APK: {count} runtime files ({size:,} bytes), ZERO game assets")
        print("ARM64 native code; matching Goldberg; overlay off; no configs.user.ini")
    else:
        print(f"{count} game files ({size:,} bytes), {args.scripts} campaign DLLs and matching Goldberg")
        print("ARM64 native code; overlay off; no configs.user.ini")


if __name__ == "__main__":
    main()
