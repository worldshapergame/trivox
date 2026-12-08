#!/usr/bin/env python3
"""A stand-in for GitHub's release downloads, over HTTPS, for tests/update_check.sh.

usage: release_server.py PORT CERT KEY DIR

DIR/latest holds the newest release's tag (no file: no release yet); DIR/TAG/NAME are its files. As on GitHub,
  /releases/latest/download/NAME     redirects to /releases/download/TAG/NAME,
  /releases/download/TAG/NAME        redirects to /assets/TAG/NAME?sig=... (GitHub sends files on to another host),
  /assets/TAG/NAME                   is the file.
DIR/behavior changes how files are sent: "chunked" (in pieces of every size), "truncate" (packages only, not
update.json: says its whole length, sends half, closes), "close" (no length: until the connection closes), anything
else plainly with a length."""
import http.server
import os
import random
import ssl
import sys
import urllib.parse

PORT, CERT, KEY, ROOT = int(sys.argv[1]), sys.argv[2], sys.argv[3], sys.argv[4]


def read(path):
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError:
        return None


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        sys.stdout.write("%s\n" % (fmt % args))
        sys.stdout.flush()

    def redirect(self, where):
        self.send_response(302)
        self.send_header("Location", where)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def missing(self):
        body = b"Not Found"
        self.send_response(404)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = urllib.parse.urlsplit(self.path).path
        parts = [p for p in path.split("/") if p]
        if any(p in (".", "..") for p in parts):
            return self.missing()
        if parts[:3] == ["releases", "latest", "download"] and len(parts) == 4:
            tag = (read(os.path.join(ROOT, "latest")) or b"").decode().strip()
            return self.redirect(f"/releases/download/{tag}/{parts[3]}") if tag else self.missing()
        if parts[:2] == ["releases", "download"] and len(parts) == 4:
            # (an absolute address this time, as GitHub's own are)
            return self.redirect(f"https://localhost:{PORT}/assets/{parts[2]}/{parts[3]}?sig=x%3Dy&se=1")
        if parts[:1] == ["assets"] and len(parts) == 3:
            data = read(os.path.join(ROOT, parts[1], parts[2]))
            if data is None:
                return self.missing()
            behavior = (read(os.path.join(ROOT, "behavior")) or b"").decode().strip()
            if behavior == "truncate" and parts[2] == "update.json":
                behavior = ""
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            if behavior == "chunked":
                self.send_header("Transfer-Encoding", "chunked")
                self.end_headers()
                i = 0
                while i < len(data):
                    n = random.choice([1, 7, 100, 4096, 70000])
                    piece = data[i:i + n]
                    self.wfile.write(b"%x;ext=1\r\n" % len(piece) + piece + b"\r\n")
                    i += n
                self.wfile.write(b"0\r\n\r\n")
            elif behavior == "truncate":
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data[:len(data) // 2])
                self.wfile.flush()
                self.close_connection = True
            elif behavior == "close":
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(data)
                self.close_connection = True
            else:
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)
            return
        self.missing()


ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(CERT, KEY)
server = http.server.ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
server.socket = ctx.wrap_socket(server.socket, server_side=True)
print(f"release server on https://localhost:{PORT}", flush=True)
server.serve_forever()
