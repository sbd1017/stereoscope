import shutil
import socket
import subprocess
import sys
import threading
import urllib.request
from http.server import ThreadingHTTPServer
from pathlib import Path

import pytest
from PIL import Image

sys.path.insert(0, str(Path(__file__).parent))
import make_fixtures  # noqa: E402

from stereoscope_bridge import convert  # noqa: E402
from stereoscope_bridge.convert import EYE_H, EYE_W, NotStereo, THUMB_H, THUMB_W, load_pair, render
from stereoscope_bridge.library import Library
from stereoscope_bridge.server import make_handler

HERE = Path(__file__).parent


@pytest.fixture(scope="session")
def fixtures(tmp_path_factory):
    out = tmp_path_factory.mktemp("photos")
    make_fixtures.main(out)
    if sys.platform == "darwin" and shutil.which("swift"):
        subprocess.run(["swift", str(HERE / "make_spatial.swift"), str(out / "scene_left.png"),
                        str(out / "scene_right.png"), str(out / "scene_spatial.heic")],
                       check=True, capture_output=True)
    for name in ("scene_left.png", "scene_right.png"):
        (out / name).unlink()
    return out


def red_centre_x(im: Image.Image) -> float:
    """Mean x of the red block that sits in front of the screen."""
    im = im.convert("RGB")
    xs = [x for y in range(im.height) for x in range(im.width)
          if (lambda p: p[0] > 180 and p[1] < 110 and p[2] < 110)(im.getpixel((x, y)))]
    assert xs, "red block not found"
    return sum(xs) / len(xs)


STEREO = ["scene.mpo", "scene_sbs.jpg", "scene_cross.jpg", "scene_hsbs.jpg"]


@pytest.mark.parametrize("name", STEREO + ["scene_spatial.heic"])
def test_eyes_in_right_order(fixtures, name):
    path = fixtures / name
    if not path.exists():
        pytest.skip("spatial HEIC fixture needs macOS + swift")
    pair = load_pair(path)
    # The near block sits further right in the left eye than in the right eye.
    assert red_centre_x(pair.left) > red_centre_x(pair.right) + 10
    assert pair.left.size == pair.right.size


@pytest.mark.parametrize("name", ["scene_flat.jpg", "panorama.jpg"])
def test_non_stereo_rejected(fixtures, name):
    with pytest.raises(NotStereo):
        load_pair(fixtures / name)


class FakeCamera:
    """Stands in for an open MPO frame with a camera's maker note."""

    def __init__(self, maker, note):
        self.maker, self.note = maker, note

    def getexif(self):
        return self

    def get(self, tag, default=None):
        return self.maker if tag == 0x010F else default

    def get_ifd(self, tag):
        return self.note


@pytest.mark.parametrize("maker,note,expected", [
    ("Nintendo", {0x1101: {"Parallax": -44.8}}, -0.14),
    ("FUJIFILM", {0xB211: -3.125}, -0.03125),
    ("Nintendo", {}, 0.0),
    ("Nintendo", {0x1101: {"Parallax": float("nan")}}, 0.0),
    ("Nintendo", {0x1101: {"Parallax": 5000.0}}, 0.0),
    ("Other", {0xB211: -3.125}, 0.0),
])
def test_camera_parallax(maker, note, expected):
    assert convert._parallax(FakeCamera(maker, note)) == pytest.approx(expected)


