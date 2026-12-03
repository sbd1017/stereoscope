"""Run the Stereoscope bridge.

    python -m stereoscope_bridge --photos ~/Pictures/3D
"""

import argparse
import logging
import socket
from pathlib import Path

from . import discovery
from .library import Library
from .server import serve

DEFAULT_PORT = 8340


def lan_address() -> str:
    # The address other devices on the network reach this machine at. No packet is
    # sent: connecting a UDP socket only picks the outgoing interface.
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("10.255.255.255", 1))
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


def main() -> None:
    ap = argparse.ArgumentParser(prog="stereoscope_bridge", description=__doc__.strip().splitlines()[0])
    ap.add_argument("--photos", type=Path, required=True, help="folder of stereo photos (searched recursively)")
    ap.add_argument("--cache", type=Path, default=Path.home() / ".cache" / "stereoscope",
                    help="where converted images are kept (default: ~/.cache/stereoscope)")
    ap.add_argument("--host", default="0.0.0.0", help="address to listen on (default: all)")
    ap.add_argument("--port", type=int, default=DEFAULT_PORT, help=f"port (default: {DEFAULT_PORT})")
    ap.add_argument("--name", default=socket.gethostname().split(".")[0],
                    help="name the 3DS shows for this bridge (default: this computer's name)")
    ap.add_argument("--no-discovery", action="store_true",
                    help="don't answer 3DS searches; the address must then be typed in")
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()

    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO,
                        format="%(asctime)s %(levelname)s %(message)s", datefmt="%H:%M:%S")
    photos = args.photos.expanduser().resolve()
    if not photos.is_dir():
        ap.error(f"{photos} is not a folder")
    library = Library(photos, args.cache.expanduser())
    library.start()
    if not args.no_discovery:
        discovery.serve(args.host, args.port, args.port, args.name)
    print(f"Bridge running. The 3DS app finds it by itself; if not, type {lan_address()}:{args.port}",
          flush=True)
    serve(library, args.host, args.port, args.name)


if __name__ == "__main__":
    main()
