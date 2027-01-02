#!/usr/bin/env python3
"""Every mesh slot whose imported name differs from its slot name must be in RenamedSlots (ApexAssetRegistry.cpp).

Cooking drops the imported names, so a slot missing from that list shows its old material in packaged games only: the harbor's quay
concrete was a white neon tube there. Reads the .uasset files directly; needs the imported content, not the engine.

Usage: scripts/check_mesh_slots.py [content folder]      (default: Game/Content/NeonApex)
"""
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONTENT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "Game/Content/NeonApex")
CODE = os.path.join(ROOT, "Game/Source/NeonApex/Private/ApexAssetRegistry.cpp")
# Both names lead to the same material, so nothing is lost.
SAME = ((r"M_(Canyon_Rock_Far)", r"MI_W_\1"), (r"M_track_kit_roadside__(\w+)", r"M_\1"))


def name_table(b):
    """The package's names: the longest run of (int32 length, text, NUL, 4-byte hash) in the first few kilobytes."""
    best, start = [], 0x40
    while start < min(len(b), 4096):
        p, out = start, []
        while p + 4 < len(b):
            n = struct.unpack_from("<i", b, p)[0]
            if not 1 < n < 1024 or p + 8 + n > len(b) or b[p + 3 + n]:
                break
            t = b[p + 4:p + 3 + n]
            if any(c < 32 or c > 126 for c in t):
                break
            out.append(t.decode())
            p += 8 + n
        if len(out) > len(best):
            best = out
        start = max(p, start + 1)
    return best


def values(b, names, prop):
    key = struct.pack("<iiii", names.index(prop), 0, names.index("NameProperty"), 0)
    out, i = [], b.find(key)
    while i >= 0:
        index, number = struct.unpack_from("<ii", b, i + 25)
        out.append(names[index] + ("_%d" % (number - 1) if number else ""))
        i = b.find(key, i + 8)
    return out


def main():
    listed = {(m, int(i)): n for m, i, n in re.findall(r'\{ TEXT\("(\w+)"\), (\d+), TEXT\("(\w+)"\) \}', open(CODE).read())}
    found, meshes = {}, 0
    for folder, _, files in os.walk(CONTENT):
        for f in files:
            if not f.endswith(".uasset"):
                continue
            b = open(os.path.join(folder, f), "rb").read()
            if b"ImportedMaterialSlotName\0" not in b or b"NameProperty\0" not in b:
                continue
            names = name_table(b)
            slots, imported = values(b, names, "MaterialSlotName"), values(b, names, "ImportedMaterialSlotName")
            if len(slots) != len(imported):
                sys.exit("cannot read the slots of " + f)
            meshes += 1
            for i, (s, m) in enumerate(zip(slots, imported)):
                if s != m and not any(re.fullmatch(a, s) and re.sub(a, r, s) == m for a, r in SAME):
                    found[(f[:-7], i)] = m
    if not meshes:
        sys.exit("no meshes under " + CONTENT)
    bad = sorted(k for k in set(found) | set(listed) if found.get(k) != listed.get(k))
    for k in bad:
        print("{} slot {}: mesh has {}, code has {}".format(*k, found.get(k), listed.get(k)))
    print("{} meshes, {} renamed slots, {} wrong".format(meshes, len(found), len(bad)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
