"""Container port on the bay's far shore: the brightest working place in sight of the rooftop jump.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/HarborQuay/build_port.py [-- names | --preview out]

  SM_City_STSCrane      ship-to-shore crane, 46 m to the boom, lit boom, cab, machinery house. Pivot under the portal, z 0 = quay, +Y (game) = water
  SM_City_StackA / B    block of containers 4 x 3 x (2-5) with corrugation, doors and invented lines' marks (local X along the boxes)
  SM_City_YardMast      30 m mast with a crown of sodium floods
  SM_City_RTG           yard gantry crane straddling a stack, box on the hook
  SM_City_YardTruck     terminal tractor with a container
  SM_City_PortShip      feeder ship, 96 m, loaded, lit house (z 0 = water line, +X bow)
  SM_City_PortSlab_40   40 x 40 m of yard: lanes, box grid, pools of sodium light
"""
import sys
sys.dont_write_bytecode = True
import os, math, random
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "HarborLine"))
import bpy
import harbor_kit as H, people as P
from harbor_kit import *
OUT = os.path.join(HERE, "meshes")
BOX = [(.50, .13, .09), (.10, .24, .46), (.13, .36, .22), (.66, .40, .10), (.42, .43, .45), (.58, .27, .09), (.62, .60, .55), (.09, .36, .40), (.40, .10, .20)]
MARK = {0: (0, 1, 3), 1: (0, 3), 2: (1, 0), 3: (2,), 4: (0, 1), 5: (1, 3), 6: (2,), 7: (0, 3), 8: (1, 0)}


def container(k, x, y, z, c, art, n20=False):
    """40 ft box along X, base centre at x, y, z."""
    L, W, HH = 12.19, 2.44, 2.59
    with k.ink(c=BOX[c], r=.55):
        s = "side%d" % art if art is not None else "side_plain"
        k.box((x, y, z + HH / 2), (L, W, HH - .02), art={'y': s, 'Y': s, 'x': "door", 'X': "side_plain" if False else "door", 'Z': "roof"}, sides="xXyYZ")


def stack(k, seed, rows=4, bays=2, lo=2, hi=5):
    r = random.Random(seed)
    for b in range(bays):
        for i in range(rows):
            n = r.randint(lo, hi)
            for lv in range(n):
                c = r.randrange(len(BOX))
                art = r.choice(MARK[c]) if r.random() < .72 else None
                container(k, (b - (bays - 1) / 2) * 12.75 + r.uniform(-.06, .06), (i - (rows - 1) / 2) * 2.62 + r.uniform(-.03, .03), lv * 2.60, c, art)


def truss(k, a, b, w, h, n, t=.22, c=None):
    """Four chords from a to b (along X or Y, level) with diagonals."""
    a, b = Vector(a), Vector(b)
    d = (b - a).normalized()
    s = Vector((-d.y, d.x, 0))
    u = Vector((0, 0, 1))
    for i, j in ((-1, 0), (1, 0), (-1, 1), (1, 1)):
        o = s * (i * w / 2) + u * (j * h)
        k.strut(a + o, b + o, t * 1.5)
    if k.lod == 2:
        return
    n = n if k.lod == 0 else n // 2
    for q in range(n):
        p0, p1 = a + (b - a) * (q / n), a + (b - a) * ((q + 1) / n)
        for i in (-1, 1):
            o = s * (i * w / 2)
            k.strut(p0 + o + u * (0 if q % 2 else h), p1 + o + u * (h if q % 2 else 0), t * .8)
        if k.lod == 0:
            k.strut(p0 - s * w / 2, p0 + s * w / 2, t * .7); k.strut(p0 - s * w / 2 + u * h, p0 + s * w / 2 + u * h, t * .7)


def lampbar(k, x, y, z, c=SOD, e=60.0, w=1.2, d=.5):
    f = (1.25, 1.7, 2.4)[k.lod]                                  # a lamp keeps its size in pixels, more or less, however far it is
    w, d = w * f, d * f
    with k.ink(c=DARK, r=.5):
        k.box((x, y, z + .14), (w + .1, d + .1, .16))
    with k.ink(c=c, e=e):
        k.box((x, y, z - .10 * f), (w, d, .2 * f), bottom=True)


