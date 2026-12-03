"""Build the 3DS app's fonts and small images into app/romfs.

    bridge/.venv/bin/python tools/make_assets.py

Fonts are converted with devkitPro's mkbcfnt (from $DEVKITPRO if set, otherwise the
devkitarm Docker image), one file per size so text is drawn at 1:1 and stays sharp.
mkbcfnt takes sizes in points at 96 dpi, so a size in pixels is passed as px * 0.75.
Images are raw RGBA with a 4-byte header (width and height as little-endian 16-bit
numbers).
"""

import os
import struct
import subprocess
from pathlib import Path

from PIL import Image, ImageDraw

APP = Path(__file__).resolve().parent.parent / "app"
ROMFS = APP / "romfs"
FONTS = APP / "assets" / "fonts"

# name: (weight, size in pixels)
FONT_SIZES = {
    "small": ("Medium", 10),
    "body": ("Medium", 11),
    "label": ("SemiBold", 10),
    "title": ("SemiBold", 12),
    "name": ("SemiBold", 13),
    "hero": ("SemiBold", 22),
}

# Latin letters and the punctuation photo names tend to use.
CODEPOINTS = (list(range(0x20, 0x7F)) + list(range(0xA0, 0x180)) +
              [0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026])

ACCENT = (255, 196, 64)
CYAN = (90, 200, 230)
CORNER_R = 8


def write_rgba(im: Image.Image, path: Path) -> None:
    im = im.convert("RGBA")
    path.write_bytes(struct.pack("<HH", im.width, im.height) + im.tobytes())


def rings(size: int) -> Image.Image:
    s = 8
    big = Image.new("RGBA", (size * s, size * s), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    r, w, cy = size * s * 0.3, max(2, int(size * s * 0.07)), size * s / 2
    for cx, col in ((size * s * 0.36, ACCENT), (size * s * 0.64, CYAN)):
        d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=col + (255,), width=w)
    return big.resize((size, size), Image.Resampling.LANCZOS)


def corners(r: int) -> Image.Image:
    """Four corner masks in a 2r x 2r image: white where the rounded card is NOT."""
    s = 8
    big = Image.new("L", (2 * r * s, 2 * r * s), 255)
    ImageDraw.Draw(big).ellipse([0, 0, 2 * r * s - 1, 2 * r * s - 1], fill=0)
    alpha = big.resize((2 * r, 2 * r), Image.Resampling.LANCZOS)
    im = Image.new("RGBA", (2 * r, 2 * r), (255, 255, 255, 0))
    im.putalpha(alpha)
    return im


def main() -> None:
    (ROMFS / "fonts").mkdir(parents=True, exist_ok=True)
    allow = ROMFS / "fonts" / "codepoints.txt"
    allow.write_text(" ".join(str(c) for c in CODEPOINTS))
    dkp = os.environ.get("DEVKITPRO")
    for name, (weight, size) in FONT_SIZES.items():
        args = ["-s", f"{size * 0.75:g}", "-w", "{app}/romfs/fonts/codepoints.txt",
                "-o", f"{{app}}/romfs/fonts/{name}.bcfnt", f"{{app}}/assets/fonts/Montserrat-{weight}.ttf"]
        if dkp:
            cmd = [f"{dkp}/tools/bin/mkbcfnt"] + [a.format(app=APP) for a in args]
        else:
            cmd = (["docker", "run", "--rm", "-v", f"{APP}:/app", "devkitpro/devkitarm:latest",
                    "/opt/devkitpro/tools/bin/mkbcfnt"] + [a.format(app="/app") for a in args])
        subprocess.run(cmd, check=True, capture_output=True)
    allow.unlink()
    write_rgba(rings(56), ROMFS / "rings.rgba")
    write_rgba(corners(CORNER_R), ROMFS / "corners.rgba")
    for f in sorted(ROMFS.rglob("*")):
        if f.is_file():
            print(f.relative_to(APP), f.stat().st_size)


if __name__ == "__main__":
    main()
