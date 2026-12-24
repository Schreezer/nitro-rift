"""Sixteen lit shop interiors for the harbor's shopfront back walls, rendered into a 4 x 4 atlas (T_City_ShopRooms_E.png, 2048).

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/HarborShops/build_rooms.py

Each cell is a 4.4 x 4.4 m opening seen square-on from the street. All shapes are built here; no downloads.
"""
import sys
sys.dont_write_bytecode = True
import bpy, math, os, random
from mathutils import Vector
HERE = os.path.dirname(os.path.abspath(__file__))
TMP = os.environ.get("SHOP_ROOMS_TMP", "/Volumes/Codex Storage/Build Scratch/nitro-shoprooms")
os.makedirs(TMP, exist_ok=True)
S, D = 4.4, 3.6
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
MATS = {}


def mat(c, em=0.0, rough=0.7, metal=0.0):
    k = (tuple(c), em, rough, metal)
    if k in MATS:
        return MATS[k]
    m = bpy.data.materials.new("m%d" % len(MATS))
    m.use_nodes = True
    b = next(n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
    b.inputs["Base Color"].default_value = (*c, 1)
    b.inputs["Roughness"].default_value = rough
    b.inputs["Metallic"].default_value = metal
    if em:
        b.inputs["Emission Color"].default_value = (*c, 1)
        b.inputs["Emission Strength"].default_value = em
    MATS[k] = m
    return m


def box(x, y, z, sx, sy, sz, m, rz=0.0):
    """Centre x, y; bottom z."""
    v = [(a * sx / 2, b * sy / 2, c) for a in (-1, 1) for b in (-1, 1) for c in (0, sz)]
    f = [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)]
    me = bpy.data.meshes.new("b")
    me.from_pydata(v, [], f)
    me.materials.append(m)
    o = bpy.data.objects.new("b", me)
    o.location = (x, y, z)
    o.rotation_euler = (0, 0, rz)
    sc.collection.objects.link(o)
    return o


def cyl(x, y, z, r, h, m, r2=None, seg=20, axis="z"):
    r2 = r if r2 is None else r2
    v = [(r * math.cos(2 * math.pi * i / seg), r * math.sin(2 * math.pi * i / seg), 0) for i in range(seg)]
    v += [(r2 * math.cos(2 * math.pi * i / seg), r2 * math.sin(2 * math.pi * i / seg), h) for i in range(seg)]
    f = [(i, (i + 1) % seg, seg + (i + 1) % seg, seg + i) for i in range(seg)] + [tuple(range(seg - 1, -1, -1)), tuple(range(seg, 2 * seg))]
    me = bpy.data.meshes.new("c")
    me.from_pydata(v, [], f)
    me.materials.append(m)
    o = bpy.data.objects.new("c", me)
    o.location = (x, y, z)
    if axis == "y":
        o.rotation_euler = (math.pi / 2, 0, 0)
    sc.collection.objects.link(o)
    return o


def ball(x, y, z, r, m, sz=1.0):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=18, ring_count=10, radius=r, location=(x, y, z))
    o = bpy.context.object
    o.scale.z = sz
    o.data.materials.append(m)
    bpy.ops.object.shade_smooth()
    return o


def lamp(x, y, z, sx, sy, power, col=(1, 0.86, 0.68)):
    l = bpy.data.lights.new("a", "AREA")
    l.shape = "RECTANGLE"
    l.size, l.size_y, l.energy, l.color = sx, sy, power, col
    o = bpy.data.objects.new("a", l)
    o.location = (x, y, z)
    sc.collection.objects.link(o)


def person(x, y, shirt, trousers, hair, seat=0.0, rz=0.0, h=1.72):
    k = h / 1.72
    skin = mat(random.choice([(0.55, 0.34, 0.24), (0.35, 0.2, 0.13), (0.68, 0.46, 0.34)]))
    t, s = mat(trousers), mat(shirt)
    if not seat:
        for d in (-0.09, 0.09):
            cyl(x + d, y, 0, 0.065 * k, 0.86 * k, t, 0.085 * k)
        b = 0.84 * k
    else:
        b = seat
        cyl(x - 0.09, y - 0.2, b - 0.45, 0.06, 0.5, t)
        cyl(x + 0.09, y - 0.2, b - 0.45, 0.06, 0.5, t)
    o = cyl(x, y, b, 0.155 * k, 0.6 * k, s, 0.2 * k)
    o.scale.y = 0.62
    for d in (-1, 1):
        a = cyl(x + d * 0.235 * k, y, b + 0.02, 0.045 * k, 0.55 * k, s, 0.055 * k)
        a.rotation_euler = (random.uniform(-0.5, 0.1), d * -0.08, 0)
    cyl(x, y, b + 0.58 * k, 0.055 * k, 0.12 * k, skin)
    ball(x, y, b + 0.79 * k, 0.108 * k, skin, 1.2)
    ball(x, y + 0.02, b + 0.83 * k, 0.116 * k, mat(hair), 1.05)


