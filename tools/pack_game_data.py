"""Pack Battle Realms: Zen Edition game data into a single ZIP for the Launcher APK.

Packages the game executable, workbook, all 8 game data folders (including the
67 campaign script DLLs), and any pre-built fast-boot workbook caches into one
ZIP archive ready to upload to file hosts (e.g. Pixeldrain, Patrins, Google Drive).

Excludes open-source Goldberg steam_api.dll / steam_settings (already bundled
inside the ~89 MB Launcher APK) and private configs.user.ini.

Usage:
    python tools/pack_game_data.py
    python tools/pack_game_data.py --output build/recomp/release/BattleRealmsData.zip
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import zipfile

from game_assets import GAME_DATA_DIRS, game_files

PORT = Path(__file__).resolve().parents[1]
GAME = PORT.parent
DEFAULT_OUTPUT = PORT / "build" / "recomp" / "release" / "BattleRealmsData.zip"

GUEST_EXE = "Battle_Realms_F.exe"
WORKBOOK = "Battle Realms.xlsx"
INI_FILE = "Battle_Realms.ini"


def human(size: int) -> str:
    value = float(size)
    for unit in ("B", "KiB", "MiB", "GiB"):
        if value < 1024.0 or unit == "GiB":
            return f"{value:.0f} {unit}" if unit == "B" else f"{value:,.2f} {unit}"
        value /= 1024.0
    return f"{size} B"


def main() -> None:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument(
        "--game-dir", type=Path, default=GAME,
        help="Path to Battle Realms: Zen Edition installation (default: parent folder)",
    )
    parser.add_argument(
        "--output", type=Path, default=DEFAULT_OUTPUT,
        help=f"Output ZIP path (default: {DEFAULT_OUTPUT})",
    )
    parser.add_argument(
        "--compress-level", type=int, default=3,
        help="Deflate compression level 0-9 (default: 3 — fast with strong compression)",
    )
    args = parser.parse_args()

    game = args.game_dir.resolve()
    output = args.output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)

    entries: list[tuple[Path, str]] = []
    seen: set[str] = set()

    def add_entry(src: Path, arcname: str) -> None:
        key = arcname.casefold()
        if key not in seen:
            seen.add(key)
            entries.append((src, arcname))

    for required in (GUEST_EXE, WORKBOOK):
        p = game / required
        if not p.is_file():
            parser.error(f"missing required file: {p}")
        add_entry(p, required)

    ini = game / INI_FILE
    if ini.is_file():
        add_entry(ini, INI_FILE)

    data_files = sorted(game_files(game))
    for folder in GAME_DATA_DIRS:
        if not any(p.is_relative_to(game / folder) for p in data_files):
            parser.error(f"missing data directory: {game / folder}")
    for p in data_files:
        add_entry(p, p.relative_to(game).as_posix())

    cache_dir = PORT / "build" / "recomp" / "cache"
    for cache_name in ("workbook.cache", "scriptcmd.cache"):
        cp = cache_dir / cache_name
        if cp.is_file():
            add_entry(cp, cache_name)

    total_raw = sum(src.stat().st_size for src, _ in entries)
    print(f"Packing {len(entries)} files ({human(total_raw)}) into {output} ...")

    tmp = output.with_suffix(output.suffix + ".tmp")
    if tmp.exists():
        tmp.unlink()

    try:
        with zipfile.ZipFile(
            tmp, "w", compression=zipfile.ZIP_DEFLATED,
            compresslevel=args.compress_level, allowZip64=True,
        ) as zf:
            for idx, (src, arcname) in enumerate(entries, 1):
                zf.write(src, arcname)
                if idx % 20 == 0 or idx == len(entries):
                    print(f"  [{idx}/{len(entries)}] {arcname}")
        tmp.replace(output)
    finally:
        if tmp.exists():
            tmp.unlink()

    zip_size = output.stat().st_size
    sha = hashlib.sha256()
    with output.open("rb") as f:
        while chunk := f.read(1024 * 1024):
            sha.update(chunk)

    print()
    print(f"Done: {output}")
    print(f"Files: {len(entries)} | Raw: {human(total_raw)} | ZIP: {human(zip_size)}")
    print(f"SHA-256: {sha.hexdigest()}")


if __name__ == "__main__":
    main()