def sts(k, paint=(.12, .30, .52)):
    """Quay crane. Legs +-9 along X, 15 m gauge along Y; the boom reaches out over -Y (the water)."""
    TOP, GX, GY = 34.0, 9.0, 15.0
    pc = dict(c=paint, r=.45)
    with k.ink(**pc):
        for x in (-GX, GX):
            for y in (0, GY):
                k.box((x, y, TOP / 2 + 1), (1.5, 1.7, TOP - 1), .06)
            k.box((x, GY / 2, 12.5), (1.1, GY, 1.6), bottom=True); k.box((x, GY / 2, TOP), (1.4, GY + 2, 2.0), bottom=True)
            k.strut((x, 0, 13), (x, GY, TOP - 1), .8)
        for y in (0, GY):
            k.box((0, y, 13.6), (2 * GX, 1.2, 1.7), bottom=True); k.box((0, y, TOP + 1.4), (2 * GX, 1.4, 1.8), bottom=True)
        for y in (0, GY):
            k.box((0, y, 1.6), (2 * GX + 4, 1.3, 1.3), bottom=True)
    with k.ink(c=(.80, .80, .78), r=.5):
        for s in (-1, 1):
            truss(k, (s * 2.7, GY + 14, TOP + 2.6), (s * 2.7, -46, TOP + 2.6), 1.5, 2.6, 24, .26)
        for y in range(-46, 28, 6 if k.lod == 0 else 12):
            k.box((0, y, TOP + 2.7), (5.4, .5, .5), bottom=True)
    with k.ink(**pc):                                              # apex frame and stays
        for x in (-GX * .55, GX * .55):
            k.strut((x, 0, TOP + 2), (x * .25, 2.0, TOP + 23), 1.1); k.strut((x, GY, TOP + 2), (x * .25, 2.0, TOP + 23), .8)
        k.box((0, 2.0, TOP + 23), (4, 1.2, 1.2), bottom=True)
    with k.ink(c=(.62, .64, .66), r=.4, m=1):
        for s in (-1, 1):
            for y in (-24, -42, GY + 11):
                k.strut((s * 1.0, 2.0, TOP + 23), (s * 2.7, y, TOP + 5.4), .24)
    with k.ink(c=(.72, .72, .70), r=.5):                            # machinery house
        k.box((0, GY + 6, TOP + 7.2), (6.4, 9, 4.2), .06, bottom=True)
        with k.ink(e=.8):
            k.face([(3.23, GY + 2.2, TOP + 6.2), (3.23, GY + 9.8, TOP + 6.2), (3.23, GY + 9.8, TOP + 8.1), (3.23, GY + 2.2, TOP + 8.1)], "s_dock", want=(1, 0, 0))
            k.face([(-3.23, GY + 9.8, TOP + 6.2), (-3.23, GY + 2.2, TOP + 6.2), (-3.23, GY + 2.2, TOP + 8.1), (-3.23, GY + 9.8, TOP + 8.1)], "s_dock", want=(-1, 0, 0))
    trol = -20.0                                                    # trolley, cab, spreader with a box
    with k.ink(c=(.84, .62, .10), r=.45):
        k.box((0, trol, TOP + 1.8), (5.6, 4.2, 1.2), .05, bottom=True); k.box((1.6, trol - 3.6, TOP - .3), (2.3, 2.6, 2.6), .06, bottom=True)
    with k.ink(c=WHITE, r=.1, e=4.2):
        k.face([(.5, trol - 4.92, TOP - 1.1), (2.7, trol - 4.92, TOP - 1.1), (2.7, trol - 4.92, TOP + .7), (.5, trol - 4.92, TOP + .7)], "cabin")
        k.face([(2.77, trol - 4.8, TOP - 1.1), (2.77, trol - 2.5, TOP - 1.1), (2.77, trol - 2.5, TOP + .7), (2.77, trol - 4.8, TOP + .7)], "cabin", want=(1, 0, 0))
    with k.ink(c=(.2, .2, .22), r=.6):
        for x in (-4.5, 4.5):
            for y in (-1, 1):
                k.strut((x * .4, trol + y, TOP + 1.4), (x, trol + y * .8, 17.2), .10)
    with k.ink(c=(.86, .64, .10), r=.5):
        k.box((0, trol, 17.0), (12.0, 2.3, .5), bottom=True)
    container(k, 0, trol, 14.1, 5, 1)
    # light: tubes under the boom, floods at portal height, stair landings
    for y in range(-42, 26, 8 if k.lod == 0 else 16):
        for s in (-1, 1):
            lampbar(k, s * 2.7, y, TOP + 2.1, WARM, 40.0, .5, 1.8)
    for x in (-GX, GX):
        for y in (0, GY):
            lampbar(k, x * .86, y, 12.2, SOD, 70.0, 1.3, .7)
    for x in (-4, 0, 4):
        lampbar(k, x, -.9, TOP - .2, SOD, 70.0, 1.5, .7)
    with k.ink(c=(1.0, .05, .03), e=40.0):
        k.box((0, 2.0, TOP + 24.2), (.8, .8, .8)); k.box((0, -46.3, TOP + 5.6), (.7, .7, .7)); k.box((0, GY + 14, TOP + 5.6), (.7, .7, .7))
    if k.lod < 2:
        with k.ink(c=GALV, r=.45, m=1):                             # zigzag stair on one leg, rails
            for i in range(9):
                z0, z1 = 2 + i * 3.6, 2 + (i + 1) * 3.6
                a, b = (1.4, 4.2) if i % 2 == 0 else (4.2, 1.4)
                k.strut((GX + 1.3, a, z0), (GX + 1.3, b, z1), .9, .12); k.box((GX + 1.3, b, z1), (1.1, 1.0, .08), bottom=True)
        with k.ink(c=WARM, e=22.0):
            for i in range(9):
                k.box((GX + .92, 1.4 if i % 2 else 4.2, 4.2 + i * 3.6), (.1, .3, .16))
        with k.ink(c=(.08, .08, .09), r=.7):
            for x in (-GX - 1.6, -GX + 1.6, GX - 1.6, GX + 1.6):
                for y in (0, GY):
                    k.cyl((x, y - .3, .62), (x, y + .3, .62), .6, 10)
    if k.lod == 0:
        with k.ink(c=WHITE, r=.6):
            for x in (-GX, GX):
                k.face([(x - .76, -.86, 2.6), (x + .76, -.86, 2.6), (x + .76, -.86, 6.0), (x - .76, -.86, 6.0)], "hazard")


