"""Rebase and lift the original campaign script DLLs for the Android build."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
from pathlib import Path
import re
import subprocess
import sys

import pefile

ROOT = Path(__file__).resolve().parents[1]
MODULES = ROOT / "build" / "recomp" / "modules"
SCRIPT_BASE = 0x52000000
SCRIPT_LIMIT = 0x58000000  # VirtualAlloc's reservation region starts here.


def prepare(source: Path, base: int, export_only: bool) -> None:
    work = MODULES / source.stem.lower()
    work.mkdir(parents=True, exist_ok=True)
    checksum = hashlib.sha256(source.read_bytes()).hexdigest()[:16]
    image = work / f"{base:08x}-{checksum}.dll"
    database = image.with_suffix(".dll.i64")
    export = work / "image.json"
    stamp = work / "exported-image.txt"

    with (work / "prepare.log").open("w", encoding="utf-8") as log:
        def run(tool: str, *args: object) -> None:
            command = [sys.executable, "-I", str(ROOT / tool), *map(str, args)]
            subprocess.run(command, cwd=ROOT, stdout=log, stderr=subprocess.STDOUT,
                           check=True)

        try:
            if not image.is_file():
                run("tools/rebase_pe.py", source, image, hex(base))
            if not database.is_file():
                run("tools/ida_make_db.py", image)
            exporter = ROOT / "tools" / "recomp_export.py"
            if (not export.is_file() or not stamp.is_file() or
                    stamp.read_text(encoding="utf-8") != image.name or
                    export.stat().st_mtime < max(database.stat().st_mtime,
                                                 exporter.stat().st_mtime)):
                run("tools/recomp_export.py", database, export, "--pe", image)
                stamp.write_text(image.name, encoding="utf-8")
            if not export_only:
                entries = work / "entrypoints.json"
                run("recomp/gen_entrypoints.py", export, image, entries)
                run("recomp/recompile.py", export, image, "--entries", entries,
                    "--out", work / "src", "--prefix",
                    "script_" + re.sub(r"[^a-z0-9_]", "_", source.stem.lower()),
                    "--report", work / "coverage.json")
        except subprocess.CalledProcessError as exc:
            raise RuntimeError(f"{source.name}: see {work / 'prepare.log'}") from exc
    print(f"{source.name}: {'exported' if export_only else 'lifted'} at {base:#010x}",
          flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game-dir", type=Path, default=ROOT.parent)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--export-only", action="store_true",
                        help="prepare the IDA exports without lifting to C")
    args = parser.parse_args()
    scripts = sorted((args.game_dir.resolve() / "Scripts").glob("*.dll"),
                     key=lambda path: path.name.casefold())
    if not scripts or args.jobs < 1:
        parser.error("a Scripts folder containing DLLs and at least one job are required")

    work = []
    base = SCRIPT_BASE
    for script in scripts:
        pe = pefile.PE(str(script), fast_load=True)
        work.append((script, base))
        base += (pe.OPTIONAL_HEADER.SizeOfImage + 0xFFFF) & ~0xFFFF
        pe.close()
    if base > SCRIPT_LIMIT:
        parser.error("script images exceed the guest module address range")

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        tasks = [pool.submit(prepare, script, base, args.export_only)
                 for script, base in work]
        for task in tasks:
            task.result()

    if not args.export_only:
        manifest = MODULES / "scripts.modules"
        lines = [f"{source.name.lower()}={source}" for source in scripts]
        pending = manifest.with_suffix(".pending")
        pending.write_text("\n".join(lines) + "\n", encoding="utf-8")
        pending.replace(manifest)
        print(f"{len(scripts)} guest campaign modules: {manifest}")


if __name__ == "__main__":
    main()
