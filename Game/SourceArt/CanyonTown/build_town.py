"""Two town pieces for the Solar Canyon start straight, built with the outpost kit's part library (assets-src, read only) and
its material slots: SM_Canyon_Town_{Motel, Garage}. The adobe houses, store and yard walls come from build_adobe.py. Fronts face -Y (UE +Y), pivot = base centre.
Run: Blender -b --factory-startup --python-exit-code 1 --python build_town.py
"""
import math
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = "/Users/chirag13/development/racing-game/assets-src/environment/canyon/outpost/src"
sys.path.insert(0, SRC)
import olib as L  # noqa: E402

L.MESHES = os.path.join(HERE, "meshes")
os.makedirs(L.MESHES, exist_ok=True)
import build_assets as B  # noqa: E402
from build_assets import CO, GV, PC, PR, PT, RU, SG, ST, WD, corrugated, wall  # noqa: E402
from mathutils import Matrix, Vector  # noqa: E402
from olib import MB, box_pts, cell_uvs  # noqa: E402

T, Rz = Matrix.Translation, lambda a: Matrix.Rotation(a, 4, 'Z')


def w_(x, wd, z0, z1, region="win_dark", **k):
    return dict(x0=x - wd / 2, x1=x + wd / 2, z0=z0, z1=z1, region=region, **k)


def volume(mb, x0, x1, y0, y1, H, front=(), left=(), right=(), lod=0, frame=WD, vigas=True, par=0.55, seed=1, z0=0.0, step=True):
    """An adobe box: thick stucco walls with real reveals, rounded-over parapet with a dip, viga ends, canales."""
    t = 0.4
    wall(mb, x0, x1, z0, H, t, ST, front, T((0, y0, 0)), frame_mat=frame, lod=lod)
    wall(mb, x0, x1, z0, H, t, ST, [], T((0, y1, 0)) @ Rz(math.pi) @ T((-(x0 + x1), 0, 0)), lod=lod)
    wall(mb, -(y1 - t), -(y0 + t), z0, H, t, ST, left, T((x0, 0, 0)) @ Rz(-math.pi / 2), frame_mat=frame, lod=lod)
    wall(mb, y0 + t, y1 - t, z0, H, t, ST, right, T((x1, 0, 0)) @ Rz(math.pi / 2), frame_mat=frame, lod=lod)
    mb.box((x0 + 0.1, y0 + 0.1, H - 0.15), (x1 - 0.1, y1 - 0.1, H), ST, skip={"-z"})
    # parapet: a softened cap (two set-back courses), stepped up at the corners
    for (a, b, c, d) in ((x0, x1, y0, y0 + t), (x0, x1, y1 - t, y1), (x0, x0 + t, y0 + t, y1 - t), (x1 - t, x1, y0 + t, y1 - t)):
        mb.box((a, c, H), (b, d, H + par - 0.1), ST, skip={"-z"})
        mb.box((a + 0.05, c + 0.05, H + par - 0.1), (b - 0.05, d - 0.05, H + par), ST)
    if step and lod < 3:
        for sx in (x0, x1 - 1.3):
            mb.box((sx + 0.004, y0 - 0.004, H + par - 0.1), (sx + 1.296, y0 + t, H + par + 0.28), ST)
            mb.box((sx + 0.06, y0 + 0.05, H + par + 0.28), (sx + 1.24, y0 + t - 0.05, H + par + 0.36), ST)
    if vigas and lod < 3:
        n = max(2, int((x1 - x0) / 0.95))
        for i in range(n):
            x = x0 + 0.5 + (x1 - x0 - 1.0) * i / max(1, n - 1)
            mb.cyl((x, y0 + 0.05, H - 0.45), (x, y0 - 0.42, H - 0.45), 0.085, B.SEG(8, lod), WD)
        for x in (x0 + 1.9, x1 - 1.9):                    # canale: roof drain spout
            mb.box((x - 0.12, y0 - 0.5, H + 0.02), (x + 0.12, y0 + 0.05, H + 0.16), GV)
    # weathered base: a splash course of darker plinth and a lean-to buttress on one side
    mb.box((x0 - 0.05, y0 - 0.05, z0), (x1 + 0.05, y1 + 0.05, z0 + 0.35), CO)


