"""HTTP API for the 3DS app.

Plain HTTP/1.0 on the local network: the 3DS has no modern TLS, and every response
closes its connection, which keeps the 3DS client tiny.

    GET /v1/list?offset=0&limit=12
        text/plain; first line "total N NAME" (NAME: the bridge's name), then one line per photo:
        id <TAB> kind <TAB> width <TAB> height <TAB> name
    GET /v1/photo/<id>/left.jpg | right.jpg | thumb.jpg
    GET /                 short status page for a browser
"""

from __future__ import annotations

import logging
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

from .library import Library

log = logging.getLogger(__name__)

FILES = {"left.jpg", "right.jpg", "thumb.jpg"}
MAX_LIMIT = 100


def make_handler(library: Library, name: str = "bridge"):
    class Handler(BaseHTTPRequestHandler):
        server_version = "StereoscopeBridge/1"

        def do_GET(self):
            url = urlsplit(self.path)
            parts = [p for p in url.path.split("/") if p]
            if parts == ["v1", "list"]:
                return self._list(parse_qs(url.query))
            if len(parts) == 4 and parts[:2] == ["v1", "photo"] and parts[3] in FILES:
                return self._file(parts[2], parts[3])
            if not parts:
                return self._index()
            self._send(404, b"not found\n")

        def _list(self, q):
            items = library.items()
            offset = _int(q, "offset", 0, 0, len(items))
            limit = _int(q, "limit", 12, 1, MAX_LIMIT)
            lines = [f"total {len(items)} {' '.join(name.split())}"]
            for p in items[offset:offset + limit]:
                title = p.name.replace("\t", " ").replace("\n", " ")
                lines.append(f"{p.id}\t{p.kind}\t{p.w}\t{p.h}\t{title}")
            self._send(200, ("\n".join(lines) + "\n").encode(), "text/plain; charset=utf-8")

        def _file(self, pid, name):
            photo = library.get(pid)
            path = photo.dir / name if photo else None
            if not path or not path.exists():
                return self._send(404, b"not found\n")
            self._send(200, path.read_bytes(), "image/jpeg")

        def _index(self):
            n = len(library.items())
            body = f"Stereoscope bridge\n{n} stereo photos in {library.photos}\n"
            self._send(200, body.encode(), "text/plain; charset=utf-8")

        def _send(self, code, body, ctype="text/plain"):
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, fmt, *args):
            log.debug("%s %s", self.address_string(), fmt % args)

    return Handler


def _int(q, key, default, lo, hi):
    try:
        v = int(q.get(key, [default])[0])
    except ValueError:
        v = default
    return max(lo, min(hi, v))


def serve(library: Library, host: str, port: int, name: str = "bridge") -> None:
    httpd = ThreadingHTTPServer((host, port), make_handler(library, name))
    httpd.daemon_threads = True
    httpd.serve_forever()
