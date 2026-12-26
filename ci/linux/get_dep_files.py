#!/usr/bin/env python3
"""Fetch the files of Epic's dependency list that are missing on disk under some folders, from Epic's own server.

  get_dep_files.py <engine dir> <folder> [<folder>...]
get_engine.sh leaves out folders by name (win-x64 and so on); the packaging tool still copies a few small files out of them.
"""
import collections, gzip, hashlib, os, sys, time, urllib.request
import xml.etree.ElementTree as ET

root, want = sys.argv[1], tuple(p.rstrip("/") + "/" for p in sys.argv[2:])
man = ET.parse(os.path.join(root, "Engine/Build/Commit.gitdeps.xml")).getroot()
blobs = {b.get("Hash"): b for b in man.iter("Blob")}
packs = {p.get("Hash"): p for p in man.iter("Pack")}
todo = collections.defaultdict(list)
for f in man.iter("File"):
    if f.get("Name").startswith(want) and not os.path.exists(os.path.join(root, f.get("Name"))):
        todo[blobs[f.get("Hash")].get("PackHash")].append(f)
n = size = 0
for ph, files in todo.items():
    p = packs[ph]
    url = "/".join([man.get("BaseUrl"), p.get("RemotePath"), ph])
    for attempt in range(5):
        try:
            data = gzip.decompress(urllib.request.urlopen(url, timeout=120).read())
            break
        except OSError:
            if attempt == 4:
                raise
            time.sleep(5)
    for f in files:
        b = blobs[f.get("Hash")]
        o = int(b.get("PackOffset"))
        body = data[o:o + int(b.get("Size"))]
        if hashlib.sha1(body).hexdigest() != f.get("Hash"):
            sys.exit("checksum wrong: " + f.get("Name"))
        path = os.path.join(root, f.get("Name"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as out:
            out.write(body)
        if f.get("IsExecutable") == "true":
            os.chmod(path, 0o755)
        n += 1
        size += len(body)
print(f"fetched {n} files that were left out, {size / 1e6:.0f} MB")
