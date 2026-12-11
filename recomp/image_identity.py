"""Provenance checks for intermediate static-recompilation artifacts."""
from hashlib import sha256
from pathlib import Path

LEGACY_GAME_SHA256 = "05a1572b7befa6854875171f4e2a777eb9ce8188ade2249bf809c2b1578e51e3"


def file_sha256(path: Path) -> str:
    with path.open("rb") as source:
        digest = sha256()
        while block := source.read(1024 * 1024):
            digest.update(block)
        return digest.hexdigest()


def require_identity(record: dict, key: str, expected: str, label: str) -> None:
    if record.get(key) != expected:
        raise ValueError(
            f"{label}: missing or mismatched {key}; regenerate the analysis "
            "and lift from the exact input binary"
        )