def mast(k):
    with k.ink(c=GALV, r=.45, m=1):
        k.cyl((0, 0, 0), (0, 0, 29.5), .34, 8, .16)
        k.cyl((0, 0, 28.6), (0, 0, 28.8), 1.7, 10); k.cyl((0, 0, 0), (0, 0, .5), .6, 8)
    n = 8 if k.lod < 2 else 4
    for i in range(n):
        a = 2 * math.pi * i / n
        with k.at(1.9 * math.cos(a), 1.9 * math.sin(a), 28.9, math.degrees(a) + 90, 0, 0):
            with k.ink(c=DARK, r=.5):
                k.box((0, 0, .14), (1.0, .5, .22))
            f = (1.3, 1.7, 2.3)[k.lod]
            with k.ink(c=SOD, e=90.0):
                k.box((0, -.06, -.04), (1.0 * f, .5 * f, .22 * f), bottom=True)


def rtg(k):
    """Yard gantry: 23 m span along Y, 7 m wheelbase along X, 21 m high."""
    with k.ink(c=(.84, .60, .08), r=.45):
        for y in (-11.7, 11.7):
            for x in (-3.4, 3.4):
                k.box((x, y, 10.8), (.8, .8, 18.8), .04)
            k.box((0, y, 1.7), (9.2, .9, .8), bottom=True); k.box((0, y, 19.6), (7.6, 1.0, 1.0), bottom=True)
        for x in (-3.4, 3.4):
            k.box((x, 0, 20.4), (1.0, 25.4, 1.5), .04, bottom=True)
    with k.ink(c=(.08, .08, .09), r=.7):
        for y in (-11.7, 11.7):
            for x in (-3.7, 3.7):
                k.cyl((x, y - .3, .8), (x, y + .3, .8), .78, 12)
    with k.ink(c=(.30, .32, .35), r=.5):
        k.box((0, 3.0, 21.6), (5.4, 3.6, 1.6), .04)
    with k.ink(c=(.84, .84, .80), r=.4):
        k.box((-1.9, .2, 18.4), (1.9, 2.1, 2.2), .05, bottom=True)
    with k.ink(c=WHITE, r=.1, e=4.2):
        k.face([(-2.8, -.87, 17.6), (-1.0, -.87, 17.6), (-1.0, -.87, 19.2), (-2.8, -.87, 19.2)], "cabin"); k.face([(-2.87, 1.2, 17.6), (-2.87, -.8, 17.6), (-2.87, -.8, 19.2), (-2.87, 1.2, 19.2)], "cabin", want=(-1, 0, 0))
    with k.ink(c=(.2, .2, .22), r=.6):
        for x in (-1.6, 1.6):
            for y in (2.2, 3.8):
                k.strut((x, y, 20.8), (x * 2.2, y, 15.4), .08)
    with k.ink(c=(.86, .64, .10), r=.5):
        k.box((0, 3.0, 15.2), (12.0, 2.3, .4), bottom=True)
    container(k, 0, 3.0, 12.4, 0, 0)
    for y in (-9, -3, 3, 9):
        for x in (-3.4, 3.4):
            lampbar(k, x, y, 19.4, SOD, 70.0, .6, 1.4)
    with k.ink(c=(1, .45, .06), e=30.0):
        for y in (-11.7, 11.7):
            k.box((0, y, 20.4), (.3, .3, .3))


