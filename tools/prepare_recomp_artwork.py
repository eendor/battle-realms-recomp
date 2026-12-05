"""Generate local launcher and loading-screen resources from supplied artwork (Pillow)."""
import argparse
from pathlib import Path

from PIL import Image, ImageOps


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--output-dir", type=Path, default=(
        Path(__file__).resolve().parents[1] / "build" / "recomp" / "artwork" / "res"))
    args = parser.parse_args()

    with Image.open(args.image) as source:
        image = ImageOps.exif_transpose(source).convert("RGB")
    # The supplied wordmark is on black. Trim the empty border without
    # converting the design to a square or adding a second background.
    bounds = image.convert("L").point(lambda p: 255 if p > 16 else 0).getbbox()
    if not bounds:
        parser.error("no visible artwork")
    logo = ImageOps.expand(image.crop(bounds), border=10, fill="black")

    def resource(folder, name):
        target = args.output_dir / folder / name
        target.parent.mkdir(parents=True, exist_ok=True)
        return target

    logo.save(resource("drawable-nodpi", "br_logo.png"))
    for size, box, folder, name in (
        (192, 150, "mipmap-xxxhdpi", "br_launcher.png"),
        (432, 248, "drawable-nodpi", "br_launcher_foreground.png"),
    ):
        scaled = ImageOps.contain(logo, (box, box), Image.Resampling.LANCZOS)
        icon = Image.new("RGB", (size, size))
        icon.paste(scaled, ((size - scaled.width) // 2, (size - scaled.height) // 2))
        icon.save(resource(folder, name))

    resource("mipmap-anydpi-v26", "br_launcher.xml").write_text(
        '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
        '    <background android:drawable="@android:color/black"/>\n'
        '    <foreground android:drawable="@drawable/br_launcher_foreground"/>\n'
        '</adaptive-icon>\n',
        encoding="utf-8",
    )


if __name__ == "__main__":
    main()