def shell(wall, floor, ceil=(0.4, 0.4, 0.4), back=None, wains=None):
    box(S / 2, D / 2, -0.1, S + 0.4, D + 0.4, 0.1, mat(floor, rough=0.35))
    box(S / 2, D / 2, S, S + 0.4, D + 0.4, 0.1, mat(ceil))
    box(-0.1, D / 2, 0, 0.2, D, S, mat(wall))
    box(S + 0.1, D / 2, 0, 0.2, D, S, mat(wall))
    box(S / 2, D + 0.1, 0, S + 0.4, 0.2, S, mat(back or wall))
    if wains:
        box(S / 2, D - 0.02, 0, S, 0.05, 1.1, mat(wains))
        for x in (0.02, S - 0.02):
            box(x, D / 2, 0, 0.05, D, 1.1, mat(wains))


def tubes(n, col=(1, 0.98, 0.95), p=70, y0=0.6, y1=3.0):
    for i in range(n):
        y = y0 + (y1 - y0) * i / max(n - 1, 1)
        box(S / 2, y, S - 0.09, 3.0, 0.1, 0.06, mat(col, 9.0))
        lamp(S / 2, y, S - 0.14, 3.0, 0.15, p, col)


def pend(x, y, z, col=(1, 0.75, 0.42), r=0.16, p=26, shade=None):
    cyl(x, y, z, 0.008, S - z, mat((0.02, 0.02, 0.02)))
    ball(x, y, z, r * 0.55, mat(col, 14.0))
    if shade:
        cyl(x, y, z + 0.02, r * 1.5, r * 1.1, mat(shade), r * 0.35)
    lamp(x, y, z - r, 0.3, 0.3, p, col)


def goods(x0, x1, y, z, h, dens=1.0, pal=None, depth=0.18, wmin=0.05, wmax=0.16):
    x = x0
    pal = pal or [(0.7, 0.08, 0.06), (0.85, 0.55, 0.05), (0.05, 0.35, 0.55), (0.1, 0.45, 0.15), (0.8, 0.78, 0.7), (0.45, 0.08, 0.4), (0.9, 0.3, 0.1)]
    while x < x1 - wmin:
        w = min(random.uniform(wmin, wmax), x1 - x)
        if random.random() < dens:
            box(x + w / 2, y, z, w * 0.92, depth, h * random.uniform(0.6, 1.0), mat(random.choice(pal), rough=0.5))
        x += w


def shelf(x0, x1, y, z0, z1, n, m, depth=0.3, h=0.8, **k):
    box((x0 + x1) / 2, y + depth / 2, z0, x1 - x0, 0.03, z1 - z0, m)
    for x in (x0, x1):
        box(x, y, z0, 0.04, depth, z1 - z0, m)
    st = (z1 - z0) / n
    for i in range(n + 1):
        box((x0 + x1) / 2, y, z0 + i * st, x1 - x0, depth, 0.03, m)
        if i < n:
            goods(x0 + 0.04, x1 - 0.04, y - 0.02, z0 + i * st + 0.03, st * h, depth=depth * 0.6, **k)


WOOD, DKWOOD, WHITE, BLACK, STEEL = (0.33, 0.17, 0.07), (0.1, 0.045, 0.02), (0.75, 0.74, 0.7), (0.02, 0.02, 0.022), (0.5, 0.5, 0.52)
BOOKS = [(0.4, 0.05, 0.04), (0.08, 0.16, 0.32), (0.5, 0.4, 0.2), (0.07, 0.22, 0.12), (0.7, 0.62, 0.45), (0.25, 0.1, 0.25), (0.6, 0.25, 0.05)]


def r_books():
    shell((0.4, 0.3, 0.2), (0.22, 0.11, 0.05), wains=DKWOOD)
    for i in range(3):
        shelf(0.15 + i * 1.4, 1.45 + i * 1.4, D - 0.25, 0, 3.4, 8, mat(DKWOOD), pal=BOOKS, wmin=0.025, wmax=0.06, dens=0.93)
    for x in (0.9, 3.5):
        box(x, 1.5, 0, 1.0, 0.7, 0.75, mat(WOOD))
        goods(x - 0.42, x + 0.42, 1.5, 0.75, 0.16, pal=BOOKS, depth=0.5, wmin=0.12, wmax=0.2)
    for x in (0.9, 2.2, 3.5):
        pend(x, 1.6, 2.7, shade=(0.05, 0.12, 0.08), p=55)
    person(2.3, 2.5, (0.3, 0.32, 0.4), (0.05, 0.05, 0.08), (0.03, 0.02, 0.01), rz=0.4)


