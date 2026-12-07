#!/usr/bin/env python3
"""Checks that an Android package's native code works on phones with 16 KB memory pages, as Google Play requires.

    check_16k.py FILE.apk|FILE.aab ...

For every 64-bit library (arm64-v8a, x86_64) it checks that each loadable segment is aligned to at least 16 KB.
In an APK, a library stored uncompressed (loaded straight from the package) must also start on a 16 KB boundary.
32-bit libraries are listed but not held to this: phones with 16 KB pages run 64-bit code.
Exits with 1 when anything fails, or when the package holds no 64-bit library at all.
"""
import struct
import sys
import zipfile

PAGE = 16384
PT_LOAD = 1


def load_alignments(elf: bytes):
    """The alignment of each loadable segment, or None for a 32-bit library."""
    if elf[:4] != b"\x7fELF":
        raise ValueError("not an ELF file")
    if elf[4] != 2:
        return None
    end = "<" if elf[5] == 1 else ">"
    phoff, = struct.unpack_from(end + "Q", elf, 0x20)
    phentsize, phnum = struct.unpack_from(end + "HH", elf, 0x36)
    out = []
    for i in range(phnum):
        p_type, = struct.unpack_from(end + "I", elf, phoff + i * phentsize)
        if p_type == PT_LOAD:
            p_align, = struct.unpack_from(end + "Q", elf, phoff + i * phentsize + 0x30)
            out.append(p_align)
    return out


def data_offset(f, info: zipfile.ZipInfo) -> int:
    """Where an entry's bytes start in the zip file."""
    f.seek(info.header_offset)
    head = f.read(30)
    name_len, extra_len = struct.unpack_from("<HH", head, 26)
    return info.header_offset + 30 + name_len + extra_len


def check(path: str) -> bool:
    ok = True
    found64 = 0
    is_apk = path.endswith(".apk")
    with zipfile.ZipFile(path) as z, open(path, "rb") as raw:
        for info in z.infolist():
            name = info.filename
            parts = name.split("/")
            if not name.endswith(".so") or "lib" not in parts:
                continue
            abi = parts[parts.index("lib") + 1]
            aligns = load_alignments(z.read(info))
            if aligns is None:
                print(f"  {name}: 32-bit, not checked")
                continue
            found64 += 1
            least = min(aligns) if aligns else 0
            problems = []
            if least < PAGE:
                problems.append(f"segments aligned to {least} bytes")
            if is_apk and info.compress_type == zipfile.ZIP_STORED and data_offset(raw, info) % PAGE:
                problems.append("stored uncompressed but not on a 16 KB boundary in the APK")
            if problems:
                ok = False
                print(f"  FAIL {name} ({abi}): " + "; ".join(problems))
            else:
                print(f"  ok   {name} ({abi}): segments aligned to {least} bytes")
    if found64 == 0:
        print("  FAIL: no 64-bit native library in the package")
        ok = False
    return ok


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    ok = True
    for path in sys.argv[1:]:
        print(path)
        ok = check(path) and ok
    print("16 KB pages: " + ("all native code is ready" if ok else "NOT READY"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
