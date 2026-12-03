"""Turn stereo photos into the small left/right images the 3DS shows.

Reads MPO (3DS camera, Fujifilm W1/W3 and other 3D cameras), Apple spatial photos
(stereo-pair HEIC from iPhone 15 Pro and later, and Vision Pro), and side-by-side
JPEG/PNG/WebP (parallel or cross-eyed, full or half width).
"""

from __future__ import annotations

import math
from dataclasses import dataclass
from pathlib import Path

from PIL import Image, ImageChops, ImageOps, ImageStat

try:
    import pillow_heif
except ImportError:  # HEIC support is optional
    pillow_heif = None

# One eye of the 3DS top screen.
EYE_W, EYE_H = 400, 240
# Bottom-screen grid thumbnail.
THUMB_W, THUMB_H = 164, 123
# Bump when the converted files change, so cached copies are rebuilt.
FORMAT_VERSION = 4

STEREO_EXTS = {".mpo", ".jpg", ".jpeg", ".png", ".webp", ".heic", ".heif"}

# Filename hints for side-by-side files, matched against the lower-case stem.
_CROSS_HINTS = ("_cross", "-cross", ".cross", "_rl", "-rl", "_crossview")
_HALF_HINTS = ("_hsbs", "-hsbs", ".hsbs", "_halfsbs", "_half-sbs")
_SBS_HINTS = ("_sbs", "-sbs", ".sbs", "_lr", "-lr", "_3d", "-3d", "_stereo") + _CROSS_HINTS + _HALF_HINTS


@dataclass
class Pair:
    left: Image.Image
    right: Image.Image
    kind: str  # "mpo", "spatial", "sbs"


class NotStereo(Exception):
    """The file is a valid image but not a stereo pair."""


def load_pair(path: Path) -> Pair:
    """Return the two eyes of a stereo photo, or raise NotStereo."""
    ext = path.suffix.lower()
    if ext in (".heic", ".heif"):
        return _load_heic(path)
    with Image.open(path) as im:
        if im.format == "MPO" and getattr(im, "n_frames", 1) >= 2 and _is_disparity_mpo(im):
            im.seek(0)
            left, parallax = _rgb(im), _parallax(im)
            im.seek(1)
            right = _rgb(im)
            parallax = parallax or _parallax(im)
            return Pair(*_align(left, right, parallax), "mpo")
        im.seek(0)
        return _split_sbs(_rgb(im), path.stem.lower())


def _rgb(im: Image.Image) -> Image.Image:
    return ImageOps.exif_transpose(im.convert("RGB") if im.mode != "RGB" else im.copy())


def _is_disparity_mpo(im: Image.Image) -> bool:
    # Phones often save an MPO whose second image is just a preview; only a
    # "Multi-Frame Image: (Disparity)" pair is a stereo photo. 3D cameras that leave
    # the type unset are given the benefit of the doubt.
    entries = getattr(im, "mpinfo", {}).get(0xB002) or []
    types = [e.get("Attribute", {}).get("MPType") for e in entries]
    if any(t == "Multi-Frame Image: (Disparity)" for t in types):
        return True
    return not any(t and "Thumbnail" in t for t in types)


def _parallax(im: Image.Image) -> float:
    """The camera's own alignment of the two eyes, as a fraction of the width.

    The two lenses never point exactly the same way, so the raw frames sit apart (about
    a seventh of the width on a 3DS). The camera records how far to slide them: the 3DS
    in pixels of a 320-wide image, Fujifilm as a percentage of the width. Negative means
    the right frame's content sits too far right. 0 if unknown.
    """
    try:
        exif = im.getexif()
        maker = str(exif.get(0x010F, "")).upper()
        note = exif.get_ifd(0x927C)
        if maker.startswith("NINTENDO"):
            value = float(note[0x1101]["Parallax"]) / 320
        elif maker.startswith("FUJIFILM"):
            value = float(note[0xB211]) / 100
        else:
            return 0.0
    except Exception:  # damaged or missing camera data must never lose the photo
        return 0.0
    return value if math.isfinite(value) and abs(value) < 0.3 else 0.0


