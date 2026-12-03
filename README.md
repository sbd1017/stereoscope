# Stereoscope

A glasses-free 3D photo viewer for the Nintendo 3DS. It shows your stereo photos on the
3DS top screen in real 3D: iPhone and Vision Pro spatial photos, 3D camera MPOs and
side-by-side images. The touch screen is a thumbnail grid.

**Try it in a browser:** [mubar.uk/stereoscope](https://mubar.uk/stereoscope/) shows sample photos
lined up exactly as the 3DS gets them, as a wiggle, a red–cyan anaglyph or a cross-eye pair.

It has two parts:

- **Bridge** (`bridge/`): a small Python server that runs on any computer on your network
  (Raspberry Pi, Mac, Windows, Linux). It finds stereo photos in a folder, converts each
  one into two 400×240 eye images plus a thumbnail, and serves them over plain HTTP.
- **3DS app** (`app/`): a homebrew app that finds the bridge on your network by itself,
  then browses and shows the photos. It works on every 3DS model (original, XL, 2DS,
  New); a New 3DS isn't needed.

## Supported photos

| Format | Where it comes from | How it's recognised |
|---|---|---|
| Spatial photo (`.heic`) | iPhone 15 Pro and later, Vision Pro | stereo-pair (`ster`) group in the HEIC |
| MPO (`.mpo`, sometimes `.jpg`) | 3DS camera, Fujifilm W1/W3, other 3D cameras | multi-picture JPEG with a disparity pair |
| Side by side (`.jpg`, `.png`, `.webp`) | stereo rigs, converters, the web | very wide image whose halves match, or a name hint |

For 3DS and Fujifilm photos, the bridge lines the two eyes up using the alignment the camera
stored in the file, and keeps the part of the scene both eyes show.

Name hints for side-by-side files: `_sbs` (left eye on the left), `_cross` or `_rl`
(right eye on the left), `_hsbs` (half-width). Ordinary 2D photos are skipped.

## 1. Run the bridge

### On a Raspberry Pi or other Linux machine (always on)

From a copy of this repository:

```bash
sudo deploy/install.sh
```

This installs the bridge in `/opt/stereoscope` as the `stereoscope` systemd service,
running as its own unprivileged user. Photos go in `/srv/stereoscope/photos` (change it in
`/etc/default/stereoscope`, then `sudo systemctl restart stereoscope`). Run the same command
again to update.

If the machine has a firewall, allow **TCP and UDP port 8340** from your home network. To
drop photos in from other computers, share the photo folder over SMB (Samba), giving the
`stereoscope` group read access. For example, in `/etc/samba/smb.conf`:

```ini
[Stereoscope]
   path = /srv/stereoscope/photos
   valid users = YOUR_USER
   read only = no
   force group = stereoscope
   create mask = 0640
   directory mask = 2750
```

### On a Mac or PC (for trying it out)

Needs Python 3.10 or later.

```bash
cd bridge
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
.venv/bin/python -m stereoscope_bridge --photos ~/Pictures/3D
```

Converted images are kept in `~/.cache/stereoscope`; new or changed photos are picked up
within 30 seconds, also while the app is open. `--name` sets the name the 3DS shows (default: the computer's name).

## 2. Put the app on the 3DS

Your 3DS needs custom firmware with the Homebrew Launcher (Luma3DS; see 3ds.hacks.guide).

1. Download `stereoscope.3dsx` from [Releases](https://github.com/sbd1017/stereoscope/releases/latest)
   (or build it, below). Put it on the SD card as `/3ds/stereoscope.3dsx` (SD card reader or FTP).
   Or press Y in the Homebrew Launcher and send it with `3dslink` (see below): the launcher
   saves what it is sent there.
2. Connect the 3DS to the same Wi-Fi network as the bridge.
3. Open the Homebrew Launcher and start **Stereoscope**. It finds the bridge by itself and
   remembers it in `/config/stereoscope/bridge.txt`. If your network blocks the search, it
   asks you to type the bridge's address instead (for example `192.168.1.20:8340`).
4. Raise the 3D slider.

## Controls

The top screen shows only the photo. The touch screen has a filmstrip of photos, a depth
slider and a Swap button; the grid button (top right) opens the whole library.

| Button | Action |
|---|---|
| Swipe the filmstrip, L / R, D-pad left/right | Previous / next photo |
| Circle Pad left/right, or drag the slider | Move the photo nearer / further |
| Y | Reset depth |
| X, or Swap | Swap eyes (for a cross-eyed file with no name hint) |
| D-pad down, or the grid button | All photos; tap one or press A, B to go back |
| SELECT | Search for the bridge again (with several bridges, moves to the next one) |
| START | Quit |

Photos load in the background, and the next and previous ones load ahead, so moving
between photos doesn't wait on Wi-Fi.

## How the 3DS finds the bridge

The app broadcasts `STEREOSCOPE?` to UDP port 8340. Each bridge answers the sender with
`STEREOSCOPE <port> <name>`, and the app connects to the address the answer came from.
Start the bridge with `--no-discovery` to turn this off.

## Building the 3DS app

With Docker (no devkitPro install needed):

```bash
cd app
docker run --rm -v "$PWD":/src -w /src devkitpro/devkitarm:latest make
```

Or with devkitPro installed (on a Raspberry Pi too), run `make` in `app/` with
`DEVKITPRO=/opt/devkitpro DEVKITARM=/opt/devkitpro/devkitARM`. Output:
`app/stereoscope.3dsx`. The app draws with citro2d and decodes JPEGs with libjpeg-turbo.

Fonts (Montserrat, SIL Open Font License, in `app/assets/fonts`) and small images live in
`app/romfs`. Rebuild them after changing `tools/make_assets.py`:

```bash
bridge/.venv/bin/python tools/make_assets.py
```

To send a build to a 3DS over Wi-Fi, open the Homebrew Launcher, press Y, then run
`$DEVKITPRO/tools/bin/3dslink -a <3DS address> app/stereoscope.3dsx`.

### Testing in the Azahar emulator

Azahar runs the `.3dsx` directly (File › Load File), and the app finds a bridge on the
same computer or network just as a 3DS would. Its virtual SD card is
`~/Library/Application Support/Azahar/sdmc` on macOS. To see both eyes, set Emulation ›
Configure › Graphics › Stereoscopy to Side by Side.

Default keys: A = `A`, X = `Z`, Y = `X`, L = `Q`, R = `W`, START = `M`, SELECT = `N`,
D-pad = `T F G H`, Circle Pad = arrow keys. Click the bottom screen to touch it, holding
the click briefly. Azahar only takes input while its window is in front.

## Browser demo

`demo/` is the page at mubar.uk/stereoscope. To build it from your own photos, list them in
`demo/photos.json` (file name, title and credit), then:

```bash
bridge/.venv/bin/python tools/build_demo.py PHOTO_FOLDER OUT_FOLDER
```

It splits and lines up each photo with the bridge's own converter, so the eyes match the 3DS,
and writes a static site to `OUT_FOLDER`: serve it with any web server.

## Bridge tests

```bash
cd bridge
.venv/bin/pip install pytest
.venv/bin/python -m pytest -q tests
```

The tests build synthetic stereo photos in every format (on macOS also a real Apple
spatial HEIC, via `tests/make_spatial.swift`), check that each eye lands on the right
side, and check the discovery reply.

## API

The 3DS talks plain HTTP/1.0 to the bridge:

- `GET /v1/list?offset=0&limit=100`: `total N NAME` (NAME: the bridge's name), then one
  line per photo:
  `id<TAB>kind<TAB>width<TAB>height<TAB>name`
- `GET /v1/photo/<id>/left.jpg`, `right.jpg` (up to 400×240), `thumb.jpg` (164×123)

## Licence

MIT (see `LICENSE`). Montserrat is under the SIL Open Font License (`app/assets/fonts/OFL.txt`).

## Ideas for later

- Send photos from an iPhone with a Share-sheet Shortcut.
- Turn ordinary 2D photos into 3D with a depth-estimation model on the bridge.
- Pull photos straight from Immich or iCloud.
- Use the per-photo depth correction stored in iPhone spatial photos.