def r_records():
    shell((0.05, 0.04, 0.09), (0.08, 0.06, 0.06), ceil=(0.04, 0.03, 0.05))
    for r in range(3):
        for i in range(8):
            c = random.choice([(0.8, 0.15, 0.1), (0.9, 0.7, 0.2), (0.1, 0.5, 0.6), (0.7, 0.7, 0.7), (0.5, 0.1, 0.5), (0.1, 0.15, 0.4)])
            box(0.45 + i * 0.5, D - 0.05, 1.7 + r * 0.55, 0.42, 0.03, 0.42, mat(c, 0.12))
            cyl(0.45 + i * 0.5, D - 0.07, 1.91 + r * 0.55, 0.12, 0.01, mat(random.choice([(0.9, 0.85, 0.7), (0.05, 0.05, 0.05), (0.9, 0.3, 0.2)]), 0.1), axis="y")
    for y in (1.1, 2.5):
        for x in (0.9, 2.2, 3.5):
            box(x, y, 0, 1.1, 0.7, 0.8, mat(WOOD))
            goods(x - 0.5, x + 0.5, y, 0.72, 0.36, depth=0.6, wmin=0.02, wmax=0.04, dens=0.95)
    box(S / 2, D - 0.1, 3.65, 3.4, 0.04, 0.05, mat((0.6, 0.12, 1.0), 25.0))
    for x in (0.8, 2.2, 3.6):
        lamp(x, 1.8, 4.1, 0.3, 0.3, 60, (1, 0.7, 0.6))
    person(1.6, 1.8, (0.45, 0.1, 0.08), (0.05, 0.06, 0.1), (0.02, 0.01, 0.01))
    person(3.0, 3.0, (0.1, 0.1, 0.1), (0.05, 0.05, 0.05), (0.3, 0.15, 0.05))


def r_ramen():
    shell((0.24, 0.07, 0.04), (0.06, 0.04, 0.035), ceil=(0.05, 0.03, 0.02), wains=DKWOOD)
    box(S / 2, 1.9, 0, S - 0.2, 0.5, 1.05, mat(WOOD))
    box(S / 2, 1.85, 1.05, S - 0.1, 0.65, 0.06, mat((0.4, 0.2, 0.08), rough=0.3))
    for i in range(6):
        x = 0.45 + i * 0.7
        cyl(x, 1.2, 0, 0.03, 0.7, mat(STEEL, metal=1.0, rough=0.3))
        cyl(x, 1.2, 0.7, 0.17, 0.07, mat((0.5, 0.04, 0.03)))
        cyl(x, 1.75, 1.11, 0.07, 0.09, mat(WHITE), 0.12)
    for i in range(7):    # menu strips and a cloth over the pass
        box(0.4 + i * 0.6, D - 0.03, 2.5, 0.22, 0.02, 0.75, mat((0.85, 0.75, 0.5), 0.25))
    for i in range(5):
        box(0.5 + i * 0.85, 2.1, 3.0, 0.8, 0.02, 0.6, mat((0.05, 0.1, 0.25)))
    shelf(0.3, 4.1, D - 0.2, 1.3, 2.3, 2, mat(DKWOOD), wmin=0.08, wmax=0.14)
    for x in (0.8, 1.75, 2.7, 3.65):
        ball(x, 1.75, 2.75, 0.17, mat((1.0, 0.25, 0.08), 3.0), 1.25)
        lamp(x, 1.7, 2.5, 0.3, 0.3, 45, (1, 0.6, 0.3))
    person(1.15, 1.2, (0.12, 0.14, 0.2), (0.03, 0.03, 0.04), (0.02, 0.02, 0.02), seat=0.78)
    person(2.55, 1.2, (0.4, 0.4, 0.42), (0.03, 0.03, 0.04), (0.05, 0.03, 0.02), seat=0.78)
    person(3.0, 2.8, (0.8, 0.8, 0.78), (0.8, 0.8, 0.78), (0.8, 0.8, 0.78))


