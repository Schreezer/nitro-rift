"""Bunch grass for the Solar Canyon verge: SM_Canyon_Grass_{A, B, C}, opaque tapered blades (no alpha cards: at 30 m the masked cards
collapsed into popcorn). UV: V = height along the blade (0 root, 1 tip), U = a random number per blade. One slot,
M_Canyon_GrassBlades. Radius about 0.5 m, pivot = base centre; ApexCanyonKit scales each tuft to its painted footprint.
LOD0-2 are the same mesh; LOD3 (from about 17 m, where a pixel is 2 cm and more) has fewer and wider blades.
Run: Blender -b --factory-startup --python-exit-code 1 --python build_grass.py
"""
import math
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, "/Users/chirag13/development/racing-game/assets-src/environment/canyon/outpost/src")
import olib as L  # noqa: E402
from mathutils import Vector  # noqa: E402
from olib import MB  # noqa: E402

L.MESHES = os.path.join(HERE, "meshes")
GB = "M_Canyon_GrassBlades"


def tuft(seed, n, h0, h1, lean, width, far):
    r = random.Random(seed)
    mb = MB()
    k = int(n * 0.62) if far else n
    for i in range(k):
        a = 2 * math.pi * (i + r.uniform(-0.4, 0.4)) / k + (i % 3) * 0.7
        out = r.random() ** 0.7
        base = Vector((math.cos(a), math.sin(a), 0)) * 0.13 * out
        h = r.uniform(h0, h1) * (1.0 - 0.25 * out)
        d = Vector((math.cos(a), math.sin(a), 0)) * lean * (0.25 + 0.75 * out) * h
        w = width * (2.7 if far else 1.0) * r.uniform(0.75, 1.25)
        t = a + math.pi / 2 + r.uniform(-0.7, 0.7)
        s = Vector((math.cos(t), math.sin(t), 0)) * w / 2
        u = r.random()
        mid = base + d * 0.36 + Vector((0, 0, h * 0.62))
        tip = base + d + Vector((0, 0, h * (1.0 - 0.10 * lean)))
        low = base - Vector((0, 0, 0.05))
        if far:
            mb.face([low - s, low + s, base + d * 0.8 + Vector((0, 0, h * 0.97))], GB, [(u, 0), (u, 0), (u, 1)])
        else:
            mb.face([low - s, low + s, mid + s * 0.8, mid - s * 0.8], GB, [(u, 0), (u, 0), (u, 0.62), (u, 0.62)])
            mb.face([mid - s * 0.8, mid + s * 0.8, tip], GB, [(u, 0.62), (u, 0.62), (u, 1)])
    return mb


KINDS = {"A": (3, 22, 0.42, 0.62, 0.75, 0.020), "B": (8, 24, 0.24, 0.40, 1.25, 0.020), "C": (15, 18, 0.50, 0.85, 0.55, 0.017)}

L.C.reset_scene()
L.decimate_to = lambda ob, target: None
for name, (seed, n, h0, h1, lean, w) in KINDS.items():
    L.build_asset(dict(name="SM_Canyon_Grass_" + name, lods=True, ucx=[], build=lambda lod, a=(seed, n, h0, h1, lean, w): tuft(*a, lod == 3)))
for n in os.listdir(L.MESHES):
    if "LODGroup" in n or n.startswith("."):
        os.remove(os.path.join(L.MESHES, n))