def yard_truck(k):
    with k.ink(c=(.84, .82, .78), r=.4):
        k.box((7.7, 0, 1.75), (2.3, 2.4, 2.3), .07); k.box((6.4, 0, .85), (4.6, 1.0, .4))
    with k.ink(c=(.05, .06, .08), r=.1):
        k.box((8.87, 0, 2.2), (.03, 2.1, 1.0)); k.box((7.9, 0, 2.25), (1.5, 2.43, .8), sides="yY")
    with k.ink(c=(.22, .23, .25), r=.6):
        k.box((0, 0, 1.15), (12.4, 2.4, .28), bottom=True)
    container(k, 0, 0, 1.30, 7, 3)
    with k.ink(c=(.09, .09, .1), r=.8):
        for x in (-4.9, -3.6, 5.5, 7.9):
            for y in (-.95, .95):
                k.cyl((x, y - .18, .5), (x, y + .18, .5), .5, 12)
    with k.ink(c=COOL, e=22.0):
        for s in (-1, 1):
            k.box((8.9, s * .85, 1.05), (.05, .34, .22))
    with k.ink(c=(1, .05, .03), e=14.0):
        for s in (-1, 1):
            k.box((-6.22, s * .95, 1.15), (.04, .3, .16))
    with k.ink(c=(1, .45, .06), e=30.0):
        k.box((7.7, 0, 3.02), (.3, .9, .16))