def r_laundry():
    shell((0.55, 0.72, 0.68), (0.5, 0.52, 0.5), ceil=(0.7, 0.72, 0.72))
    for r in range(2):
        for i in range(5):
            x, z = 0.5 + i * 0.85, r * 1.15
            box(x, D - 0.4, z, 0.8, 0.8, 1.1, mat((0.72, 0.74, 0.75), rough=0.3))
            cyl(x, D - 0.8, z + 0.5, 0.27, 0.05, mat(STEEL, metal=1.0, rough=0.2), axis="y")
            cyl(x, D - 0.86, z + 0.5, 0.2, 0.02, mat(random.choice([(0.05, 0.08, 0.12), (0.3, 0.06, 0.05), (0.08, 0.12, 0.3)]), 0.05, rough=0.1), axis="y")
            box(x, D - 0.81, z + 0.92, 0.6, 0.02, 0.1, mat((0.1, 0.6, 0.6), 0.8))
    box(S / 2, 1.3, 0.35, 2.6, 0.5, 0.08, mat((0.9, 0.35, 0.1)))
    for x in (1.0, 3.4):
        box(x, 1.3, 0, 0.06, 0.45, 0.35, mat(STEEL))
    tubes(3, p=55)
    person(1.4, 1.35, (0.5, 0.42, 0.1), (0.08, 0.1, 0.2), (0.04, 0.02, 0.01), seat=0.45)
    person(3.4, 2.4, (0.55, 0.55, 0.6), (0.05, 0.05, 0.06), (0.02, 0.02, 0.02))


def r_barber():
    shell((0.12, 0.2, 0.19), (0.35, 0.35, 0.33), wains=(0.25, 0.27, 0.27))
    for i in range(3):
        x = 0.8 + i * 1.4
        box(x, D - 0.05, 1.2, 1.0, 0.03, 1.5, mat((0.55, 0.6, 0.62), 0.25, rough=0.05))
        for d in (-0.56, 0.56):
            for k in range(4):
                ball(x + d, D - 0.1, 1.35 + k * 0.4, 0.05, mat((1, 0.85, 0.6), 14.0))
        box(x, D - 0.25, 0.95, 1.0, 0.35, 0.06, mat(WOOD))
        goods(x - 0.4, x + 0.4, D - 0.25, 1.01, 0.2, depth=0.08, dens=0.7, wmin=0.05, wmax=0.09)
        cyl(x, 2.2, 0, 0.22, 0.06, mat(STEEL, metal=1.0))
        cyl(x, 2.2, 0, 0.05, 0.5, mat(STEEL, metal=1.0))
        box(x, 2.2, 0.5, 0.55, 0.55, 0.14, mat((0.35, 0.04, 0.03), rough=0.35))
        box(x, 1.95, 0.6, 0.55, 0.1, 0.75, mat((0.35, 0.04, 0.03), rough=0.35))
        lamp(x, 2.4, 4.0, 0.5, 0.5, 55)
    person(0.8, 2.25, (0.7, 0.7, 0.72), (0.05, 0.05, 0.05), (0.1, 0.05, 0.02), seat=0.66)
    person(1.35, 2.3, (0.05, 0.05, 0.06), (0.04, 0.04, 0.05), (0.02, 0.02, 0.02))


def r_arcade():
    shell((0.03, 0.03, 0.07), (0.04, 0.02, 0.07), ceil=(0.02, 0.02, 0.04))
    cols = [(1, 0.1, 0.7), (0.1, 0.9, 1), (1, 0.6, 0.05), (0.5, 0.2, 1), (0.2, 1, 0.4), (1, 0.15, 0.1)]
    for i in range(6):
        x = 0.42 + i * 0.72
        c = cols[i]
        box(x, D - 0.4, 0, 0.62, 0.7, 1.9, mat((0.04, 0.04, 0.06)))
        box(x, D - 0.76, 1.05, 0.5, 0.03, 0.45, mat(tuple(v * 0.7 + 0.1 for v in c), 2.6))
        box(x, D - 0.78, 1.62, 0.58, 0.04, 0.2, mat(c, 5.0))
        box(x, D - 0.88, 0.85, 0.56, 0.28, 0.08, mat((0.15, 0.15, 0.18)))
        lamp(x, D - 1.0, 1.4, 0.4, 0.3, 9, c)
    for z, c in ((3.4, (1, 0.1, 0.7)), (3.6, (0.1, 0.9, 1))):
        box(S / 2, D - 0.05, z, 3.8, 0.04, 0.05, mat(c, 22.0))
    lamp(S / 2, 1.6, 4.2, 2.5, 1.5, 30, (0.5, 0.35, 1))
    for x, c in ((1.15, (0.3, 0.05, 0.05)), (3.3, (0.08, 0.1, 0.12))):
        person(x, 2.35, c, (0.03, 0.03, 0.05), (0.02, 0.01, 0.01))


def r_mart():
    shell((0.7, 0.72, 0.7), (0.6, 0.6, 0.58), ceil=(0.75, 0.76, 0.75))
    for i in range(4):
        x = 0.6 + i * 1.07
        box(x, D - 0.3, 0, 1.0, 0.55, 2.5, mat((0.1, 0.1, 0.12)))
        box(x, D - 0.54, 0.15, 0.9, 0.02, 2.1, mat((0.55, 0.75, 0.85), 1.1))
        for k in range(5):
            goods(x - 0.42, x + 0.42, D - 0.6, 0.2 + k * 0.42, 0.33, depth=0.06, wmin=0.06, wmax=0.1)
    for x in (1.1, 3.3):
        shelf(x - 0.75, x + 0.75, 1.7, 0, 1.5, 4, mat(WHITE), depth=0.4)
    tubes(3, p=60)
    person(2.2, 2.2, (0.1, 0.3, 0.5), (0.1, 0.1, 0.12), (0.03, 0.02, 0.02))


