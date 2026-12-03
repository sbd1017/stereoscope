"""The photo library: finds stereo photos in a folder and keeps converted copies."""

from __future__ import annotations

import hashlib
import json
import logging
import os
import threading
import time
from dataclasses import dataclass
from pathlib import Path

from .convert import FORMAT_VERSION, STEREO_EXTS, NotStereo, render

log = logging.getLogger(__name__)

RESCAN_SECONDS = 10
# While converting many new photos, how often to show the ones that are ready.
PUBLISH_SECONDS = 5


@dataclass
class Photo:
    id: str
    name: str
    kind: str
    w: int
    h: int
    mtime: float
    dir: Path


class Library:
    def __init__(self, photos: Path, cache: Path):
        self.photos = photos
        self.cache = cache
        self._lock = threading.Lock()
        self._items: list[Photo] = []
        self._by_id: dict[str, Photo] = {}
        self._published = 0.0

    def items(self) -> list[Photo]:
        return self._items

    def get(self, photo_id: str) -> Photo | None:
        return self._by_id.get(photo_id)

    def start(self) -> None:
        """Keep the library up to date from a background thread."""
        threading.Thread(target=self._watch, name="library", daemon=True).start()

    def _watch(self) -> None:
        while True:
            try:
                self.refresh()
            except Exception:  # keep serving what we have, and look again later
                log.exception("scan failed")
            time.sleep(RESCAN_SECONDS)

    def refresh(self) -> None:
        """Look for new and removed photos. Requests are never held up by this: photos
        already converted are listed first, and new ones as each is ready."""
        with self._lock:
            paths = []
            for root, dirs, files in os.walk(self.photos):
                dirs[:] = [d for d in dirs if not d.startswith(".")]
                for name in files:
                    path = Path(root) / name
                    if not name.startswith(".") and path.suffix.lower() in STEREO_EXTS:
                        paths.append(path)
            found: list[Photo] = []
            new: list[Path] = []
            for path in paths:
                photo, ready = self._photo_for(path, convert=False)
                if photo:
                    found.append(photo)
                elif not ready:
                    new.append(path)
            self._publish(found)
            for path in new:
                photo, _ = self._photo_for(path, convert=True)
                if photo:
                    found.append(photo)
                    if time.monotonic() - self._published > PUBLISH_SECONDS:
                        self._publish(found)
            if new:
                self._publish(found)

    def _publish(self, found: list[Photo]) -> None:
        # Newest first, like a camera roll.
        items = sorted(found, key=lambda p: (-p.mtime, p.name.lower()))
        if [p.id for p in items] != [p.id for p in self._items]:
            log.info("library: %d stereo photos in %s", len(items), self.photos)
        self._by_id = {p.id: p for p in items}
        self._items = items
        self._published = time.monotonic()

    def _photo_for(self, path: Path, convert: bool) -> tuple[Photo | None, bool]:
        """The photo, if it is one, and whether that is settled (False: not converted yet)."""
        try:
            st = path.stat()
        except OSError:
            return None, True
        rel = path.relative_to(self.photos).as_posix()
        key = f"{rel}\0{st.st_mtime_ns}\0{st.st_size}\0{FORMAT_VERSION}"
        pid = hashlib.sha1(key.encode()).hexdigest()[:12]
        out = self.cache / pid
        meta_file = out / "meta.json"
        meta = _read_meta(meta_file)
        if meta is None:
            if not convert:
                return None, False
            try:
                meta = render(path, out)
            except NotStereo:
                meta = {"kind": None}
            except Exception as e:  # a broken file shouldn't stop the scan
                log.warning("skipping %s: %s", rel, e)
                meta = {"kind": None, "error": str(e)}
            out.mkdir(parents=True, exist_ok=True)
            meta_file.write_text(json.dumps(meta))
        if not meta.get("kind"):
            return None, True
        return Photo(pid, path.stem, meta["kind"], meta["w"], meta["h"], st.st_mtime, out), True


def _read_meta(path: Path) -> dict | None:
    try:
        meta = json.loads(path.read_text())
    except (OSError, ValueError):  # not converted yet, or cut short by a power cut
        return None
    return meta if isinstance(meta, dict) else None
