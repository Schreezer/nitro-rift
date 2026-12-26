#!/usr/bin/env python3
"""Which materials did not compile, and why? Reads the cook log. Unreal ships a grey stand-in for them and carries on.

  material_errors.py <log>     exit 0: none, 1: some
Prints each different error once, with how many materials have it. The text is about the game's own materials.
"""
import collections, re, sys

lines = open(sys.argv[1], errors="replace").read().splitlines()
strip = lambda s: re.sub(r"^(\[[^\]]*\])*|^LogInit: Display: ", "", s)
failed, why, i = {}, collections.defaultdict(set), 0
while i < len(lines):
    if "Failed to compile Material" not in lines[i]:
        i += 1
        continue
    g = re.search(r"/Content/(\S+?)\.u(asset|map)|(/Game/\S+?)[.:]", lines[i])
    name = (g.group(1) or g.group(3)) if g else lines[i][:160]
    i += 1
    found = []
    while i < len(lines) and len(found) < 12 and "Failed to compile Material" not in lines[i]:
        t = strip(strip(lines[i])).strip()
        if re.match(r"Log(?!Material|ShaderCompilers|Init)[A-Za-z]+:", t) or not re.search(r"\(Node|[Ee]rror|Missing|requires|Failed|undeclared|invalid", t):
            break
        found.append(re.sub(r"^Log\w+: (Warning|Error|Display): ", "", t))
        i += 1
    failed.setdefault(name, []).extend(found)
for name, found in failed.items():
    for t in found or ["(no reason in the log)"]:
        key = re.sub(r"/home/runner/\S+/", "", t)
        why[key[:260]].add(name)
if not failed:
    print("materials: every one compiled")
    sys.exit(0)
print(f"{len(failed)} materials did not compile; {len(why)} different errors:")
for t, names in sorted(why.items(), key=lambda x: -len(x[1]))[:45]:
    print(f"  [{len(names)}] {t}   e.g. {sorted(names)[0].split('/')[-1]}")
print("  all:", " ".join(sorted(n.split("/")[-1] for n in failed))[:3500])
sys.exit(1)