def r_bar():
    shell((0.08, 0.05, 0.05), (0.07, 0.04, 0.03), ceil=(0.03, 0.02, 0.02))
    box(S / 2, D - 0.06, 1.2, 3.6, 0.03, 1.7, mat((1.0, 0.62, 0.25), 0.55))
    for k in range(3):
        box(S / 2, D - 0.2, 1.25 + k * 0.55, 3.6, 0.22, 0.03, mat(DKWOOD))
        for i in range(26):
            if random.random() < 0.88:
                x = 0.5 + i * 0.136
                c = random.choice([(0.5, 0.2, 0.03), (0.1, 0.35, 0.12), (0.6, 0.6, 0.55), (0.1, 0.15, 0.4), (0.45, 0.05, 0.05)])
                cyl(x, D - 0.2, 1.28 + k * 0.55, 0.036, 0.22, mat(c, 0.35, rough=0.1))
                cyl(x, D - 0.2, 1.5 + k * 0.55, 0.013, 0.09, mat(c, 0.2))
    box(S / 2, 2.0, 0, S - 0.5, 0.5, 1.05, mat((0.12, 0.05, 0.03)))
    box(S / 2, 1.95, 1.05, S - 0.4, 0.62, 0.06, mat((0.2, 0.08, 0.04), rough=0.15))
    for i in range(5):
        x = 0.7 + i * 0.75
        cyl(x, 1.35, 0, 0.025, 0.74, mat(STEEL, metal=1))
        cyl(x, 1.35, 0.74, 0.17, 0.06, mat((0.05, 0.05, 0.05)))
    for x in (1.0, 2.2, 3.4):
        pend(x, 1.95, 2.6, r=0.13, p=26, shade=(0.35, 0.18, 0.04))
    person(1.45, 1.35, (0.25, 0.05, 0.08), (0.03, 0.03, 0.03), (0.15, 0.06, 0.02), seat=0.8)
    person(2.2, 1.35, (0.05, 0.06, 0.09), (0.03, 0.03, 0.03), (0.02, 0.02, 0.02), seat=0.8)
    person(2.95, 2.7, (0.6, 0.6, 0.6), (0.03, 0.03, 0.03), (0.02, 0.02, 0.02))


def r_flowers():
    shell((0.32, 0.38, 0.3), (0.3, 0.28, 0.24), wains=(0.12, 0.2, 0.14))
    pal = [(0.8, 0.1, 0.25), (0.95, 0.6, 0.1), (0.9, 0.85, 0.8), (0.55, 0.15, 0.6), (0.95, 0.35, 0.4), (0.9, 0.8, 0.15)]
    for tier in range(3):
        y, z = 1.7 + tier * 0.6, tier * 0.5
        if tier:
            box(S / 2, y, 0, S - 0.5, 0.5, z, mat(WOOD))
        for i in range(8):
            x = 0.5 + i * 0.49
            cyl(x, y, z, 0.1, 0.28, mat((0.35, 0.36, 0.37), metal=0.8, rough=0.4), 0.13)
            c = random.choice(pal)
            for k in range(16):
                a, r = random.random() * 6.28, random.random() * 0.2
                hh = z + 0.5 + random.random() * 0.22 - r * 0.4
                cyl(x + r * 0.5 * math.cos(a), y + r * 0.5 * math.sin(a), z + 0.2, 0.006, hh - z - 0.2, mat((0.08, 0.25, 0.06)), seg=5)
                ball(x + r * math.cos(a), y + r * math.sin(a), hh, 0.045, mat(c if k % 4 else (0.1, 0.3, 0.08)))
    for i in range(6):
        ball(0.5 + i * 0.7, D - 0.3, 3.3 + 0.15 * (i % 2), 0.26, mat((0.05, 0.18, 0.05)), 0.8)
    for x in (0.9, 2.2, 3.5):
        pend(x, 1.5, 3.0, p=60, shade=(0.7, 0.68, 0.6))
    person(3.4, 1.0, (0.12, 0.3, 0.2), (0.1, 0.12, 0.2), (0.25, 0.1, 0.03))


