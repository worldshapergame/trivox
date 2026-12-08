#!/usr/bin/env python3
"""Writes a release's update.json: the build the release was made from, and the size and SHA-256 of each of its
files. Games compare the build with their own, and check each download against the rest (src/update/updater.h).

usage: tools/update_manifest.py --build N --tag TAG [--commit SHA] --out update.json FILE...

Games read the fields they know, so fields can be added; but a new "format" stops every older game from updating,
so it is only for a change they must not misread."""
import argparse
import hashlib
import json
import os
import re
import sys

NAME = re.compile(r"^[A-Za-z0-9._-]{1,128}$")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--build", type=int, required=True, help="the build number (CI's run number)")
    ap.add_argument("--tag", required=True, help="the release's tag (its files download from releases/download/TAG/)")
    ap.add_argument("--commit", default="", help="the commit it was built from")
    ap.add_argument("--out", required=True)
    ap.add_argument("files", nargs="+")
    a = ap.parse_args()
    if a.build <= 0:
        sys.exit("the build number must be above 0")
    if not NAME.match(a.tag) or a.tag in (".", ".."):
        sys.exit(f"a tag the games can't use: {a.tag!r} (letters, digits, '.', '_' and '-' only)")
    files = []
    for path in sorted(a.files):
        name = os.path.basename(path)
        if name == os.path.basename(a.out):
            continue
        if not NAME.match(name):
            sys.exit(f"a file name the games can't use: {name!r}")
        h = hashlib.sha256()
        with open(path, "rb") as f:
            for block in iter(lambda: f.read(1 << 20), b""):
                h.update(block)
        files.append({"name": name, "size": os.path.getsize(path), "sha256": h.hexdigest()})
    if not files:
        sys.exit("no files")
    manifest = {"format": 1, "build": a.build, "tag": a.tag, "commit": a.commit, "files": files}
    with open(a.out, "w") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")
    print(f"{a.out}: build {a.build}, tag {a.tag}, " + ", ".join(f["name"] for f in files))


if __name__ == "__main__":
    main()
