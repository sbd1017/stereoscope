"""Lets a 3DS on the same network find the bridge without typing its address.

The 3DS broadcasts "STEREOSCOPE?" to UDP port 8340; the bridge answers, to the
sender only, with "STEREOSCOPE <http port> <name>". The 3DS connects to whichever
address the answer came from.
"""

from __future__ import annotations

import logging
import socket
import threading

log = logging.getLogger(__name__)

QUESTION = b"STEREOSCOPE?"


def answer(port: int, name: str) -> bytes:
    # The 3DS shows the name, so keep it short and on one line.
    name = " ".join(name.split())[:40] or "bridge"
    return f"STEREOSCOPE {port} {name}\n".encode()


def serve(host: str, udp_port: int, http_port: int, name: str) -> threading.Thread:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind((host, udp_port))
    reply = answer(http_port, name)

    def loop():
        while True:
            try:
                data, addr = sock.recvfrom(256)
            except OSError:
                return
            if data.strip() == QUESTION:
                log.debug("discovery request from %s", addr[0])
                sock.sendto(reply, addr)

    t = threading.Thread(target=loop, name="discovery", daemon=True)
    t.start()
    return t