def ship(k):
    """Feeder: hull 96 x 15 m."""
    n = 15 if k.lod == 0 else (9 if k.lod == 1 else 6)
    st = []
    for i in range(n):
        t = i / (n - 1)
        x = -48 + 96 * t
        half = 7.5 * min(1.0, .80 + t * 2.2) * (1 - max(0.0, (t - .76) / .24) ** 2.0)
        top = 6.4 + 2.6 * max(0.0, (t - .80) / .2) ** 1.4 + (1.2 if t < .16 else 0)
        st.append((x, max(half, .05), top))
    for a, b in zip(st, st[1:]):
        for s in (-1, 1):
            rows = [(-.6, .86, (.42, .09, .07)), (1.2, .97, (.42, .09, .07)), (1.25, .97, (.06, .13, .24)), (None, 1.0, None)]
            for (za, fa, c), (zb, fb, _) in ((rows[0], rows[1]), (rows[2], rows[3])):
                p = lambda q, z, f: (q[0] + (1.6 * (z if z is not None else q[2]) / 7 if q[0] > 40 else 0), s * q[1] * f, z if z is not None else q[2])
                with k.ink(c=c, r=.5):
                    k.face([p(a, za, fa), p(b, za, fa), p(b, zb, fb), p(a, zb, fb)], want=(0, s, 0))
        with k.ink(c=(.26, .13, .10), r=.7):
            k.face([(a[0], -a[1] * .98, 5.4), (b[0], -b[1] * .98, 5.4), (b[0], b[1] * .98, 5.4), (a[0], a[1] * .98, 5.4)], want=(0, 0, 1))
    with k.ink(c=(.06, .13, .24), r=.5):
        k.face([(-48, -6.0, -.6), (-48, 6.0, -.6), (-48, 6.0, 7.6), (-48, -6.0, 7.6)], want=(-1, 0, 0))
    with k.ink(c=(.90, .90, .86), r=.4, e=.35):
        k.face([(-20, -7.62, 2.2), (14, -7.62, 2.2), (14, -7.62, 5.4), (-20, -7.62, 5.4)], "side0" if False else "ban1") if False else None
    r = random.Random(12)
    for bay in range(5):                                            # deck cargo
        for row in range(6 if k.lod < 2 else 0):
            for lv in range(r.randint(1, 4)):
                c = r.randrange(len(BOX))
                container(k, -22.0 + bay * 13.2, (row - 2.5) * 2.5, 6.0 + lv * 2.6, c, r.choice(MARK[c]) if row in (0, 5) and r.random() < .8 else None)
        if k.lod == 2:
            with k.ink(c=BOX[bay], r=.6):
                k.box((-22.0 + bay * 13.2, 0, 10.0), (12.2, 14.6, 8.0))
    with k.ink(c=(.84, .84, .80), r=.45):                            # house aft
        k.box((-38, 0, 12.0), (9.5, 13.4, 13.0), .05); k.box((-37, 0, 20.0), (7.5, 16.2, 3.2), .05, bottom=True); k.box((-41, 0, 23.8), (3.4, 3.2, 5.0), .05)
    with k.ink(c=(.75, .30, .08), r=.45):
        k.box((-41, 0, 25.0), (3.5, 3.3, 1.2))
    with k.ink(c=WHITE, r=.1, e=5.0):
        for s in (-1, 1):
            for lv in range(4):
                for i in range(3 if k.lod < 2 else 1):
                    if (lv * 3 + i + (s > 0)) % 4 == 3:
                        continue
                    x = -41.4 + i * 3.0
                    q = [(x, s * 6.73, 7.2 + lv * 3.0), (x + 2.2, s * 6.73, 7.2 + lv * 3.0), (x + 2.2, s * 6.73, 8.3 + lv * 3.0), (x, s * 6.73, 8.3 + lv * 3.0)]
                    k.face(q if s < 0 else [q[1], q[0], q[3], q[2]], "cabin")
        q = [(-33.2, -7.8, 19.6), (-33.2, 7.8, 19.6), (-33.2, 7.8, 21.0), (-33.2, -7.8, 21.0)]
        k.face(q, "cabin", want=(1, 0, 0))
    for x in (-30, -16.9, -3.7, 9.5, 22.7, 36.5):                     # lamps along the hatches
        for s in (-1, 1):
            with k.ink(c=GALV, r=.5):
                k.box((x, s * 7.1, 11.5), (.18, .18, 12.2)) if k.lod < 2 else None
            lampbar(k, x, s * 6.8, 17.4, WARM, 60.0, .8, .8)
    with k.ink(c=(.8, .8, .78), r=.5):
        k.box((40, 0, 12.4), (.5, .5, 8.8)); k.box((-37, 0, 25.0), (.4, .4, 7.0))
    with k.ink(c=COOL, e=40.0):
        k.box((40, 0, 17.0), (.5, .5, .4)); k.box((-37, 0, 28.8), (.5, .5, .4))
    with k.ink(c=(1, .05, .03), e=30.0):
        k.box((-33.5, -8.1, 20.0), (.4, .3, .5))
    with k.ink(c=(.1, 1, .3), e=30.0):
        k.box((-33.5, 8.1, 20.0), (.4, .3, .5))


