"""Stage the files the recompiled APK bundles.

The guest executable is small and essential, so it is always bundled. The data
folders are large, so bundling them is opt-in:

    Terrain 210 MiB   Textures  17 MiB   Interface  76 MiB   Effects  34 MiB
    Levels   60 MiB   Models   519 MiB   Scripts    33 MiB   Sound  1550 MiB

Usage:
    python tools/stage_recomp_assets.py                 # executable only
    python tools/stage_recomp_assets.py --data          # plus all game data
    python tools/stage_recomp_assets.py --data Levels Models
"""
from __future__ import annotations

import argparse
import shutil
import tempfile
from pathlib import Path

from game_assets import GAME_DATA_DIRS, game_files

PORT = Path(__file__).resolve().parents[1]
GAME = PORT.parent
ASSETS = PORT / "build" / "recomp" / "assets"

GUEST_EXE = "Battle_Realms_F.exe"
STEAM_DLL = "steam_api.dll"
STEAM_SETTINGS = "steam_settings"
WORKBOOK = "Battle Realms.xlsx"

def human(size: int) -> str:
    for unit in ("B", "KiB", "MiB", "GiB"):
        if size < 1024 or unit == "GiB":
            return f"{size:.0f} {unit}" if unit == "B" else f"{size:,.1f} {unit}"
        size /= 1024.0
    return f"{size} B"


def copy_if_changed(source: Path, target: Path, pending: Path) -> int:
    """Publish a complete file before exposing it to the APK packager."""
    src = source.stat()
    if target.is_file():
        dst = target.stat()
        if (src.st_size, src.st_mtime_ns) == (dst.st_size, dst.st_mtime_ns):
            return 0
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, pending)
    pending.replace(target)
    return src.st_size


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--game-dir", type=Path, default=GAME,
                        help="the Battle Realms installation (default: the parent folder)")
    parser.add_argument("--data", nargs="*", metavar="FOLDER",
                        help="also bundle game data: no names means every folder")
    parser.add_argument("--runtime-only", action="store_true",
                        help="stage only open-source Goldberg steam_api.dll + steam_settings (no game files)")
    parser.add_argument("--output-dir", type=Path, default=ASSETS,
                        help="managed staging directory (default: build/recomp/assets)")
    args = parser.parse_args()

    game = args.game_dir.resolve()
    output = args.output_dir.resolve()
    if output == game or game.is_relative_to(output) or any(
            output.is_relative_to(game / name) for name in (*GAME_DATA_DIRS, STEAM_SETTINGS)):
        parser.error("the staging directory must be separate from the source files")
    if args.runtime_only:
        sources = [game / STEAM_DLL, game / STEAM_SETTINGS / "configs.main.ini"]
        sources.extend(p for p in (game / STEAM_SETTINGS).rglob("*")
                       if p.is_file()
                       and "achievement_images" not in p.parts
                       and p.name.casefold() not in {"configs.user.ini", "configs.main.ini"})
    else:
        sources = [game / GUEST_EXE, game / STEAM_DLL, game / STEAM_SETTINGS / "configs.main.ini"]
        sources.extend(p for p in (game / STEAM_SETTINGS).rglob("*")
                       if p.is_file() and p.name.casefold() not in {"configs.user.ini", "configs.main.ini"})
        if args.data == []:
            sources.extend(game_files(game))
            for folder in GAME_DATA_DIRS:
                if not any(p.is_relative_to(game / folder) for p in sources):
                    parser.error(f"full bundle missing data from {game / folder}")
        else:
            sources.append(game / WORKBOOK)
            if (game / "Battle_Realms.ini").is_file():
                sources.append(game / "Battle_Realms.ini")
            for folder in dict.fromkeys(args.data or ()):
                if folder not in GAME_DATA_DIRS or not (game / folder).is_dir():
                    parser.error(f"unknown or missing data folder: {folder}")
                sources.extend(p for p in (game / folder).rglob("*") if p.is_file())
    for source in sources:
        if not source.is_file() or not source.resolve().is_relative_to(game):
            parser.error(f"missing or external game file: {source}")

    expected = {p.relative_to(game) for p in sources}
    extra_caches = []
    if not args.runtime_only:
        cache_dir = PORT / "build" / "recomp" / "cache"
        for cache_name in ("workbook.cache", "scriptcmd.cache"):
            cache_path = cache_dir / cache_name
            if cache_path.is_file():
                extra_caches.append((cache_path, Path(cache_name)))
                expected.add(Path(cache_name))
    output.mkdir(parents=True, exist_ok=True)
    # Each invocation owns its pending file, outside the packaged tree.
    with tempfile.TemporaryDirectory(dir=output.parent.parent) as temp:
        pending = Path(temp) / "asset"
        written = sum(copy_if_changed(game / p.relative_to(game), output / p.relative_to(game), pending)
                      for p in sorted(sources))
        written += sum(copy_if_changed(src, output / rel, pending)
                       for src, rel in extra_caches)
    # Reconcile only the staging directory's known game files. In particular
    # a removed campaign DLL must not survive in the next full APK.
    managed = {*GAME_DATA_DIRS, GUEST_EXE, STEAM_DLL, STEAM_SETTINGS, WORKBOOK,
               "Battle_Realms.ini", "workbook.cache", "scriptcmd.cache"}
    for path in output.rglob("*"):
        rel = path.relative_to(output)
        if rel.parts[0] in managed and rel not in expected and path.is_file():
            path.unlink()
    total = sum(p.stat().st_size for p in sources) + sum(src.stat().st_size for src, _ in extra_caches)
    print(f"Staged {len(expected)} files ({human(total)}; {human(written)} copied) in {output}")


if __name__ == "__main__":
    main()
