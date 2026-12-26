#!/usr/bin/env python3
"""Unpack every complete file from the first pieces of a zip (name.00, name.01, ...).  unzip_pieces.py <out dir> <pieces dir>"""
import os, struct, sys, zlib

out, src = sys.argv[1:3]
names = sorted(os.listdir(src))
data = b""
for i, n in enumerate(names):
    if not n.endswith(f".{i:02d}"):
        break   # a gap: later pieces are of no use
    data += open(os.path.join(src, n), "rb").read()
pos = n_ok = 0
while data[pos:pos + 4] == b"PK\x03\x04":
    flags, method = struct.unpack("<HH", data[pos + 6:pos + 10])
    crc, csize, size, nl, el = struct.unpack("<IIIHH", data[pos + 14:pos + 30])
    name = data[pos + 30:pos + 30 + nl].decode()
    a = pos + 30 + nl + el
    if flags & 8 or csize == 0xFFFFFFFF:
        sys.exit("this kind of zip is not supported")
    if a + csize > len(data):
        break
    body = data[a:a + csize] if method == 0 else zlib.decompress(data[a:a + csize], -15)
    if zlib.crc32(body) != crc:
        sys.exit("checksum wrong: " + name)
    path = os.path.normpath(os.path.join(out, name))
    if not path.startswith(os.path.normpath(out) + os.sep):
        sys.exit("bad path: " + name)
    if not name.endswith("/"):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        open(path, "wb").write(body)
        n_ok += 1
    pos = a + csize
print(f"::notice::{n_ok} files from {i + 1} pieces")
