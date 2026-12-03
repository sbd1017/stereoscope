#!/bin/sh
# Install or update the Stereoscope bridge as a systemd service
# (Raspberry Pi OS, Debian, Ubuntu). Run from a copy of the repository:
#
#     sudo deploy/install.sh [PHOTO_FOLDER]
#
# PHOTO_FOLDER defaults to /srv/stereoscope/photos and is only used on the first
# install; after that it is read from /etc/default/stereoscope.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
DEST=/opt/stereoscope
PHOTOS=${1:-/srv/stereoscope/photos}

if [ "$(id -u)" -ne 0 ]; then
    echo "Run this with sudo." >&2
    exit 1
fi

if ! id stereoscope >/dev/null 2>&1; then
    useradd --system --no-create-home --home-dir /nonexistent --shell /usr/sbin/nologin stereoscope
fi

# The code, without tests or a local virtual environment.
mkdir -p "$DEST"
rm -rf "$DEST/bridge"
mkdir -p "$DEST/bridge"
cp -R "$ROOT/bridge/stereoscope_bridge" "$ROOT/bridge/requirements.txt" "$DEST/bridge/"
find "$DEST/bridge" -name __pycache__ -type d -prune -exec rm -rf {} +

if [ ! -x "$DEST/.venv/bin/python" ]; then
    python3 -m venv "$DEST/.venv"
fi
"$DEST/.venv/bin/pip" install --quiet --upgrade pip
"$DEST/.venv/bin/pip" install --quiet -r "$DEST/bridge/requirements.txt"

if [ ! -f /etc/default/stereoscope ]; then
    cat > /etc/default/stereoscope <<EOF
# Folder of stereo photos the bridge serves (searched recursively).
PHOTOS=$PHOTOS
# Extra arguments, e.g. --name "Living room"
EXTRA_ARGS=
EOF
fi
. /etc/default/stereoscope
if [ ! -d "$PHOTOS" ]; then
    mkdir -p "$PHOTOS"
    chgrp stereoscope "$PHOTOS"
    chmod 2775 "$PHOTOS"
fi

install -m 644 "$ROOT/deploy/stereoscope.service" /etc/systemd/system/stereoscope.service
systemctl daemon-reload
systemctl enable stereoscope >/dev/null
systemctl restart stereoscope

echo "Stereoscope bridge running. Photos: $PHOTOS"
echo "If a firewall is on, allow TCP and UDP port 8340 from your home network."
echo "The photo folder must be readable by the 'stereoscope' user."