def r_clinic():
    shell((0.72, 0.78, 0.8), (0.55, 0.58, 0.6), ceil=(0.8, 0.8, 0.8), back=(0.6, 0.72, 0.76))
    shelf(0.2, 2.0, D - 0.2, 0.9, 3.0, 5, mat(WHITE), pal=[(0.8, 0.8, 0.8), (0.3, 0.6, 0.7), (0.85, 0.5, 0.2), (0.2, 0.5, 0.3)], wmin=0.04, wmax=0.1)
    shelf(2.4, 4.2, D - 0.2, 0.9, 3.0, 5, mat(WHITE), pal=[(0.8, 0.8, 0.8), (0.3, 0.6, 0.7), (0.7, 0.2, 0.2)], wmin=0.04, wmax=0.1)
    box(S / 2, D - 0.06, 3.25, 0.18, 0.05, 0.6, mat((0.1, 0.9, 0.45), 8.0))
    box(S / 2, D - 0.06, 3.46, 0.6, 0.05, 0.18, mat((0.1, 0.9, 0.45), 8.0))
    box(S / 2, 2.2, 0, 3.0, 0.6, 1.0, mat(WHITE, rough=0.3))
    box(S / 2, 1.89, 0.5, 3.0, 0.02, 0.1, mat((0.1, 0.55, 0.5), 0.5))
    box(3.2, 2.1, 1.0, 0.4, 0.05, 0.3, mat(BLACK))
    tubes(3, (0.92, 0.98, 1), 55)
    person(1.8, 2.75, (0.82, 0.84, 0.86), (0.6, 0.62, 0.64), (0.04, 0.02, 0.01))


def r_tools():
    shell((0.35, 0.33, 0.3), (0.2, 0.2, 0.2), back=(0.5, 0.36, 0.2))
    for r in range(4):
        for i in range(13):
            if random.random() < 0.85:
                x, z = 0.4 + i * 0.3, 1.5 + r * 0.55
                c = random.choice([(0.7, 0.1, 0.04), (0.05, 0.05, 0.06), (0.75, 0.5, 0.05), STEEL])
                box(x, D - 0.05, z, 0.05, 0.04, 0.3, mat(c, metal=0.3, rough=0.4))
                box(x, D - 0.05, z + 0.3, random.uniform(0.08, 0.2), 0.05, 0.06, mat(STEEL, metal=0.9, rough=0.3))
    box(S / 2, D - 0.45, 0, 3.9, 0.7, 0.95, mat((0.45, 0.06, 0.04), rough=0.4))
    box(S / 2, D - 0.45, 0.95, 4.0, 0.75, 0.06, mat(WOOD))
    for i in range(6):
        box(0.55 + i * 0.66, D - 0.81, 0.15, 0.58, 0.02, 0.3, mat((0.3, 0.04, 0.03)))
        box(0.55 + i * 0.66, D - 0.81, 0.52, 0.58, 0.02, 0.3, mat((0.3, 0.04, 0.03)))
    for i in range(3):       # stacked tyres
        for k in range(4):
            cyl(0.6 + i * 0.75, 1.3, k * 0.2, 0.32, 0.18, mat((0.02, 0.02, 0.02), rough=0.8))
    tubes(2, (1, 0.96, 0.88), 75)
    person(3.4, 1.9, (0.08, 0.14, 0.28), (0.08, 0.14, 0.28), (0.1, 0.06, 0.03))


def r_tea():
    shell((0.42, 0.34, 0.22), (0.35, 0.3, 0.16), ceil=(0.18, 0.11, 0.06), back=(0.62, 0.55, 0.42))
    for i in range(5):
        box(0.05 + i * 1.075, D - 0.03, 0, 0.07, 0.06, 3.0, mat(DKWOOD))
    for z in (0.0, 1.0, 2.0, 3.0):
        box(S / 2, D - 0.03, z, S, 0.06, 0.05, mat(DKWOOD))
    for x in (1.1, 3.3):
        box(x, 1.8, 0.3, 1.2, 0.8, 0.07, mat(DKWOOD, rough=0.25))
        for d in (-0.5, 0.5):
            box(x + d, 1.8, 0, 0.07, 0.6, 0.3, mat(DKWOOD))
            cyl(x + d * 0.4, 1.7, 0.37, 0.05, 0.07, mat((0.12, 0.25, 0.2), rough=0.2))
        cyl(x, 1.95, 0.37, 0.09, 0.14, mat((0.06, 0.06, 0.06)))
        for s in (-1, 1):
            box(x + s * 0.95, 1.8, 0, 0.5, 0.5, 0.1, mat((0.4, 0.05, 0.06)))
    for x in (0.8, 2.2, 3.6):
        for k in range(1):
            cyl(x, 2.0, 2.45, 0.26, 0.5, mat((1.0, 0.8, 0.5), 2.2))
            lamp(x, 1.7, 2.35, 0.5, 0.5, 60, (1, 0.78, 0.5))
    cyl(4.0, 3.2, 0, 0.18, 0.4, mat((0.08, 0.08, 0.1)))
    for k in range(9):
        o = cyl(4.0, 3.2, 0.35, 0.012, 1.3 + 0.2 * random.random(), mat((0.12, 0.25, 0.06)), seg=6)
        o.rotation_euler = (random.uniform(-0.25, 0.25), random.uniform(-0.25, 0.25), 0)
    person(0.2 + 1.85, 1.9, (0.3, 0.12, 0.2), (0.1, 0.06, 0.1), (0.02, 0.01, 0.01), seat=0.32)