def door(mb, x, y0, z0, mat, lod, w=0.95, h=2.15, lintel=True):
    mb.box((x - w / 2, y0 + 0.10, z0), (x + w / 2, y0 + 0.16, z0 + h), mat)
    if lod < 2:
        for k in range(4):
            mb.box((x - w / 2 + 0.05 + k * (w - 0.1) / 4 + 0.01, y0 + 0.075, z0 + 0.1), (x - w / 2 + 0.05 + (k + 1) * (w - 0.1) / 4 - 0.01, y0 + 0.10, z0 + h - 0.1), mat)
        mb.cyl((x + w / 2 - 0.12, y0 + 0.06, z0 + 1.0), (x + w / 2 - 0.12, y0 + 0.02, z0 + 1.0), 0.03, 6, GV)
    if lintel:
        mb.box((x - w / 2 - 0.25, y0 - 0.05, z0 + h), (x + w / 2 + 0.25, y0 + 0.2, z0 + h + 0.2), WD, grain='x')


def op(x, w, z0, z1):
    """An opening that a separate door / shutter fills: dark behind."""
    return dict(x0=x - w / 2, x1=x + w / 2, z0=z0, z1=z1, region="black", recess=0.2, frame=False, sill=False)


def lintels(mb, front, y0, lod):
    if lod > 2:
        return
    for o in front:
        if o["region"] != "black":
            mb.box((o["x0"] - 0.22, y0 - 0.045, o["z1"]), (o["x1"] + 0.22, y0 + 0.12, o["z1"] + 0.16), WD, grain='x')


def shutters(mb, o, y0, mat, lod):
    if lod > 2:
        return
    w = (o["x1"] - o["x0"]) * 0.5
    for x in (o["x0"] - w - 0.04, o["x1"] + 0.04):
        mb.box((x, y0 - 0.06, o["z0"] - 0.03), (x + w, y0 - 0.01, o["z1"] + 0.03), mat)


def motel(lod):
    """Six rooms under one porch roof, 26 m."""
    mb = MB()
    fr = []
    for i in range(6):
        c = -10.6 + i * 4.24
        fr += [op(c - 1.1, 0.95, 0.3, 2.4), w_(c + 0.75, 1.7, 0.95, 2.3, "win_trailer" if i % 3 != 1 else "win_dark", mullions=[c + 0.75])]
    volume(mb, -13.0, 13.0, -2.0, 4.0, 3.3, fr, [], [w_(1.0, 1.0, 1.2, 2.2)], lod, frame=PC, vigas=False, par=0.45)
    for i in range(6):
        c = -10.6 + i * 4.24
        door(mb, c - 1.1, -2.0, 0.3, (PT, PR, PT, PT, PR, PT)[i], lod, lintel=False)
        if lod < 2 and i in (0, 3):
            mb.quad((c - 0.45, -2.01, 1.75), (0.28, 0, 0), (0, 0, 0.28), SG, cell_uvs("mail_num"))
        if lod < 2:
            mb.box((c + 0.35, -2.3, 0.45), (c + 1.15, -1.95, 0.88), GV)               # window AC
            mb.box((c - 0.42, -2.13, 2.2), (c - 0.3, -2.0, 2.36), GV)
    mb.box((-13.0, -4.1, 0), (13.0, -2.0, 0.16), CO)
    for i in range(8):
        x = -12.7 + 25.4 * i / 7
        mb.box((x - 0.07, -3.95, 0.16), (x + 0.07, -3.81, 2.62), PC)
    mb.box((-13.0, -4.0, 2.62), (13.0, -3.76, 2.84), PC, grain='x')
    corrugated(mb, -13.2, 13.2, -4.35, -2.0, 2.84, 3.2, RU, lod=max(lod, 1))
    mb.box((-13.2, -4.4, 2.72), (13.2, -4.34, 2.98), PR, grain='x')
    if lod < 2:
        r = random.Random(4)
        for i in range(4):
            x = r.uniform(-12, 12)
            mb.box((x - 0.25, -3.1, 0.16), (x + 0.25, -2.6, 0.6), PT if i % 2 else PC)
            mb.box((x - 0.25, -2.66, 0.6), (x + 0.25, -2.6, 1.05), PT if i % 2 else PC)
        for x in (-8.0, 1.0, 9.5):
            B.ac_unit(mb, (x, 2.2, 3.3), lod=lod)
    return mb


