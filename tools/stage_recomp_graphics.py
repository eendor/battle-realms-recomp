"""Stage the ARM64 EGL frontends at build time; the game never downloads native code."""

import argparse
import hashlib
import io
import os
from pathlib import Path
import tarfile
import tempfile
from urllib.request import urlopen

ANGLE = ("https://raw.githubusercontent.com/FCL-Team/FoldCraftLauncher/"
         "6f3e459f6ee78c43eb7e50282041923491203957/FCL/src/main/jniLibs/arm64-v8a/")
ZINK = ("https://github.com/LXK-98/zalith-voxy/releases/download/"
        "prebuilt-libs/kopper-zink-arm64-v8a.tar.gz")
INPUTS = (
    (ANGLE + "libEGL_angle.so", "a34c326b3702bf1d32e9081a6cb2b1e01514b85336f8c3f34bc9a73ee203de51"),
    (ANGLE + "libGLESv2_angle.so", "0e0d9347086282008752b9bca0f87a8bb912b22129b6374c1a14a8aaf6fad28c"),
    (ZINK, "039574196b7c2c6ffa2b8accbe540b11358c0f12c84155a30f0c2ebe4402a65f"),
)


def verified_input(cache, url, digest, offline):
    path = cache / digest
    if path.is_file():
        data = path.read_bytes()
        if hashlib.sha256(data).hexdigest() == digest:
            return data
    if offline:
        raise SystemExit(f"Missing verified graphics dependency: {path}. Run once without --offline.")
    with urlopen(url, timeout=90) as response:
        data = response.read(32 * 1024 * 1024)
    if hashlib.sha256(data).hexdigest() != digest:
        raise SystemExit(f"Graphics dependency checksum mismatch: {url}")
    # Parallel edition builds share this cache.
    with tempfile.NamedTemporaryFile(dir=cache, delete=False) as tmp:
        tmp.write(data)
        name = tmp.name
    os.replace(name, path)
    return data


def app_local_mesa(data, name):
    # These pinned ELF files have one occurrence of each required DT_NEEDED
    # name. Retarget those entries in-place without shifting segments or
    # changing another offset. brglue provides only the imports actually used.
    needs = [b"libcutils.so"]
    if name == "libEGL_mesa.so":
        needs.append(b"libhardware.so")
    for old in needs:
        old += b"\0"
        if data.count(old) != 1:
            raise ValueError(f"Unexpected dynamic string table in {name}")
        data = data.replace(old, b"libbrglue.so".ljust(len(old), b"\0"))
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cache", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--offline", action="store_true")
    args = parser.parse_args()
    target = args.output / "arm64-v8a"
    target.mkdir(parents=True, exist_ok=True)
    args.cache.mkdir(parents=True, exist_ok=True)
    for url, digest in INPUTS:
        data = verified_input(args.cache, url, digest, args.offline)
        if url == ZINK:
            with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as archive:
                for name in ("libEGL_mesa.so", "libgallium_dri.so"):
                    with archive.extractfile("./" + name) as member:
                        (target / name).write_bytes(app_local_mesa(member.read(), name))
        else:
            (target / url.rsplit("/", 1)[1]).write_bytes(data)


if __name__ == "__main__":
    main()