def r_clothes():
    shell((0.6, 0.55, 0.52), (0.42, 0.36, 0.3), ceil=(0.3, 0.29, 0.28))
    pal = [(0.08, 0.08, 0.1), (0.5, 0.42, 0.32), (0.12, 0.18, 0.32), (0.45, 0.08, 0.08), (0.7, 0.68, 0.62), (0.2, 0.26, 0.18)]
    for x0, x1, y in ((0.2, 2.0, D - 0.35), (2.4, 4.2, D - 0.35), (0.4, 1.9, 1.9), (2.5, 4.0, 1.9)):
        for x in (x0, x1):
            box(x, y, 0, 0.03, 0.4, 1.55, mat(STEEL, metal=1, rough=0.25))
        box((x0 + x1) / 2, y, 1.55, x1 - x0, 0.03, 0.03, mat(STEEL, metal=1, rough=0.25))
        x = x0 + 0.08
        while x < x1 - 0.08:
            h = random.uniform(0.7, 1.05)
            box(x, y, 1.52 - h, 0.05, 0.42, h, mat(random.choice(pal), rough=0.9), rz=random.uniform(-0.1, 0.1))
            x += 0.075
    shelf(0.2, 4.2, D - 0.2, 2.2, 3.2, 2, mat(WOOD), pal=pal, wmin=0.18, wmax=0.3, h=0.55)
    for i in range(6):
        lamp(0.5 + i * 0.7, 2.0, 4.2, 0.12, 0.12, 24, (1, 0.9, 0.78))
        cyl(0.5 + i * 0.7, 2.0, 4.2, 0.06, 0.15, mat(BLACK))
    cyl(2.2, 1.2, 0, 0.35, 0.25, mat(WHITE))
    person(2.2, 1.2, (0.55, 0.12, 0.1), (0.1, 0.1, 0.12), (0.7, 0.68, 0.65))


def r_bakery():
    shell((0.62, 0.45, 0.3), (0.3, 0.17, 0.1), ceil=(0.4, 0.33, 0.27), wains=(0.55, 0.52, 0.48))
    bread = [(0.5, 0.25, 0.08), (0.62, 0.36, 0.13), (0.4, 0.18, 0.05), (0.7, 0.48, 0.22)]
    for k in range(4):
        box(S / 2, D - 0.25, 1.2 + k * 0.5, 3.8, 0.4, 0.04, mat(WOOD))
        for i in range(14):
            if random.random() < 0.9:
                o = ball(0.55 + i * 0.255, D - 0.28, 1.31 + k * 0.5, 0.1, mat(random.choice(bread)), 0.75)
                o.scale.x = random.uniform(0.9, 1.25)
    box(S / 2, 2.0, 0, 3.4, 0.7, 0.75, mat(WOOD))
    box(S / 2, 1.66, 0.75, 3.4, 0.02, 0.55, mat((0.35, 0.4, 0.4), 0.05, rough=0.05))
    box(S / 2, 2.0, 1.3, 3.4, 0.7, 0.05, mat(WHITE))
    for i in range(11):
        ball(0.75 + i * 0.29, 1.6, 0.85, 0.09, mat(random.choice(bread + [(0.8, 0.3, 0.35), (0.85, 0.8, 0.7)])), 0.8)
    for x in (0.8, 1.75, 2.7, 3.65):
        pend(x, 1.8, 2.9, p=45, shade=(0.6, 0.12, 0.05))
    person(3.0, 2.7, (0.75, 0.72, 0.68), (0.7, 0.68, 0.64), (0.75, 0.73, 0.7))
    person(1.2, 1.0, (0.15, 0.2, 0.3), (0.05, 0.05, 0.07), (0.05, 0.03, 0.01))


