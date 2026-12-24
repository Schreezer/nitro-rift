"""Structures for the harbor's expressway: two steel portals over the road and a floodlight mast.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/HarborLine/build_line.py

  SM_City_Portal_Lights   portal, 24 m between column centres (local Y across the road, +X = direction of travel), 9.6 m clear
  SM_City_Portal_Signs    the same with two lane-arrow boards on the approach side
  SM_City_FloodMast       22 m lattice mast, six lamp heads toward local +X
Base at z 0, slots of the environment_city group. LOD1/LOD2 drop the lattice and the small parts.
"""
import sys
sys.dont_write_bytecode = True
import bpy, math, os
from mathutils import Vector
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "assets-src", "environment", "city", "src"))
import lib_city as L
import common as C
from lib_city import MeshBuilder
OUT = os.path.join(ROOT, "Game", "SourceArt", "HarborLine", "meshes")
FR, MT, PT, WH, CY, MG, AM = "M_Bld_Frame", "M_Bld_Metal", "M_Bld_Paint", "M_Neon_White", "M_Neon_Cyan", "M_Neon_Magenta", "M_Neon_Amber"


def strut(mb, a, b, w, m, h=None):
    """Square bar from a to b."""
    a, b = Vector(a), Vector(b)
    d = (b - a).normalized()
    s = d.cross(Vector((0, 0, 1)))
    s = Vector((1, 0, 0)) if s.length < 1e-3 else s.normalized()
    u = s.cross(d).normalized()
    s, u = s * w / 2, u * (h or w) / 2
    p = [a - s - u, a + s - u, a + s + u, a - s + u]
    q = [v + (b - a) for v in p]
    for i in range(4):
        j = (i + 1) % 4
        f = [p[i], p[j], q[j], q[i]]
        mb.face(f, L.box_uv(f, 2.0), m)
    for f in (list(reversed(p)), q):
        mb.face(f, L.box_uv(f, 2.0), m)


