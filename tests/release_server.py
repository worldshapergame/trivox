#!/usr/bin/env python3
"""A stand-in for GitHub's releases API and its downloads, over HTTPS, for tests/update_check.sh.

usage: release_server.py PORT FILE_PORT CERT KEY DIR [files]

Run it twice with the same arguments, once more with "files" at the end: that one listens on FILE_PORT (the host
downloads are sent on to), the other on PORT (the API).
DIR/TAG/NAME are the releases' files. DIR/latest/ is the "Latest build" pre-release (every build on main), and
DIR/newest holds the newest proper release's tag (no file: none yet). As GitHub's API does:
  /api/releases                        lists them, newest first, with their files' API addresses;
  /api/releases/assets/TAG/NAME        is a file's description, or with "Accept: application/octet-stream" redirects
                                       to FILE_PORT's /files/TAG/NAME?sig=... (another host, as GitHub's downloads);
  /files/TAG/NAME                      is the file, and a request that carries a token is refused (as GitHub's
                                       download host refuses one: the token must not leave the API).
DIR/token makes the repository private: the API answers 404 to a request without "Authorization: Bearer TOKEN",
and 401 to one with another token. DIR/ratelimit refuses every request as GitHub does past its limit.
DIR/behavior changes how files are sent: "chunked" (in pieces of every size), "truncate" (packages only, not
update.json: says its whole length, sends half, closes), "close" (no length: until the connection closes), anything
else plainly with a length."""
import http.server
import json
import os
import random
import ssl
import sys
import urllib.parse

PORT, FILE_PORT, CERT, KEY, ROOT = int(sys.argv[1]), int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5]


def read(path):
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError:
        return None


def release(tag, prerelease):
    folder = os.path.join(ROOT, tag)
    assets = []
    for name in sorted(os.listdir(folder)):
        assets.append({"name": name, "size": os.path.getsize(os.path.join(folder, name)),
                       "url": f"https://localhost:{PORT}/api/releases/assets/{tag}/{name}"})
    return {"tag_name": tag, "name": tag, "draft": False, "prerelease": prerelease,
            "html_url": f"https://localhost:{PORT}/page/{tag}", "assets": assets}


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        sys.stdout.write("%s\n" % (fmt % args))
        sys.stdout.flush()

    def reply(self, code, body, kind="application/json", headers=()):
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        for k, v in headers:
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def message(self, code, text, headers=()):
        self.reply(code, json.dumps({"message": text}).encode(), headers=headers)

    def do_GET(self):
        path = urllib.parse.urlsplit(self.path).path
        parts = [p for p in path.split("/") if p]
        if any(p in (".", "..") for p in parts):
            return self.message(404, "Not Found")
        auth = self.headers.get("Authorization", "")
        if parts[:1] == ["api"]:
            if os.path.exists(os.path.join(ROOT, "ratelimit")):
                return self.message(403, "API rate limit exceeded", [("x-ratelimit-remaining", "0")])
            token = (read(os.path.join(ROOT, "token")) or b"").decode().strip()
            if token and not auth:
                return self.message(404, "Not Found")  # (a private repository, to whoever may not see it)
            if token and auth != "Bearer " + token:
                return self.message(401, "Bad credentials")
            if parts[1:] == ["releases"]:
                out = []
                if os.path.isdir(os.path.join(ROOT, "latest")):
                    out.append(release("latest", True))
                newest = (read(os.path.join(ROOT, "newest")) or b"").decode().strip()
                if newest and os.path.isdir(os.path.join(ROOT, newest)):
                    out.append(release(newest, False))
                return self.reply(200, json.dumps(out).encode())
            if parts[1:3] == ["releases", "assets"] and len(parts) == 5:
                tag, name = parts[3], parts[4]
                data = read(os.path.join(ROOT, tag, name))
                if data is None:
                    return self.message(404, "Not Found")
                if self.headers.get("Accept") != "application/octet-stream":
                    return self.reply(200, json.dumps({"name": name, "size": len(data)}).encode())
                self.send_response(302)
                self.send_header("Location", f"https://localhost:{FILE_PORT}/files/{tag}/{name}?sig=x%3Dy&se=1")
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            return self.message(404, "Not Found")
        if parts[:1] == ["files"] and len(parts) == 3:
            if auth:
                return self.reply(400, b"<Error>Only one auth mechanism allowed</Error>", "application/xml")
            data = read(os.path.join(ROOT, parts[1], parts[2]))
            if data is None:
                return self.message(404, "Not Found")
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
        self.message(404, "Not Found")


port = PORT if len(sys.argv) < 7 or sys.argv[6] != "files" else FILE_PORT
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(CERT, KEY)
server = http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler)
server.socket = ctx.wrap_socket(server.socket, server_side=True)
print(f"release server on https://localhost:{port}", flush=True)
server.serve_forever()