def r_screens():
    shell((0.08, 0.09, 0.12), (0.12, 0.12, 0.14), ceil=(0.1, 0.1, 0.12))
    for r in range(3):
        for i in range(4):
            c = random.choice([(0.05, 0.35, 0.9), (0.9, 0.35, 0.05), (0.1, 0.7, 0.4), (0.7, 0.1, 0.6), (0.8, 0.8, 0.9)])
            x, z = 0.65 + i * 1.03, 1.2 + r * 0.75
            box(x, D - 0.05, z, 0.95, 0.05, 0.6, mat(BLACK))
            box(x, D - 0.09, z + 0.04, 0.88, 0.02, 0.52, mat(tuple(v * 0.5 for v in c), 1.6))
            box(x + random.uniform(-0.2, 0.2), D - 0.105, z + 0.1, random.uniform(0.15, 0.5), 0.02, random.uniform(0.08, 0.3), mat(c, 3.0))
    for x in (1.1, 3.3):
        box(x, 1.7, 0, 1.4, 0.7, 0.85, mat(WHITE, rough=0.3))
        for i in range(5):
            box(x - 0.5 + i * 0.25, 1.6, 0.86, 0.1, 0.02, 0.17, mat((0.3, 0.6, 0.9), 2.0))
    lamp(S / 2, 1.7, 4.2, 3.0, 0.4, 90, (0.85, 0.92, 1))
    box(S / 2, 1.7, 4.25, 3.0, 0.08, 0.05, mat((0.85, 0.92, 1), 9.0))
    person(2.2, 2.3, (0.05, 0.25, 0.3), (0.04, 0.04, 0.05), (0.03, 0.02, 0.01))


def r_lobby():
    shell((0.3, 0.24, 0.2), (0.25, 0.22, 0.2), ceil=(0.25, 0.22, 0.2), back=(0.24, 0.12, 0.07))
    for i in range(22):
        box(0.1 + i * 0.2, D - 0.04, 0, 0.09, 0.06, S, mat((0.28, 0.14, 0.07)))
    box(S / 2, 2.6, 0, 2.2, 0.6, 1.05, mat((0.1, 0.1, 0.11), rough=0.2))
    box(S / 2, 2.28, 0.1, 2.1, 0.02, 0.04, mat((1, 0.7, 0.35), 14.0))
    box(S / 2, D - 0.09, 2.3, 1.6, 0.03, 0.05, mat((1, 0.75, 0.4), 14.0))
    for x in (0.55, 3.85):
        cyl(x, 2.3, 0, 0.2, 0.5, mat((0.6, 0.58, 0.55)))
        for k in range(26):
            a, e = random.random() * 6.28, random.uniform(0.3, 1.1)
            o = box(x, 2.3, 0.5, 0.05, 0.01, 0.9, mat((0.04, 0.16, 0.05)))
            o.rotation_euler = (e * math.cos(a), e * math.sin(a), a)
        lamp(x, 2.2, 4.1, 0.2, 0.2, 40, (1, 0.8, 0.6))
    box(1.0, 1.1, 0, 1.0, 0.7, 0.4, mat((0.12, 0.2, 0.24)))
    box(1.0, 1.4, 0.4, 1.0, 0.15, 0.4, mat((0.12, 0.2, 0.24)))
    pend(2.2, 1.5, 3.1, r=0.3, p=110, shade=(0.6, 0.45, 0.2))
    person(2.3, 3.1, (0.05, 0.05, 0.06), (0.03, 0.03, 0.03), (0.02, 0.01, 0.01))


ROOMS = [r_books, r_records, r_ramen, r_laundry, r_barber, r_arcade, r_mart, r_bar,
         r_flowers, r_clinic, r_tools, r_tea, r_clothes, r_bakery, r_screens, r_lobby]
sc.render.engine = "CYCLES"
try:
    p = bpy.context.preferences.addons["cycles"].preferences
    p.compute_device_type = "METAL"
    p.get_devices()
    for d in p.devices:
        d.use = True
    if os.environ.get("ROOMS_GPU"):
        sc.cycles.device = "GPU"
except Exception as e:
    print("cpu", e)
sc.cycles.samples = 48
sc.cycles.use_denoising = True
sc.render.threads_mode = "FIXED"
sc.render.threads = 4
sc.render.resolution_x = sc.render.resolution_y = 512
sc.view_settings.view_transform = "AgX"
sc.view_settings.look = "None"
only = os.environ.get("ROOMS_ONLY")
for i, fn in enumerate(ROOMS):
    if only and str(i) not in only.split(","):
        continue
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    random.seed(100 + i)
    fn()
    cam = bpy.data.cameras.new("c")
    co = bpy.data.objects.new("c", cam)
    sc.collection.objects.link(co)
    sc.camera = co
    # square-on from the pavement: the opening (y = 0) fills the frame exactly, eye height 1.7 m
    dist = 5.2
    co.location = (S / 2, -dist, 1.7)
    co.rotation_euler = (math.pi / 2, 0, 0)
    cam.sensor_width = 36
    cam.lens = 36 * dist / S
    cam.shift_y = (S / 2 - 1.7) / S
    sc.render.filepath = os.path.join(TMP, "room_%02d.png" % i)
    bpy.ops.render.render(write_still=True)
    print("ROOM", i, fn.__name__)
print("ROOMS DONE")