def taper(mb, x, y, z0, z1, a0, a1, m, dy=0.0):
    """Tapered box column: a = (sx, sy) at the bottom / top; dy shifts the top."""
    def ring(z, a, oy):
        return [Vector((x + i * a[0] / 2, y + oy + j * a[1] / 2, z)) for i, j in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    r0, r1 = ring(z0, a0, 0), ring(z1, a1, dy)
    for i in range(4):
        j = (i + 1) % 4
        f = [r0[i], r0[j], r1[j], r1[i]]
        mb.face(f, L.box_uv(f, 2.0), m)
    f = r1
    mb.face(f, L.box_uv(f, 2.0), m)


def portal(name, signs, lod):
    mb = MeshBuilder(name)
    S, H = 12.0, 9.6
    for s in (-1, 1):
        y = s * S
        # H-section column: web and two flanges, leaning in 30 cm, on a plinth
        mb.box((0, y, 0.35), (1.5, 1.3, 0.7), PT)
        if lod < 2:
            mb.box((0, y, 0.73), (1.1, 0.95, 0.06), MT)
        for fx in (-0.42, 0.42):
            taper(mb, fx, y, 0.7, H + 1.35, (0.09, 0.8), (0.09, 0.55), FR, -s * 0.3)
        taper(mb, 0.0, y, 0.7, H + 1.3, (0.8, 0.1), (0.8, 0.1), FR, -s * 0.3)
        if lod == 0:
            for k in range(5):                                     # stiffeners in the web
                z = 1.6 + k * 1.75
                mb.box((0, y - s * 0.3 * (z - 0.7) / (H + 0.6), z), (0.8, 0.5, 0.05), FR, skip_bottom=False)
            for bx in (-0.45, 0.45):
                for by in (-0.38, 0.38):
                    mb.box((bx, y + by, 0.76), (0.07, 0.07, 0.09), MT)
            mb.box((-0.62, y - s * 0.05, 1.95), (0.3, 0.55, 0.9), PT, skip_bottom=False)    # control cabinet
        # light strip on the approach flange
        strut(mb, (-0.49, y - s * 0.07, 2.7), (-0.49, y - s * 0.27, H - 0.6), 0.07, CY if s < 0 else MG)
        # haunch
        strut(mb, (0, y - s * 0.2, H - 1.5), (0, y - s * 1.9, H + 0.05), 0.28, FR, 0.34)
    # cross truss: 2 bottom chords, 2 top chords, lattice
    zb, zt = H + 0.1, H + 1.3
    for x in (-0.42, 0.42):
        strut(mb, (x, -S, zb), (x, S, zb), 0.16, FR)
        strut(mb, (x, -S, zt), (x, S, zt), 0.16, FR)
        if lod < 2:
            n = 14 if lod == 0 else 7
            for i in range(n):
                y0, y1 = -S + 0.4 + (2 * S - 0.8) * i / n, -S + 0.4 + (2 * S - 0.8) * (i + 1) / n
                a, b = (zb, zt) if i % 2 == 0 else (zt, zb)
                strut(mb, (x, y0, a), (x, y1, b), 0.09 if lod == 0 else 0.13, FR)
    if lod == 2:
        mb.box((0, 0, (zb + zt) / 2 - 0.3), (0.5, 2 * S, 0.6), FR, skip_bottom=False)
    # lamps under the truss: four bars of light, housings above
    for y in (-7.8, -2.6, 2.6, 7.8):
        mb.box((0, y, zb - 0.27), (0.5, 2.5, 0.18), PT, skip_bottom=False)
        mb.box((0, y, zb - 0.3), (0.36, 2.3, 0.05), WH, skip_bottom=False)
        if lod == 0:
            for e in (-1.0, 1.0):
                mb.box((0, y + e, zb - 0.09), (0.06, 0.06, 0.2), MT)
    if lod == 0:                                                   # catwalk and rail
        mb.box((0.75, 0, zb + 0.02), (0.5, 2 * S - 1.0, 0.05), MT, skip_bottom=False)
        strut(mb, (1.0, -S + 0.5, zb + 1.05), (1.0, S - 0.5, zb + 1.05), 0.045, MT)
        strut(mb, (1.0, -S + 0.5, zb + 0.55), (1.0, S - 0.5, zb + 0.55), 0.035, MT)
        for i in range(15):
            y = -S + 0.5 + i * (2 * S - 1.0) / 14
            strut(mb, (1.0, y, zb), (1.0, y, zb + 1.05), 0.045, MT)
    if signs:
        for y in (-4.6, 4.6):
            mb.box((-0.72, y, zb + 0.5), (0.24, 5.8, 2.1), FR, skip_bottom=False)
            for z in (zb - 0.42, zb + 1.42):                       # one line of light along the top and the foot of the board
                strut(mb, (-0.86, y - 2.75, z), (-0.86, y + 2.75, z), 0.05, AM, 0.09)
            for k in range(2):                                     # a solid lane arrow per lane: legible from 150 m, whole at any size
                yc = y - 1.4 + k * 2.8
                zc = zb + 0.5
                arrow = [(-0.20, 0.74), (0.20, 0.74), (0.20, -0.06), (0.62, -0.06), (0.0, -0.74), (-0.62, -0.06), (-0.20, -0.06)]
                for tri in ((0, 1, 2, 6), (3, 4, 5)):
                    q = [Vector((-0.855, yc - arrow[i][0], zc + arrow[i][1])) for i in tri]
                    if (q[1] - q[0]).cross(q[2] - q[0]).x > 0:
                        q.reverse()
                    mb.face(q, L.box_uv(q, 2.0), AM)
            if lod == 0:
                for e in (-2.4, 2.4):
                    mb.box((-0.55, y + e, zb + 0.3), (0.2, 0.12, 0.8), MT)
    return mb.finish()


def mast(name, lod):
    mb = MeshBuilder(name)
    H = 21.0
    mb.box((0, 0, 0.4), (2.6, 2.6, 0.8), PT)

    def leg(i, z):
        w = 1.0 - 0.72 * z / H
        return Vector((w * (1, 1, -1, -1)[i], w * (1, -1, -1, 1)[i], 0.8 + z))
    for i in range(4):
        strut(mb, leg(i, 0), leg(i, H), 0.13, FR)
    n = (11, 6, 0)[lod]
    for k in range(n):
        z0, z1 = H * k / n, H * (k + 1) / n
        for i in range(4):
            j = (i + 1) % 4
            strut(mb, leg(i, z0), leg(j, z1), 0.07, FR)
            if lod == 0:
                strut(mb, leg(i, z1), leg(j, z1), 0.06, FR)
    if lod == 2:
        taper(mb, 0, 0, 0.8, H, (0.8, 0.8), (0.25, 0.25), FR)
    mb.box((0, 0, H + 0.75), (1.5, 3.6, 0.1), MT, skip_bottom=False)
    for r in range(2):
        for k in range(3):
            y, z = -1.2 + k * 1.2, H + 1.1 + r * 0.95
            mb.box((0.45, y, z + 0.35), (0.35, 0.95, 0.7), FR, skip_bottom=False)
            q = [Vector((0.64, y - 0.4, z + 0.06)), Vector((0.64, y + 0.4, z + 0.06)), Vector((0.64, y + 0.4, z + 0.64)), Vector((0.64, y - 0.4, z + 0.64))]
            mb.face(q, [(0, 0), (1, 0), (1, 1), (0, 1)], WH)
    for y in (-1.75, 1.75):
        strut(mb, (0.2, y, H + 0.8), (0.2, y, H + 3.0), 0.09, FR)
    strut(mb, (0.2, -1.75, H + 2.95), (0.2, 1.75, H + 2.95), 0.09, FR)
    strut(mb, (0, 0, H + 0.8), (0, 0, H + 4.2), 0.05, MT)
    return mb.finish()


C.reset_scene()
os.makedirs(OUT, exist_ok=True)
for lod in range(3):
    sfx = "" if lod == 0 else "_LOD%d" % lod
    for make in (lambda: portal("SM_City_Portal_Lights" + sfx, False, lod), lambda: portal("SM_City_Portal_Signs" + sfx, True, lod), lambda: mast("SM_City_FloodMast" + sfx, lod)):
        ob = make()
        L.triangulate(ob)
        C.shade_smooth(ob, 25)
        mn, mx = C.bounds([ob])
        print("LINE", ob.name, L.tris(ob), [round(v, 2) for v in mn], [round(v, 2) for v in mx])
        L.export(ob, os.path.join(OUT, ob.name + ".fbx"), [])
print("LINE DONE")