def garage(lod):
    """Sheet-metal repair shop: two bay doors (one half open), lean-to with drums and tyres."""
    mb = MB()
    W, D, H = 13.0, 9.0, 4.4
    x0, x1, y0, y1 = -W / 2, W / 2, -3.5, D - 3.5
    fr = [op(-3.4, 3.8, 0.0, 3.4), op(1.4, 3.8, 0.0, 3.4), op(5.2, 1.0, 0.0, 2.2)]
    wall(mb, x0, x1, 0, H, 0.2, PC, fr, T((0, y0, 0)), lod=lod)
    wall(mb, x0, x1, 0, H, 0.2, PC, [], T((0, y1, 0)) @ Rz(math.pi), lod=lod)
    for x, s in ((x0, -1), (x1, 1)):
        a, b = (-(y1 - 0.2), -(y0 + 0.2)) if s < 0 else (y0 + 0.2, y1 - 0.2)
        wall(mb, a, b, 0, H, 0.2, RU, [w_((a + b) / 2 - 2, 1.6, 1.6, 2.6), w_((a + b) / 2 + 2, 1.6, 1.6, 2.6)], T((x, 0, 0)) @ Rz(s * math.pi / 2), lod=lod)
    # gable + roof
    ridge = 1.5
    for y in (y0, y1 - 0.2):
        mb.extrude([(x0, 0.0), (x1, 0.0), (0.0, ridge)], 0.0, 0.2, PC, T((0, y, H)))
    corr = MB()
    corrugated(corr, y0 - 0.5, y1 + 0.5, 0.0, W / 2 + 0.5, 0.0, -(ridge) * (W / 2 + 0.5) / (W / 2), RU, lod=max(lod, 1), pitch=0.3, amp=0.04)
    mb.append(corr, T((0, 0, H + ridge + 0.05)) @ Matrix(((0, 1, 0, 0), (1, 0, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1))))
    mb.append(corr, T((0, 0, H + ridge + 0.05)) @ Matrix(((0, -1, 0, 0), (1, 0, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1))))
    # bay doors: slatted roller, one shut, one 60 % up; the lit inside shows under it
    for c, zb in ((-3.4, 0.0), (1.4, 2.0)):
        n = 17 if lod < 2 else 5
        for i in range(n):
            z = zb + (3.4 - zb) * i / n
            mb.box((c - 1.9, y0 + 0.1, z), (c + 1.9, y0 + 0.14, z + (3.4 - zb) / n - 0.02), GV)
    mb.quad((-0.5, y0 + 0.19, 0.0), (3.8, 0, 0), (0, 0, 2.0), SG, cell_uvs("win_diner"))
    door(mb, 5.2, y0, 0.0, PR, lod, w=1.0, h=2.2, lintel=False)
    mb.box((-4.4, y0 - 0.14, 3.55), (2.6, y0 - 0.04, 4.35), PR)
    mb.quad((-4.3, y0 - 0.145, 3.6), (6.8, 0, 0), (0, 0, 0.7), SG, cell_uvs("fuel_band"))
    mb.box((x0 - 0.3, y0 - 3.0, 0), (x1 + 0.3, y0, 0.08), CO)
    if lod < 2:
        for i in range(3):
            for k in range(3 - i):
                t = MB()
                t.lathe([(0.2, 0), (0.34, 0.02), (0.36, 0.1), (0.34, 0.2), (0.2, 0.22), (0.19, 0.11)], 12, B.RB)
                mb.append(t, T((-6.0 + k * 0.75 + i * 0.37, y0 - 0.9, 0.08 + i * 0.23)))
        d = B.drum(lod)
        for x, y in ((6.1, -0.8), (5.45, -1.1), (5.9, -1.6)):
            mb.append(d, T((x, y0 + y, 0.08)))
        for x in (-3.4, 1.4):
            B.lamp_gooseneck(mb, (x, y0, 4.0), arm=0.6, lod=lod)
    return mb


SPECS = [
    dict(name="SM_Canyon_Town_Motel", build=motel, lods=True,
         ucx=[box_pts((-13, -2, 0), (13, 4, 3.75)), box_pts((-13.2, -4.4, 2.7), (13.2, -2, 3.2))]),
    dict(name="SM_Canyon_Town_Garage", build=garage, lods=True, ucx=[box_pts((-6.5, -3.5, 0), (6.5, 5.5, 5.9))]),
]

L.C.reset_scene()
for sp in SPECS:
    L.build_asset(sp)
for n in os.listdir(L.MESHES):
    if "LODGroup" in n or n.startswith("."):
        os.remove(os.path.join(L.MESHES, n))