def _align(left: Image.Image, right: Image.Image, parallax: float) -> tuple[Image.Image, Image.Image]:
    """Slide the eyes together, keeping only the part of the scene both of them show."""
    cut = round(abs(parallax) * left.width)
    if not cut or left.size != right.size:
        return left, right
    w, h = left.size
    first, second = (0, 0, w - cut, h), (cut, 0, w, h)
    if parallax < 0:
        return left.crop(first), right.crop(second)
    return left.crop(second), right.crop(first)


def _load_heic(path: Path) -> Pair:
    if pillow_heif is None:
        raise NotStereo("pillow-heif is not installed")
    heif = pillow_heif.open_heif(path, convert_hdr_to_8bit=True)
    for img in heif:
        for group in img.info.get("entity_groups") or []:
            # In a 'ster' group the first image is the left eye, the second the right.
            if group.get("type") == "ster" and len(group.get("images", [])) >= 2:
                li, ri = group["images"][:2]
                left = heif[li].to_pillow().convert("RGB")
                right = heif[ri].to_pillow().convert("RGB")
                return Pair(left, right, "spatial")
        break
    raise NotStereo("HEIC without a stereo pair")


def _split_sbs(im: Image.Image, stem: str) -> Pair:
    hinted = any(h in stem for h in _SBS_HINTS)
    w, h = im.size
    if not hinted and not (w >= 1.8 * h and _halves_match(im)):
        raise NotStereo("not side by side")
    half = w // 2
    a = im.crop((0, 0, half, h))
    b = im.crop((half, 0, half * 2, h))
    if any(x in stem for x in _HALF_HINTS):
        a = a.resize((half * 2, h), Image.Resampling.LANCZOS)
        b = b.resize((half * 2, h), Image.Resampling.LANCZOS)
    if any(x in stem for x in _CROSS_HINTS):
        a, b = b, a
    return Pair(a, b, "sbs")


def _halves_match(im: Image.Image) -> bool:
    """True if the left and right halves look like two views of one scene."""
    w, h = im.size
    size = (48, 48)
    a = im.crop((0, 0, w // 2, h)).convert("L").resize(size, Image.Resampling.BILINEAR)
    b = im.crop((w // 2, 0, w // 2 * 2, h)).convert("L").resize(size, Image.Resampling.BILINEAR)
    diff = ImageStat.Stat(ImageChops.difference(a, b)).mean[0]
    spread = (ImageStat.Stat(a).stddev[0] + ImageStat.Stat(b).stddev[0]) / 2
    # Flat images can't be judged; textured halves of one scene differ far less
    # than their own contrast.
    return spread > 8 and diff < 0.35 * spread


def fit_eye(im: Image.Image) -> Image.Image:
    """Scale an eye to fit inside the 400x240 top screen, keeping its shape."""
    im = im.copy()
    im.thumbnail((EYE_W, EYE_H), Image.Resampling.LANCZOS)
    return im


def make_thumb(im: Image.Image) -> Image.Image:
    return ImageOps.fit(im, (THUMB_W, THUMB_H), Image.Resampling.LANCZOS)


def render(path: Path, out_dir: Path) -> dict:
    """Write left.jpg, right.jpg and thumb.jpg for one photo; return its metadata."""
    pair = load_pair(path)
    left, right = fit_eye(pair.left), fit_eye(pair.right)
    if right.size != left.size:
        right = right.resize(left.size, Image.Resampling.LANCZOS)
    out_dir.mkdir(parents=True, exist_ok=True)
    # Baseline JPEG (not progressive) decodes fastest on the 3DS.
    left.save(out_dir / "left.jpg", quality=88, optimize=True)
    right.save(out_dir / "right.jpg", quality=88, optimize=True)
    make_thumb(pair.left).save(out_dir / "thumb.jpg", quality=85, optimize=True)
    return {"kind": pair.kind, "w": left.width, "h": left.height}
