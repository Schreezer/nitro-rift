#!/usr/bin/env python3
"""Unreal's licence (section 7) treats a product that links code from the engine's Developer or Editor folders as an "Engine
Product", with extra duties before it may be shared. That counts for Engine/Source and Engine/Plugins alike. Read the linker's own list of inputs and stop if any is in there.

  check_modules.py <engine dir> <project dir>      exit 0: none, 3: some (names are printed), 2: could not tell
"""
import os, re, sys

engine, project = map(os.path.abspath, sys.argv[1:3])
rsp = []
for root in (project, os.path.join(engine, "Engine")):
    for d, _, files in os.walk(os.path.join(root, "Intermediate", "Build", "Linux")):
        rsp += [os.path.join(d, f) for f in files if re.match(r"NeonApex-Linux-Shipping.*\.(rsp|response)$", f)]
if not rsp:
    print("no linker response file found")
    sys.exit(2)
linked, others = set(), set()
for p in rsp:
    text = open(p, errors="replace").read()
    for obj in re.findall(r'[^\s"]+\.(?:o|a|so)\b', text):
        g = re.search(r"/Shipping/([^/]+)/[^/]+\.o$", obj)
        # the linker runs in Engine/Source, and paths may be relative to it
        (linked if g else others).add(g.group(1) if g else os.path.normpath(os.path.join(engine, "Engine", "Source", obj)))

where = {}
for base, _, files in os.walk(os.path.join(engine, "Engine")):
    if "/Intermediate" in base or "/Binaries" in base:
        continue
    for f in files:
        if f.lower().endswith(".build.cs"):
            where.setdefault(f[:-9].lower(), os.path.relpath(base, engine))
            short = re.search(r'ShortName\s*=\s*"([^"]+)"', open(os.path.join(base, f), errors="replace").read())
            if short:
                where.setdefault(short.group(1).lower(), os.path.relpath(base, engine))
bad = {m: where[m.lower()] for m in linked if re.search(r"(^|/)(Developer|Editor)(/|$)", where.get(m.lower(), ""))}
unknown = sorted(m for m in linked if m.lower() not in where and m != "NeonApex")
libs = sorted(o for o in others if re.search(r"/Engine/(Source|Plugins)/(Developer|Editor)/", o))
print(f"{len(linked)} modules linked from {len(rsp)} list(s), {len(others)} libraries; not matched to a folder: {unknown}")
if len(linked) < 50:
    print("too few modules: the list was not read right"); sys.exit(2)
if unknown:
    print("::error::cannot place these modules:", ", ".join(unknown)); sys.exit(2)
for m, p in sorted(bad.items()):
    print("::error::linked from a Developer or Editor folder:", m, p)
for o in libs:
    print("::error::library from a Developer or Editor folder:", os.path.relpath(o, engine) if o.startswith(engine) else o)
if bad or libs:
    sys.exit(3)
print("::notice::no module or library from the engine's Developer or Editor folders is linked")