def test_align_slides_the_eyes_together():
    scene = Image.new("RGB", (640, 480))
    for x in range(640):
        scene.paste((x % 256, x // 256 * 80, 0), (x, 0, x + 1, 480))
    left, right = scene, Image.new("RGB", scene.size)
    right.paste(scene, (90, 0))  # the right frame's content sits 90 px too far right
    for a, b, p in ((left, right, -90 / 640), (right, left, 90 / 640)):
        a, b = convert._align(a, b, p)
        assert a.size == b.size == (550, 480) and a.tobytes() == b.tobytes()
    assert convert._align(left, right, 0.0) == (left, right)


def test_render_sizes(fixtures, tmp_path):
    meta = render(fixtures / "scene.mpo", tmp_path)
    assert meta == {"kind": "mpo", "w": 320, "h": 240}
    for eye in ("left.jpg", "right.jpg"):
        with Image.open(tmp_path / eye) as im:
            assert im.size == (320, 240) and im.width <= EYE_W and im.height <= EYE_H
            assert im.format == "JPEG" and not im.info.get("progressive")
    with Image.open(tmp_path / "thumb.jpg") as im:
        assert im.size == (THUMB_W, THUMB_H)


def test_http_api(fixtures, tmp_path):
    lib = Library(fixtures, tmp_path / "cache")
    lib.refresh()
    httpd = ThreadingHTTPServer(("127.0.0.1", 0), make_handler(lib))
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{httpd.server_address[1]}"
    try:
        text = urllib.request.urlopen(base + "/v1/list?limit=2").read().decode()
        lines = text.strip().split("\n")
        expected = len(STEREO) + (1 if (fixtures / "scene_spatial.heic").exists() else 0)
        assert lines[0] == f"total {expected} bridge"
        assert len(lines) == 3
        pid, kind, w, h, name = lines[1].split("\t")
        for f in ("left.jpg", "right.jpg", "thumb.jpg"):
            body = urllib.request.urlopen(f"{base}/v1/photo/{pid}/{f}").read()
            assert body[:2] == b"\xff\xd8"
        all_lines = urllib.request.urlopen(base + "/v1/list?offset=0&limit=100").read().decode().strip().split("\n")[1:]
        assert sorted(l.split("\t")[1] for l in all_lines).count("sbs") == 3
        with pytest.raises(urllib.error.HTTPError):
            urllib.request.urlopen(base + "/v1/photo/nope/left.jpg")
        with pytest.raises(urllib.error.HTTPError):
            urllib.request.urlopen(f"{base}/v1/photo/{pid}/../meta.json")
    finally:
        httpd.shutdown()


def test_new_photos_never_hold_up_ready_ones(fixtures, tmp_path, monkeypatch):
    photos = tmp_path / "photos"
    photos.mkdir()
    shutil.copy(fixtures / "scene.mpo", photos / "a.mpo")
    lib = Library(photos, tmp_path / "cache")
    lib.refresh()
    ready = lib.items()[0].id
    started, go = threading.Event(), threading.Event()

    def slow(path, out):
        started.set()
        assert go.wait(5)
        return render(path, out)

    monkeypatch.setattr("stereoscope_bridge.library.render", slow)
    shutil.copy(fixtures / "scene.mpo", photos / "b.mpo")
    scan = threading.Thread(target=lib.refresh)
    scan.start()
    assert started.wait(5)
    # Mid-conversion: the old photo is still served, the new one isn't listed yet.
    assert lib.get(ready) and [p.name for p in lib.items()] == ["a"]
    go.set()
    scan.join(5)
    assert sorted(p.name for p in lib.items()) == ["a", "b"]
    (photos / "a.mpo").unlink()
    lib.refresh()
    assert [p.name for p in lib.items()] == ["b"] and lib.get(ready) is None


def test_damaged_cache_is_rebuilt(fixtures, tmp_path):
    photos = tmp_path / "photos"
    photos.mkdir()
    shutil.copy(fixtures / "scene.mpo", photos / "a.mpo")
    lib = Library(photos, tmp_path / "cache")
    lib.refresh()
    (lib.items()[0].dir / "meta.json").write_text("")
    lib.refresh()
    assert [p.name for p in lib.items()] == ["a"]


def test_discovery_answers_only_the_question():
    from stereoscope_bridge import discovery
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    probe.bind(("127.0.0.1", 0))
    port_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    port_sock.bind(("127.0.0.1", 0))
    udp_port = port_sock.getsockname()[1]
    port_sock.close()
    discovery.serve("127.0.0.1", udp_port, 8340, "test  pi\nname")
    probe.settimeout(2)
    probe.sendto(b"hello", ("127.0.0.1", udp_port))
    probe.sendto(b"STEREOSCOPE?", ("127.0.0.1", udp_port))
    data, _ = probe.recvfrom(256)
    assert data == b"STEREOSCOPE 8340 test pi name\n"
    probe.settimeout(0.3)
    with pytest.raises(TimeoutError):
        probe.recvfrom(256)