def slab(k):
    n = 16 if k.lod == 0 else (8 if k.lod == 1 else 4)
    s = 40.0 / n
    with k.ink(c=(.34, .34, .34), r=.5):
        for i in range(n):
            for j in range(n):
                x, y = -20 + i * s, -20 + j * s
                k.face([(x, y, .06), (x + s, y, .06), (x + s, y + s, .06), (x, y + s, .06)])
    if k.lod < 2:
        with k.ink(c=(.80, .60, .14), r=.55):
            for y in (-19.6, -14.2, 14.2, 19.6):
                k.box((0, y, .065), (40, .18, .006), sides="Z")
        with k.ink(c=(.72, .72, .68), r=.55):
            for i in range(-19, 20, 3):
                k.box((i, -16.9, .065), (1.6, .14, .006), sides="Z"); k.box((i, 16.9, .065), (1.6, .14, .006), sides="Z")


PIECES = [("SM_City_STSCrane", sts, dict(ao=3.0, gain=9.0, cell=2.6, rays=20)), ("SM_City_STSCrane_B", lambda k: sts(k, (.56, .17, .09)), dict(ao=3.0, gain=9.0, cell=2.6, rays=20)),
          ("SM_City_StackA", lambda k: stack(k, 3), dict(ao=2.4, lamps=False)), ("SM_City_StackB", lambda k: stack(k, 9, 4, 2, 1, 4), dict(ao=2.4, lamps=False)),
          ("SM_City_StackC", lambda k: stack(k, 21, 5, 3, 2, 5), dict(ao=2.4, lamps=False)),
          ("SM_City_YardMast", mast, dict(ao=None)), ("SM_City_RTG", rtg, dict(ao=2.4, gain=9.0, cell=2.6)), ("SM_City_YardTruck", yard_truck, {}),
          ("SM_City_PortShip", ship, dict(ao=2.4, gain=6.0, cell=2.6, rays=20, ground=False)), ("SM_City_PortSlab_40", slab, dict(ao=None))]

if __name__ == "__main__":
    a = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    D = dict((n, (f, kw)) for n, f, kw in PIECES)
    if "--preview" in a:
        q = lambda n, *p: (n, D[n][0], D[n][1], p)
        preview([q("SM_City_STSCrane", 0, 0, 0), q("SM_City_StackA", -32, 26, 0), q("SM_City_StackC", 30, 28, 0), q("SM_City_RTG", -32, 26, 0), q("SM_City_YardMast", 10, 30, 0), q("SM_City_YardTruck", -4, 20, 0), q("SM_City_PortShip", 20, -14, 0)],
                a[-1] + "_p0.png", (30, -110, 26), (4, 0, 17), 34, (1900, 1100))
        preview([q("SM_City_StackA", 0, 0, 0), q("SM_City_YardTruck", 4, -10, 0), q("SM_City_RTG", 0, 0, 0)], a[-1] + "_p1.png", (24, -36, 8), (0, 0, 7), 30, (1900, 1100))
    else:
        for n, f, kw in PIECES:
            if not a or n in a:
                export(OUT, n, f, **kw)
    print("PORT DONE")
