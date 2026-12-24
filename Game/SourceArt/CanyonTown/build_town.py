"""Adobe town pieces for the Solar Canyon start straight, built with the outpost kit's part library (assets-src, read only) and
its material slots: SM_Canyon_Town_{AdobeHouse, AdobeStore, Motel, Garage, YardWall_6m}. Fronts face -Y (UE +Y), pivot = base centre.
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


def pots(mb, xs, y, lod, seed=3):
    r = random.Random(seed)
    if lod > 1:
        return
    for x in xs:
        h = r.uniform(0.35, 0.6)
        mb.lathe([(h * 0.28, 0), (h * 0.42, h * 0.45), (h * 0.3, h * 0.85), (h * 0.38, h)], B.SEG(12, lod), RU, T((x, y, 0.0)))


def ramada(mb, x0, x1, y0, y1, z, lod, posts=3):
    """Pole porch: posts with corbels, beam, latillas."""
    for i in range(posts):
        x = x0 + 0.2 + (x1 - x0 - 0.4) * i / max(1, posts - 1)
        mb.cyl((x, y0 + 0.15, 0), (x, y0 + 0.15, z - 0.2), 0.1, B.SEG(9, lod), WD)
        if lod < 3:
            mb.box((x - 0.4, y0 + 0.05, z - 0.2), (x + 0.4, y0 + 0.25, z - 0.06), WD, grain='x')
    mb.box((x0 - 0.15, y0 + 0.03, z - 0.06), (x1 + 0.15, y0 + 0.27, z + 0.16), WD, grain='x')
    n = int((x1 - x0) / (0.55 if lod < 2 else 1.4))
    for i in range(n + 1):
        x = x0 + (x1 - x0) * i / n
        mb.box((x - 0.05, y0 - 0.2, z + 0.16), (x + 0.05, y1, z + 0.27), WD)
    if lod < 1:
        m = int((y1 - y0) / 0.14)
        for i in range(m):
            y = y0 - 0.15 + i * 0.14
            mb.box((x0 - 0.2, y, z + 0.27), (x1 + 0.2, y + 0.075, z + 0.32), WD, grain='x')
    else:
        mb.box((x0 - 0.2, y0 - 0.15, z + 0.27), (x1 + 0.2, y1, z + 0.32), WD, grain='x')


def adobe_house(lod):
    mb = MB()
    f1 = [w_(-3.6, 1.0, 1.05, 2.1), op(-1.7, 0.95, 0.35, 2.4), w_(0.2, 1.1, 1.05, 2.1, "win_trailer")]
    volume(mb, -5.0, 1.8, -3.0, 4.0, 3.4, f1, [w_(-0.5, 0.9, 1.2, 2.1)], [], lod)
    door(mb, -1.7, -3.0, 0.35, PT, lod)
    lintels(mb, f1, -3.0, lod)
    shutters(mb, f1[0], -3.0, PT, lod)
    f2 = [w_(3.7, 1.3, 1.0, 2.2)]
    volume(mb, 1.5, 6.0, -1.6, 4.4, 4.4, f2, [], [w_(1.4, 0.9, 1.4, 2.3)], lod, seed=2, par=0.6)
    lintels(mb, f2, -1.6, lod)
    ramada(mb, -4.8, 1.4, -5.4, -3.0, 2.75, lod)
    mb.box((-5.0, -5.5, 0), (1.6, -3.0, 0.14), CO)
    pots(mb, (-4.4, -2.6, 0.9, 4.9), -3.45, lod)
    if lod < 2:
        B.ac_unit(mb, (3.8, 2.0, 4.4), lod=lod)
        mb.cyl((-3.6, 2.6, 3.3), (-3.6, 2.6, 4.9), 0.12, B.SEG(10, lod), RU)
        mb.box((-0.75, -4.0, 0.14), (0.9, -3.55, 0.58), WD, grain='x')
        # firewood under the porch
        r = random.Random(5)
        for i in range(12):
            x, z = -4.7 + (i % 6) * 0.17 + 0.05 * (i // 6), 0.22 + (i // 6) * 0.15
            mb.cyl((x, -3.9 + r.uniform(-0.05, 0.05), z), (x, -3.35, z), 0.075, 6, WD)
    return mb


def adobe_store(lod):
    """Two storeys: shop below, balcony room above."""
    mb = MB()
    f = [w_(-3.4, 2.0, 0.85, 2.45, "win_diner", mullions=[-3.4]), op(-1.2, 1.0, 0.35, 2.5), w_(1.1, 2.0, 0.85, 2.45, "win_diner", mullions=[1.1])]
    volume(mb, -5.0, 3.0, -3.2, 4.2, 3.7, f, [w_(-0.5, 1.1, 1.2, 2.3)], [], lod, frame=PT, vigas=False, step=False, par=0.25)
    door(mb, -1.2, -3.2, 0.35, PR, lod, w=1.0)
    g = [w_(-3.0, 0.95, 4.7, 5.9), op(-1.0, 0.9, 4.0, 6.0), w_(1.0, 0.95, 4.7, 5.9, "win_trailer")]
    volume(mb, -4.4, 2.4, -1.6, 4.0, 6.7, g, [], [], lod, z0=3.7, frame=WD)
    door(mb, -1.0, -1.6, 4.0, PT, lod, w=0.9, h=2.0)
    lintels(mb, g, -1.6, lod)
    # balcony rail on the shop roof
    for x in [-4.9 + 7.8 * i / 6 for i in range(7)]:
        mb.box((x - 0.06, -3.15, 3.9), (x + 0.06, -3.03, 4.95), WD)
    mb.box((-5.0, -3.16, 4.85), (3.0, -3.02, 4.97), WD, grain='x')
    if lod < 2:
        for i in range(39):
            x = -4.85 + i * 0.2
            mb.box((x - 0.018, -3.11, 4.0), (x + 0.018, -3.07, 4.85), WD)
    # lean-to at the side, awning over the shop window, painted board
    volume(mb, 2.8, 6.2, -2.0, 3.6, 2.9, [op(4.5, 2.2, 0.0, 2.35)], [], [], lod, vigas=False, step=False, par=0.3)
    corrugated(mb, 3.45, 5.55, -1.93, -1.88, 0.05, 2.3, RU, lod=max(lod, 1))
    corrugated(mb, -4.9, 2.9, -4.7, -3.2, 2.72, 3.1, RU, lod=lod)
    for x in (-4.75, 2.75):
        mb.beam((x, -4.6, 2.68), (x, -3.2, 1.9), 0.07, 0.07, WD)
    mb.box((-3.6, -3.28, 3.15), (1.6, -3.2, 3.75), WD, grain='x')
    mb.quad((-3.5, -3.285, 3.2), (5.0, 0, 0), (0, 0, 0.5), SG, cell_uvs("shop_sign"))
    if lod < 2:
        mb.box((-2.55, -3.95, 0.35), (-1.95, -3.35, 0.9), WD)
        mb.quad((0.5, -3.09, 1.85), (1.1, 0, 0), (0, 0, 0.45), SG, cell_uvs("open_sign"))
        B.ac_unit(mb, (-3.0, 2.5, 6.7), lod=lod)
    pots(mb, (-4.6, 2.5, 6.0), -3.75, lod, 9)
    mb.box((-5.2, -4.4, 0), (3.2, -3.2, 0.18), CO)
    return mb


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


def yard_wall(lod):
    """6 m of low adobe wall with a worn, wavy top."""
    mb = MB()
    r = random.Random(8)
    n = 12 if lod < 2 else 4
    zs = [1.25 + 0.12 * math.sin(i * 1.7) + r.uniform(-0.05, 0.05) for i in range(n + 1)]
    zs[0] = zs[-1] = 1.28
    for i in range(n):
        a, b = -3 + 6 * i / n, -3 + 6 * (i + 1) / n
        za, zb = zs[i], zs[i + 1]
        pr = [(-0.2, 0.0), (-0.16, 0.9), (-0.09, 1.0), (0.09, 1.0), (0.16, 0.9), (0.2, 0.0)]
        A_ = [Vector((a, y, z * za)) for y, z in pr]
        B_ = [Vector((b, y, z * zb)) for y, z in pr]
        for k in range(5):
            mb.face([A_[k], B_[k], B_[k + 1], A_[k + 1]], ST)
    for x, zt in ((-3, zs[0]), (3, zs[-1])):
        mb.box((x - 0.22, -0.26, 0), (x + 0.22, 0.26, zt + 0.2), ST)
        mb.box((x - 0.26, -0.3, zt + 0.2), (x + 0.26, 0.3, zt + 0.28), CO)
    return mb


SPECS = [
    dict(name="SM_Canyon_Town_AdobeHouse", build=adobe_house, lods=True,
         ucx=[box_pts((-5, -3, 0), (1.8, 4, 3.9)), box_pts((1.5, -1.6, 0), (6, 4.4, 5.0)), box_pts((-4.9, -5.4, 2.6), (1.5, -3, 3.1))]),
    dict(name="SM_Canyon_Town_AdobeStore", build=adobe_store, lods=True,
         ucx=[box_pts((-5, -3.2, 0), (3, 4.2, 4.0)), box_pts((-4.4, -1.6, 4), (2.4, 4, 7.2)), box_pts((2.8, -2, 0), (6.2, 3.6, 3.2))]),
    dict(name="SM_Canyon_Town_Motel", build=motel, lods=True,
         ucx=[box_pts((-13, -2, 0), (13, 4, 3.75)), box_pts((-13.2, -4.4, 2.7), (13.2, -2, 3.2))]),
    dict(name="SM_Canyon_Town_Garage", build=garage, lods=True, ucx=[box_pts((-6.5, -3.5, 0), (6.5, 5.5, 5.9))]),
    dict(name="SM_Canyon_Town_YardWall_6m", build=yard_wall, lods=False, ucx=[box_pts((-3.2, -0.25, 0), (3.2, 0.25, 1.5))]),
]

L.C.reset_scene()
for sp in SPECS:
    L.build_asset(sp)
for n in os.listdir(L.MESHES):
    if "LODGroup" in n or n.startswith("."):
        os.remove(os.path.join(L.MESHES, n))
