"""The player's external game files shared by APK staging and adb delivery.

Keep this list in one place: a lean APK does not contain any of these files,
while both opt-in delivery paths should accept the same installation layout.
"""
from pathlib import Path


GAME_DATA_DIRS = (
    "Sound", "Terrain", "Textures", "Effects", "Levels", "Manuals",
    "Models", "Scripts", "Interface", "AIProfiles",
)
GAME_DATA_FILES = ("Battle Realms.xlsx", "Battle_Realms.ini")
GAME_DATA_ITEMS = GAME_DATA_DIRS + GAME_DATA_FILES
OPTIONAL_ITEMS = frozenset(("Manuals", "Scripts", "Battle_Realms.ini"))


def game_files(game_root: Path):
    """Yield all files under the expected installation items, or fail clearly."""
    game_root = game_root.resolve()
    for item in GAME_DATA_ITEMS:
        source = game_root / item
        if item in GAME_DATA_DIRS:
            if not source.is_dir():
                if item in OPTIONAL_ITEMS and not source.exists():
                    continue
                raise FileNotFoundError(f"Missing Battle Realms game directory: {source}")
            files = sorted(path for path in source.rglob("*") if path.is_file())
            if not files:
                if item in OPTIONAL_ITEMS:
                    continue
                raise FileNotFoundError(f"Empty Battle Realms game directory: {source}")
        else:
            if not source.is_file():
                if item in OPTIONAL_ITEMS and not source.exists():
                    continue
                raise FileNotFoundError(f"Missing Battle Realms game file: {source}")
            files = [source]
        for path in files:
            # Do not package a symlink that escapes the selected installation.
            if not path.resolve().is_relative_to(game_root):
                raise ValueError(f"Game asset leaves installation directory: {path}")
            yield path
