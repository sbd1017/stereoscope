#!/usr/bin/env python3
"""Build the browser demo: a static page that shows stereo photos without a 3DS.

    bridge/.venv/bin/python tools/build_demo.py PHOTO_DIR OUT_DIR

PHOTO_DIR holds the files named in demo/photos.json. Each is split into its two eyes by the
bridge's own converter (so the eyes line up exactly as on the 3DS), then saved at twice the
3DS's size for sharper browser screens. OUT_DIR gets index.html, the CSS/JS, the fonts and
photos/<n>/{left,right,thumb}.jpg. Serve it as plain static files.
"""

from __future__ import annotations

import html
import json
import shutil
import sys
from pathlib import Path

from PIL import Image, ImageOps

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "bridge"))
from stereoscope_bridge.convert import load_pair  # noqa: E402

EYE = (800, 480)      # twice the 3DS top screen (400x240 per eye)
THUMB = (328, 246)    # twice the app's 164x123 thumbnails


def main(photo_dir: Path, out: Path) -> None:
    meta = json.loads((ROOT / "demo" / "photos.json").read_text())
    if out.exists():
        shutil.rmtree(out)
    (out / "photos").mkdir(parents=True)
    (out / "fonts").mkdir()
    listing = []
    for n, item in enumerate(meta):
        pair = load_pair(photo_dir / item["file"])
        left, right = pair.left.copy(), pair.right.copy()
        left.thumbnail(EYE, Image.Resampling.LANCZOS)
        right = right.resize(left.size, Image.Resampling.LANCZOS)
        d = out / "photos" / str(n)
        d.mkdir()
        left.save(d / "left.jpg", quality=86, optimize=True, progressive=True)
        right.save(d / "right.jpg", quality=86, optimize=True, progressive=True)
        ImageOps.fit(pair.left, THUMB, Image.Resampling.LANCZOS).save(d / "thumb.jpg", quality=82, optimize=True)
        listing.append({k: item[k] for k in ("title", "by", "licence", "licence_url", "source")}
                       | {"dir": f"photos/{n}", "w": left.width, "h": left.height})
        print(f"{n:2d} {item['file']:26s} {left.width}x{left.height}")
    (out / "photos.js").write_text("window.STEREO_PHOTOS = " + json.dumps(listing, ensure_ascii=False, indent=1) + ";\n")
    for f in ("index.html", "demo.css", "demo.js"):
        shutil.copy(ROOT / "demo" / f, out / f)
    for weight in ("Medium", "SemiBold"):  # WOFF2 copies of the app's fonts
        shutil.copy(ROOT / "demo" / "fonts" / f"Montserrat-{weight}.woff2", out / "fonts")
    shutil.copy(ROOT / "app" / "assets" / "fonts" / "OFL.txt", out / "fonts")
    credits = "\n".join(
        f'<li><a href="{html.escape(p["source"])}" rel="noopener">{html.escape(p["title"])}</a>: '
        f'{html.escape(p["by"])}, <a href="{html.escape(p["licence_url"])}" rel="noopener">{html.escape(p["licence"])}</a></li>'
        for p in listing)
    page = (out / "index.html").read_text()
    (out / "index.html").write_text(page.replace("<!-- CREDITS -->", credits))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(Path(sys.argv[1]), Path(sys.argv[2]))
