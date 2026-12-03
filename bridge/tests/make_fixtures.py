"""Generate synthetic stereo test photos in every input format the bridge reads.

Each pair shows the same scene from two eyes: a background behind the screen, a ring
at screen depth and a block in front of it. A small tag in the top-left corner says
which eye the image is for ("L" or "R"), so a viewer that swaps the eyes is easy to spot.

    python tests/make_fixtures.py OUT_DIR

Writes scene.mpo, scene_sbs.jpg, scene_cross.jpg (right eye on the left),
scene_hsbs.jpg (half-width side by side), scene_flat.jpg (an ordinary photo, skipped
by default), panorama.jpg (wide but not stereo) and scene_left.png/scene_right.png
(used by make_spatial.swift to build an Apple spatial HEIC).
"""

import sys
from pathlib import Path

from PIL import Image, ImageDraw

W, H = 1200, 900


def render(eye: str) -> Image.Image:
    # Horizontal shift per depth layer. Positive disparity = in front of the screen.
    sign = -1 if eye == "L" else 1
    def shift(disparity: int) -> int:
        return sign * disparity // 2

    im = Image.new("RGB", (W, H), (30, 40, 60))
    d = ImageDraw.Draw(im)
    # Background grid, behind the screen.
    bg = shift(-24)
    for x in range(-100, W + 100, 60):
        d.line([(x - bg, 0), (x - bg, H)], fill=(70, 90, 120), width=3)
    for y in range(0, H, 60):
        d.line([(0, y), (W, y)], fill=(70, 90, 120), width=3)
    # Ring at screen depth.
    d.ellipse([350, 250, 850, 750], outline=(240, 200, 60), width=28)
    # Block in front of the screen.
    fg = shift(40)
    d.rectangle([520 - fg, 380, 680 - fg, 520], fill=(220, 70, 70))
    # Eye tag.
    d.rectangle([20, 20, 140, 120], fill=(255, 255, 255))
    d.text((60, 45), eye, fill=(0, 0, 0), font_size=60)
    return im


def main(out: Path) -> None:
    out.mkdir(parents=True, exist_ok=True)
    left, right = render("L"), render("R")
    left.save(out / "scene.mpo", format="MPO", save_all=True, append_images=[right])
    sbs = Image.new("RGB", (W * 2, H))
    sbs.paste(left, (0, 0)); sbs.paste(right, (W, 0))
    sbs.save(out / "scene_sbs.jpg", quality=90)
    cross = Image.new("RGB", (W * 2, H))
    cross.paste(right, (0, 0)); cross.paste(left, (W, 0))
    cross.save(out / "scene_cross.jpg", quality=90)
    half = Image.new("RGB", (W, H))
    half.paste(left.resize((W // 2, H)), (0, 0)); half.paste(right.resize((W // 2, H)), (W // 2, 0))
    half.save(out / "scene_hsbs.jpg", quality=90)
    left.save(out / "scene_flat.jpg", quality=90)
    pano = Image.new("RGB", (W * 2, H))
    pd = ImageDraw.Draw(pano)
    for i in range(0, W * 2, 40):
        pd.rectangle([i, (i * 7) % H, i + 30, H], fill=((i * 3) % 255, 120, 255 - (i % 255)))
    pano.save(out / "panorama.jpg", quality=90)
    left.save(out / "scene_left.png"); right.save(out / "scene_right.png")


if __name__ == "__main__":
    main(Path(sys.argv[1]))
