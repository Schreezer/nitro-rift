"""The start of Neon Harbor as a street circuit: pit row, start gantry with working lights, marshals, trucks, barriers.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/HarborLine/build_paddock.py [-- name ... | --preview out.png]

  SM_City_PitRow_22      22 m of temporary pit building: four lit garages with crews, a hospitality deck above. Front = +Y in the game.
  SM_City_PitWall_10     10 m of pit wall: timing stands, screens, stools, engineers, fence panel
  SM_City_Apron_10       10 x 10 m of concrete apron, painted, with its own pools of light in the vertex alpha
  SM_City_Transporter    race truck with awning and tail lift
  SM_City_TeamTent       6 x 6 m tent with a car's worth of parts
  SM_City_MarshalPost    flag stand with marshals, extinguishers, light panel
  SM_City_ServiceVan     van with its doors open, cable drums, cones
  SM_City_BarrierRow_10  crowd barriers with banners, cable ramp behind
  SM_City_TyreStacks     tyre stacks, trolleys, jerry cans
  SM_City_StartGantry    truss gantry: the kit's one without its broken lights; SM_City_StartLights = five pods, slots M_StartLamp_1..3 / Go
"""
import sys
sys.dont_write_bytecode = True
import os, math, random
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy, bmesh
import harbor_kit as H, people as P
from harbor_kit import *
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "meshes")


def tyre(k, x, y, z, r=.33, w=.28, flat=True, col=RUBBER):
    a = (x, y, z)
    b = (x, y, z + w) if flat else (x + w, y, z)
    with k.ink(c=col, r=.75):
        k.cyl(a, b, r, 14)
    if k.lod == 0:
        with k.ink(c=(.40, .41, .43), r=.35, m=1):
            d = .004
            if flat:
                k.cyl((x, y, z + w), (x, y, z + w + d), r * .62, 10, caps=(False, True))
            else:
                k.cyl((x + w, y, z), (x + w + d, y, z), r * .62, 10, caps=(False, True)); k.cyl((x, y, z), (x - d, y, z), r * .62, 10, caps=(False, True))
        with k.ink(c=(.85, .70, .12), r=.6):
            if flat:
                k.cyl((x, y, z + w), (x, y, z + w + d * .5), r * .86, 14, caps=(False, True))


def stack(k, x, y, n=4, r=.33):
    if k.lod == 2:
        with k.ink(c=RUBBER, r=.75):
            k.cyl((x, y, 0), (x, y, .28 * n), r, 8)
        return
    for i in range(n):
        tyre(k, x + .012 * ((i * 7) % 3 - 1), y + .012 * ((i * 5) % 3 - 1), i * .285, r)


def toolchest(k, x, y, yaw=0, c=RED):
    with k.at(x, y, 0, yaw):
        with k.ink(c=c, r=.35):
            k.box((0, 0, .56), (1.1, .5, .86), .02)
        with k.ink(c=DARK, r=.5):
            k.box((0, 0, 1.01), (1.14, .54, .05)); k.box((0, .02, .08), (1.0, .4, .1))
        if k.lod == 0:
            with k.ink(c=STEEL, r=.3, m=1):
                for i in range(5):
                    k.box((0, -.26, .26 + i * .16), (.9, .015, .018))
        with k.ink(c=(.75, .78, .8), r=.3):
            k.box((-.3, .05, 1.14), (.32, .24, .2))


def monitor(k, x, y, z, w=.6, art="timing", yaw=0, e=3.0):
    with k.at(x, y, z, yaw):
        with k.ink(c=BLACK, r=.4):
            k.box((0, .03, 0), (w + .04, .05, w * .5 + .04))
        with k.ink(c=WHITE, e=e):
            k.face([(-w / 2, 0, -w * .25), (w / 2, 0, -w * .25), (w / 2, 0, w * .25), (-w / 2, 0, w * .25)], art)


def flood(k, x, y, z, aim=-1, c=COOL, e=26.0, w=.5):
    with k.ink(c=DARK, r=.5):
        k.box((x, y, z), (w + .06, .12, .30))
    with k.ink(c=c, e=e):
        k.face([(x - w / 2, y + aim * .065, z - .12), (x + w / 2, y + aim * .065, z - .12), (x + w / 2, y + aim * .065, z + .12), (x - w / 2, y + aim * .065, z + .12)], want=(0, aim, 0))


# ------------------------------------------------------------------------------------------------ pit building
def pit_row(k):
    real = k.lod
    k.lod = max(1, real)                                        # nobody gets nearer to it than 15 m: small parts at their second level
    pit_row_(k, real)
    k.lod = real


def pit_row_(k, real):
    L, D, BAY = 22.0, 8.0, 5.5
    rng = random.Random(3)
    y0 = 0.0                                                    # front line; the building runs back to +Y (away from the road)
    teams = [("ban0", (.62, .12, .08)), ("ban2", (.12, .20, .30)), ("ban3", (.80, .60, .10)), ("ban1", (.18, .24, .48))]
    with k.ink(c=(.42, .43, .45), r=.35):                       # painted floor, shiny
        k.face([(-L / 2, y0 - .3, .10), (L / 2, y0 - .3, .10), (L / 2, D, .10), (-L / 2, D, .10)])
    with k.ink(c=(.50, .51, .53), r=.6):
        k.box((0, y0 - .3, .05), (L, .04, .10))
    with k.ink(c=(.66, .67, .68), r=.6):                        # back and side walls, ceiling
        k.face([(L / 2, D, .1), (-L / 2, D, .1), (-L / 2, D, 3.4), (L / 2, D, 3.4)], want=(0, -1, 0))
    with k.ink(c=(.60, .61, .63), r=.6):
        k.face([(-L / 2, y0, 3.4), (L / 2, y0, 3.4), (L / 2, D, 3.4), (-L / 2, D, 3.4)], want=(0, 0, -1))
    for i in range(5):
        x = -L / 2 + i * BAY
        with k.ink(c=(.70, .71, .72), r=.55):
            k.box((x, D / 2, 1.75), (.12, D, 3.3))
        with k.ink(c=GALV, r=.4, m=1):
            k.box((x, y0 - .06, 1.75), (.26, .26, 3.5), .02)
    for i in range(4):
        x = -L / 2 + (i + .5) * BAY
        art, col = teams[i]
        # fascia with the team's name, roller shutter box, lamp tubes on the ceiling
        with k.ink(c=WHITE, r=.5, e=.9):
            k.face([(x - BAY / 2 + .14, y0 - .26, 3.02), (x + BAY / 2 - .14, y0 - .26, 3.02), (x + BAY / 2 - .14, y0 - .26, 3.66), (x - BAY / 2 + .14, y0 - .26, 3.66)], art)
        with k.ink(c=DARK, r=.5):
            k.box((x, y0 - .12, 3.34), (BAY - .28, .26, .70), sides="xXZz", bottom=True)
        with k.ink(c=COOL, e=20.0):
            for yy in ((1.3, 3.6, 5.9) if k.lod < 2 else (3.6,)):
                k.box((x, yy, 3.36), (BAY - 1.3, .14, .05), bottom=True)
        # team stripe and shelves on the back wall
        with k.ink(c=col, r=.5):
            k.box((x, D - .03, 2.75), (BAY - .2, .05, .7), sides="y")
            k.box((x, D - .03, .55), (BAY - .2, .05, .9), sides="y")
        if k.lod < 2:
            monitor(k, x - 1.3, D - .08, 1.75, 1.2, "timing", e=3.5); monitor(k, x + .3, D - .08, 1.75, .9, "trace", e=3.5)
            toolchest(k, x + 1.8, D - .45, 0, col); toolchest(k, x + (-2.2), 4.6, 90, col)
            for j in range(3):
                stack(k, x + 2.25, 1.2 + j * .74, 4)
            with k.ink(c=DARK, r=.5):                           # tyre rack
                for zz in (.5, 1.3):
                    k.box((x - 2.35, 2.2, zz), (.5, 2.2, .05), bottom=True)
            if real == 0:
                for j in range(3):
                    for zz in (.55, 1.35):
                        with k.at(x - 2.35, 1.4 + j * .74, zz + .33, 90):
                            tyre(k, -.14, 0, 0, .33, .28, False)
        # the car on stands, or its empty box
        if i != 2:
            race_car(k, x - .1, 3.4, col, i)
        crew = [(x - 1.2, 1.0, 200, 0), (x + 1.35, 2.2, 90, 1), (x + .5, 5.6, 10, 2)][: 3 if real == 0 else 2]
        for a, b, w, q in crew:
            with k.at(a, b, .1, w):
                P.mechanic(k, i + q, tuple(v * .55 + .05 for v in col), ("hips", "arms", "stand", "board")[(i + q) % 4])
    # upper floor: hospitality behind glass, deck and rail in front
    with k.ink(c=(.24, .25, .27), r=.6):
        k.box((0, D / 2 - .4, 3.80), (L, D + 1.2, .26), bottom=True)
        k.box((0, D / 2 + .7, 6.95), (L, D - .6, .24), bottom=True)
        k.box((0, D, 5.4), (L, .1, 3.1), sides="Y")
    with k.ink(c=(.80, .81, .82), r=.5):
        k.box((0, y0 - .02, 7.0), (L + .1, .1, .5)); k.box((0, y0 + .5, 7.1), (L + .1, 1.0, .06), bottom=True)
    with k.ink(c=WHITE, r=.12, e=2.3):
        for i in range(2):
            x = -L / 2 + i * 11
            k.face([(x, 1.35, 3.95), (x + 11, 1.35, 3.95), (x + 11, 1.35, 6.8), (x, 1.35, 6.8)], "lounge")
    with k.ink(c=(.60, .62, .64), r=.4, m=1):
        k.box((0, y0 - .78, 5.02), (L, .06, .06), bottom=True)
        for i in range(12 if k.lod < 2 else 5):
            x = -L / 2 + .1 + i * (L - .2) / (11 if k.lod < 2 else 4)
            k.box((x, y0 - .78, 4.45), (.05, .05, 1.1))
            if k.lod < 2:
                k.box((x, y0 + .1, 5.4), (.07, .07, 2.9))
    with k.ink(c=(.16, .19, .22), r=.1):
        k.box((0, y0 - .78, 4.42), (L, .015, .95), sides="yY")
    with k.ink(c=WHITE, r=.6, e=.5):
        for i in range(2):
            x = -5.5 + i * 11
            k.face([(x - 3.4, y0 - .80, 4.02), (x + 3.4, y0 - .80, 4.02), (x + 3.4, y0 - .80, 4.86), (x - 3.4, y0 - .80, 4.86)], ("ban2", "ban1")[i])
    if k.lod < 2:
        # guests at the rail in twos and threes, the same ones at every level
        for i, (x, yaw) in enumerate(((-9.7, 28), (-9.0, -40), (-5.6, 6), (-3.1, 35), (-2.4, -22), (-1.8, -58), (3.0, 10), (6.1, 48), (6.8, -30), (9.9, -12))):
            with k.at(x, y0 - (.42 if i % 3 else .05), 3.93, yaw):
                P.walker(k, (1, 4, 2, 5, 6, 1, 2, 4, 6, 5)[i])
    for i in range(4):
        flood(k, -L / 2 + 2.75 + i * 5.5, y0 - .12, 7.35, -1, COOL, 30.0, .7)
    with k.ink(c=(.55, .57, .6), r=.5):                         # roof plant
        for x in (-7, -2, 6):
            k.box((x, 5, 7.5), (1.8, 1.4, .9), .03)


def race_car(k, x, y, col, i):
    """A car up on stands, bonnet to the road, front clip off."""
    with k.at(x, y, .42, 0):
        prof = [(-.0, .18), (0, 0)]
        with k.ink(c=col, r=.18):
            hull = [(-2.15, .30, .72), (-1.9, .50, .84), (-1.0, .62, .88), (-.35, .98, .70), (.55, 1.02, .68), (1.25, .74, .84), (2.05, .70, .88), (2.2, .42, .84)]
            for a, b in zip(hull, hull[1:]):                    # (along -Y, roof height, half width)
                pa = [(-a[2], a[0], .05), (-a[2], a[0], a[1] * .72), (-a[2] * .80, a[0], a[1]), (a[2] * .80, a[0], a[1]), (a[2], a[0], a[1] * .72), (a[2], a[0], .05)]
                pb = [(-b[2], b[0], .05), (-b[2], b[0], b[1] * .72), (-b[2] * .80, b[0], b[1]), (b[2] * .80, b[0], b[1]), (b[2], b[0], b[1] * .72), (b[2], b[0], .05)]
                for j in range(5):
                    w = (a[1] > .7 and b[1] > .7 or (a[1] > .7) != (b[1] > .7) and max(a[1], b[1]) > .95)
                    glass = w and j in (1, 2, 3) and not (j == 2 and a[1] > .9 and b[1] > .9)
                    with k.ink(c=(.05, .06, .08) if glass else col, r=.08 if glass else .18):
                        k.face([pa[j], pa[j + 1], pb[j + 1], pb[j]], want=((-1, 0, .2), (-1, 0, 1), (0, 0, 1), (1, 0, 1), (1, 0, .2))[j])
            for a, w in ((hull[0], -1), (hull[-1], 1)):
                k.face([(-a[2], a[0], .05), (a[2], a[0], .05), (a[2], a[0], a[1] * .72), (-a[2], a[0], a[1] * .72)], want=(0, w, 0))
        with k.ink(c=COOL, e=9.0):
            for s in (-1, 1):
                k.box((s * .60, -2.12, .28), (.30, .10, .07))
        for s in (-1, 1):
            for yy in (-1.35, 1.35):
                with k.at(s * .86, yy, .16, 0):
                    tyre(k, -.12, 0, 0, .33, .24, False)
        with k.ink(c=(.75, .1, .08), r=.4):
            for s in (-1, 1):
                k.box((s * .5, 0, -.21), (.16, .3, .42))


def pit_wall(k):
    """Stand 10 m along X, engineers looking at the road (-Y)."""
    with k.ink(c=(.55, .56, .57), r=.7):
        k.box((0, -.35, .55), (10, .22, 1.1), .02)
    with k.ink(c=WHITE, r=.6):
        for i in range(2):
            x = -2.5 + 5 * i
            k.face([(x - 2.4, -.47, .30), (x + 2.4, -.47, .30), (x + 2.4, -.47, .90), (x - 2.4, -.47, .90)], ("ban1", "ban0")[i])
    for i in range(2):
        x = -2.6 + i * 5.2
        with k.ink(c=(.16, .20, .28) if i else (.60, .14, .10), r=.45):
            k.box((x, .55, 2.62), (3.6, 1.5, .10), .02, bottom=True); k.box((x, 1.25, 1.4), (3.6, .06, 2.3), sides="xXyY")
        with k.ink(c=GALV, r=.4, m=1):
            for s in (-1, 1):
                k.box((x + s * 1.75, -.1, 1.35), (.07, .07, 2.5)); k.box((x + s * 1.75, 1.2, 1.35), (.07, .07, 2.5))
        with k.ink(c=DARK, r=.5):
            k.box((x, .05, 1.05), (3.5, .5, .06), bottom=True); k.box((x, .55, .30), (3.6, 1.5, .08), bottom=True)
        with k.ink(c=COOL, e=16.0):
            k.box((x, .4, 2.54), (2.8, .08, .04), bottom=True)
        for j in range(4 if k.lod < 2 else 2):
            with k.at(x - 1.2 + j * .8 * (1 if k.lod < 2 else 3), -.02, 1.45, 180):
                monitor(k, 0, 0, 0, .66, ("timing", "trace")[j % 2], 0, 3.0)
        for j in range(3 if k.lod == 0 else 2):
            with k.at(x - 1.1 + j * 1.1, .85, .55, 0):
                P.person(k, "sit", top=(.16, .20, .28) if i else (.55, .12, .10), legs=(.12, .13, .16), skin=j, cap=(.1, .1, .12), headset=True)
            with k.ink(c=BLACK, r=.6):
                k.cyl((x - 1.1 + j * 1.1, .92, .34), (x - 1.1 + j * 1.1, .92, .98), .16, 8)
        with k.ink(c=(.7, .72, .75), r=.4, m=1):
            k.cyl((x + 1.5, .9, 2.66), (x + 1.5, .9, 4.6), .02, 5); k.cyl((x + 1.2, .9, 2.66), (x + 1.2, .9, 3.9), .02, 5)


def apron(k):
    """Concrete slab in 2.5 m cells: the vertex alpha holds the light of the floods, the paint is geometry a hair above."""
    n = 8 if k.lod == 0 else (4 if k.lod == 1 else 2)
    s = 10.0 / n
    with k.ink(c=(.40, .40, .40), r=.42):
        for i in range(n):
            for j in range(n):
                x, y = -5 + i * s, -5 + j * s
                k.face([(x, y, .02), (x + s, y, .02), (x + s, y + s, .02), (x, y + s, .02)])
    if k.lod < 2:
        with k.ink(c=(.20, .20, .21), r=.6):
            for t in (-2.5, 2.5):
                k.box((t, 0, .022), (.03, 10, .006), sides="Z"); k.box((0, t, .022), (10, .03, .006), sides="Z")
        with k.ink(c=(.78, .77, .72), r=.5):
            k.box((0, -4.7, .024), (10, .12, .006), sides="Z")
        with k.ink(c=(.80, .60, .12), r=.5):
            k.box((0, 3.4, .024), (10, .12, .006), sides="Z")


def transporter(k):
    """Race truck, 14 m along X, flank to the road, awning up."""
    with k.ink(c=WHITE, r=.25):
        k.box((-1.6, 1.3, 2.35), (11.0, 2.5, 2.9), .05)
        with k.ink(e=.12):
            k.face([(-7.0, .045, 1.05), (3.8, .045, 1.05), (3.8, .045, 3.7), (-7.0, .045, 3.7)], "liv1")
    with k.ink(c=(.12, .14, .18), r=.3):                         # tractor unit
        k.box((5.3, 1.3, 1.95), (2.2, 2.45, 2.7), .08); k.box((5.1, 1.3, 3.55), (1.7, 2.3, .55), .08)
    with k.ink(c=(.05, .06, .08), r=.08):
        k.box((6.42, 1.3, 2.6), (.03, 2.1, .9)); k.box((5.8, .06, 2.55), (.95, .03, .8)); k.box((5.8, 2.54, 2.55), (.95, .03, .8))
    with k.ink(c=COOL, e=14.0):
        for s in (-1, 1):
            k.box((6.42, 1.3 + s * .9, 1.05), (.04, .35, .18))
    with k.ink(c=(1, .5, .1), e=10.0):
        for x in ((-6.8, -4, -1, 2, 5.3) if k.lod < 2 else (-6.8, 5.3)):
            k.box((x, .03, .98), (.12, .03, .06))
        for x in (4.6, 5.6):
            k.box((x, 1.3, 3.86), (.14, .3, .08))
    with k.ink(c=(1, .06, .04), e=10.0):
        for s in (-1, 1):
            k.box((-7.12, 1.3 + s * 1.05, 1.1), (.03, .3, .12))
    for x in (-5.6, -4.5, -3.4, 4.0, 5.7):
        for y in (.25, 2.1):
            with k.at(x, y, .5, 90):
                tyre(k, -.05, 0, 0, .5, .32, False)
    with k.ink(c=DARK, r=.6):
        k.box((-1.2, 1.3, .8), (10.4, 1.0, .25), bottom=True); k.box((-1.4, .25, .62), (3.0, .3, .5))
    with k.ink(c=(.16, .18, .24), r=.6):                         # awning with a warm strip under it
        k.face([(-6.6, 0, 3.55), (2.6, 0, 3.55), (2.6, -3.4, 2.9), (-6.6, -3.4, 2.9)]); k.face([(-6.6, -3.4, 2.9), (2.6, -3.4, 2.9), (2.6, 0, 3.55), (-6.6, 0, 3.55)])
        k.box((-2, -3.42, 2.75), (9.2, .04, .34))
    with k.ink(c=WARM, e=16.0):
        k.box((-2, -.3, 3.36), (7.4, .08, .05), bottom=True)
    with k.ink(c=GALV, r=.4, m=1):
        for x in (-6.5, 2.5):
            k.box((x, -3.3, 1.45), (.06, .06, 2.9))
    if k.lod < 2:
        toolchest(k, -5.2, -.6, 0, (.12, .2, .3)); toolchest(k, -1.0, -.6, 0, RED)
        for j in range(3):
            stack(k, .5 + j * .75, -.6, 3 + j % 2)
        with k.ink(c=OFF, r=.5):
            k.box((-3.2, -2.1, .74), (1.8, .8, .05), bottom=True)
            for a in (-.8, .8):
                k.box((-3.2 + a, -2.1, .36), (.05, .6, .72))
        monitor(k, -3.4, -2.0, 1.05, .6, "trace")
        for a, b, w, q in ((-4.3, -1.7, 100, 1), (-2.0, -2.2, -70, 0), (1.4, -1.6, 20, 3)):
            with k.at(a, b, 0, w):
                P.mechanic(k, q, (.13, .16, .22), ("arms", "hips", "stand", "board")[q])


def tent(k, art="ban0", col=(.66, .16, .10)):
    w = 3.0
    with k.ink(c=col, r=.65):
        top = (0, 0, 4.1)
        c = [(-w, -w, 2.7), (w, -w, 2.7), (w, w, 2.7), (-w, w, 2.7)]
        mid = [tuple(p[i] * .42 + top[i] * .0 + (0 if i < 2 else 3.05 - p[2] * .42) for i in range(3)) for p in c]
        for i in range(4):
            j = (i + 1) % 4
            k.face([c[i], c[j], mid[j], mid[i]], want=(0, 0, 1)); k.face([mid[i], mid[j], top], want=(0, 0, 1))
            k.face([c[i], c[j], mid[j], mid[i]], want=(0, 0, -1)); k.face([mid[i], mid[j], top], want=(0, 0, -1))
        k.box((0, w, 1.35), (2 * w, .04, 2.7), sides="yY"); k.box((-w, 0, 1.35), (.04, 2 * w, 2.7), sides="xX")
    with k.ink(c=WHITE, r=.6, e=.25):
        k.face([(-w, -w - .02, 2.38), (w, -w - .02, 2.38), (w, -w - .02, 2.95), (-w, -w - .02, 2.95)], art)
    with k.ink(c=GALV, r=.4, m=1):
        for x, y in ((-w, -w), (w, -w), (w, w), (-w, w)):
            k.box((x, y, 1.4), (.08, .08, 2.8))
    with k.ink(c=WARM, e=22.0):
        k.box((0, 0, 2.78), (2.6, .12, .05), bottom=True); k.box((0, 0, 2.78), (.12, 2.6, .05), bottom=True)
    if k.lod < 2:
        with k.ink(c=OFF, r=.5):
            k.box((-.6, 1.9, .78), (3.0, .8, .05), bottom=True); k.box((-.6, 2.2, .4), (2.8, .05, .76))
        monitor(k, -1.2, 2.0, 1.1, .7, "timing"); monitor(k, -.2, 2.0, 1.1, .5, "trace")
        toolchest(k, 2.1, 1.7, 90, col)
        for j in range(2):
            stack(k, 2.3, -.6 - j * .72, 4)
        with k.ink(c=(.75, .3, .08), r=.4):
            for j in range(3):
                k.box((-2.4, .2 + j * .32, .24), (.36, .2, .48), .02)
        for a, b, w_, q in ((-.9, .7, 180, 0), (.8, 1.0, 150, 1), (.2, -1.7, -20, 2), (-2.0, -1.9, 40, 3)):
            with k.at(a, b, 0, w_):
                P.mechanic(k, q, tuple(v * .5 for v in col), ("board", "arms", "hips", "stand")[q])


def marshal_post(k):
    with k.ink(c=GALV, r=.45, m=1):                               # scaffold stand
        for x in (-1.2, 1.2):
            for y in (-.8, .8):
                k.cyl((x, y, 0), (x, y, 2.5), .028, 6)
        for y in (-.8, .8):
            k.cyl((-1.2, y, 2.45), (1.2, y, 2.45), .026, 6)
            if k.lod < 2:
                k.cyl((-1.2, y, .15), (1.2, y, 1.25), .02, 5); k.cyl((-1.2, y, 1.98), (1.2, y, 1.98), .022, 5)
        for x in (-1.2, 1.2):
            k.cyl((x, -.8, 2.45), (x, .8, 2.45), .026, 6)
    with k.ink(c=(.42, .32, .2), r=.8):
        k.box((0, 0, 1.40), (2.5, 1.7, .08), bottom=True)
    with k.ink(c=WHITE, r=.6):
        k.face([(-1.2, -.84, 1.46), (.3, -.84, 1.46), (.3, -.84, 2.3), (-1.2, -.84, 2.3)], "s_sector")
        k.box((.78, -.82, 1.88), (.9, .04, .86))
    with k.ink(c=(.86, .10, .06), r=.4):                          # extinguishers
        for i in range(3):
            k.cyl((-1.6 - i * .26, -.5, 0), (-1.6 - i * .26, -.5, .52), .09, 8)
    with k.ink(c=(.2, 1.0, .35), e=20.0):                         # light panel, green
        k.box((1.65, -.6, 1.9), (.55, .06, .55))
    with k.ink(c=DARK, r=.5):
        k.box((1.65, -.55, 1.9), (.7, .08, .7)); k.box((1.65, -.5, .85), (.08, .08, 1.7)); k.box((1.65, -.5, .04), (.7, .7, .08))
    with k.at(-.45, -.15, 1.44, 0):
        P.marshal(k, 0)
    with k.at(.65, .1, 1.44, 12):
        P.marshal(k, 2)
    with k.at(-2.6, .2, 0, 15):
        P.marshal(k, 1)
    if k.lod == 0:
        with k.at(2.5, .3, 0, -20):
            P.marshal(k, 3)
    with k.ink(c=(.92, .34, .06), r=.6):
        for x in (-3.2, 3.2):
            cone(k, x, -.6)


def cone(k, x, y, s=1.0):
    with k.ink(c=(.90, .32, .06), r=.55):
        k.box((x, y, .02), (.36 * s, .36 * s, .04)); k.cyl((x, y, .04), (x, y, .32 * s), .13 * s, 10, .075 * s, caps=(False, False))
        k.cyl((x, y, .46 * s), (x, y, .70 * s), .057 * s, 10, .022 * s, caps=(False, True))
    with k.ink(c=(.90, .90, .86), r=.35):
        k.cyl((x, y, .32 * s), (x, y, .46 * s), .092 * s, 10, .058 * s, caps=(False, False))


def drum(k, x, y, c=(.45, .33, .2)):
    with k.ink(c=c, r=.8):
        k.cyl((x - .30, y, .42), (x - .26, y, .42), .42, 14); k.cyl((x + .26, y, .42), (x + .30, y, .42), .42, 14)
    with k.ink(c=(.05, .05, .055), r=.5):
        k.cyl((x - .26, y, .42), (x + .26, y, .42), .30, 12, caps=(False, False))


def van(k, art="liv0"):
    """5.4 m panel van along X, flank to the road, side door open."""
    white = art in ("liv0", "liv3")
    paint = (.80, .81, .82) if white else (.88, .66, .10)
    W = 1.95
    # side line: tail, roof with a fall to the front, screen, bonnet with a knee, nose
    body = [(-2.65, .42), (-2.68, 1.2), (-2.62, 2.32), (-2.52, 2.44), (-2.36, 2.5), (.90, 2.53), (1.22, 2.46), (1.36, 2.36), (2.08, 1.48), (2.14, 1.43), (2.46, 1.31), (2.62, 1.18), (2.70, .98), (2.74, .42)]
    with k.ink(c=paint, r=.22, smooth=True):
        k.prism(body, .0, W)
    with k.ink(c=paint, r=.22, e=.05):
        k.face([(-2.5, -.012, .72), (.55, -.012, .72), (.55, -.012, 1.95), (-2.5, -.012, 1.95)], art)
    glass = dict(c=(.035, .045, .06), r=.06)
    at = lambda t, o: (2.08 + (1.36 - 2.08) * t + .77 * o, 1.48 + (2.36 - 1.48) * t + .63 * o)     # along the screen, o = off it
    def screen(t0, t1, y0, y1, o, in_=0.0):
        (xa, za), (xb, zb) = at(t0, o), at(t1, o)
        k.face([(xa, y0, za), (xa, y1, za), (xb, y1 - in_, zb), (xb, y0 + in_, zb)], want=(1, 0, .5))
    with k.ink(c=(.02, .02, .024), r=.3):
        screen(-.02, 1.04, .06, W - .06, .010, .04)                    # black border of the screen
    with k.ink(c=(.055, .075, .10), r=.05):
        screen(.05, .42, .14, W - .14, .016, .02)
    with k.ink(**glass):
        screen(.42, .98, .16, W - .16, .016, .03)
    if k.lod < 2:
        with k.ink(c=(.16, .17, .19), r=.7):                          # what shows through it: dash, two seats, the wheel
            screen(.05, .13, .18, W - .18, .020, .0)
            for y in (.52, 1.42):
                screen(.16, .62, y - .19, y + .19, .020, .05); screen(.64, .80, y - .10, y + .10, .020, .02)
        with k.ink(c=(.03, .03, .035), r=.5):
            for y0, y1 in ((.35, 1.0), (1.0, 1.62)):                  # wipers
                (xa, za), (xb, zb) = at(.02, .035), at(.16, .035)
                k.strut((xa, y0, za), (xb, y1, zb), .022)
        with k.ink(c=(1.0, .86, .55), r=.5, e=1.2):                   # permit behind the glass
            screen(.10, .20, 1.60, 1.76, .024)
    # side windows, mirrors, shut lines, handles, rail of the sliding door
    with k.ink(**glass):
        k.face([(1.30, -.012, 1.46), (1.96, -.012, 1.46), (1.34, -.012, 2.28), (.80, -.012, 2.28)]); k.face([(.70, -.012, 1.46), (1.24, -.012, 1.46), (.74, -.012, 2.28), (.70, -.012, 2.28)])
        k.face([(1.98, W + .012, 1.46), (.70, W + .012, 1.46), (.70, W + .012, 2.28), (1.32, W + .012, 2.28)])
    with k.ink(c=(.10, .105, .115), r=.45):
        for y in (-.16, W + .16):
            k.box((1.86, y, 1.62), (.13, .22, .34), .03); k.box((1.90, y * .72 + .27, 1.50), (.08, .16, .05))
        if k.lod < 2:
            for x in (.62, 1.98, -2.52):
                k.box((x, -.006, 1.35), (.018, .014, 1.7), sides="y")
            k.box((-.95, -.012, 2.10), (3.0, .02, .05)); k.box((.74, -.03, 1.30), (.16, .05, .05))
            k.box((2.30, W / 2, 1.375), (.02, W - .16, .012)); k.box((-.72, W / 2, 2.52), (3.0, .03, .03))      # bonnet line, roof seam
    with k.ink(c=(.14, .15, .16), r=.6):
        k.box((0, .975, .42), (5.45, 1.98, .22)); k.box((2.72, .975, .56), (.14, 1.92, .30), .03)
    with k.ink(c=(.05, .05, .058), r=.5):                             # grille and its bars, plate
        k.box((2.70, .975, .88), (.06, 1.04, .22), bottom=True)
    if k.lod < 2:
        with k.ink(c=(.55, .57, .60), r=.3, m=1):
            for z in (.82, .89, .96):
                k.box((2.735, .975, z), (.02, 1.0, .018))
        with k.ink(c=(.84, .84, .78), r=.5):
            k.box((2.80, .975, .56), (.015, .50, .11))
    for x in (-1.75, 1.75):
        for y in (-.02, 1.72):
            with k.at(x, y, .34, 90):
                tyre(k, -.0, 0, 0, .34, .25, False)
    with k.ink(c=(.20, .21, .23), r=.2):
        for y in (.24, 1.71):
            k.box((2.66, y, .93), (.12, .40, .25), .03)
    with k.ink(c=COOL, e=8.0):
        for y in (.22, 1.73):
            k.box((2.725, y, .95), (.03, .28, .13))
    with k.ink(c=(1, .5, .08), e=5.0):
        for y in (.05, 1.90):
            k.box((2.70, y, .95), (.05, .08, .14))
    with k.ink(c=(1, .06, .04), e=7.0):
        for y in (.1, 1.85):
            k.box((-2.70, y, 1.05), (.03, .12, .42))
    with k.ink(c=(.12, .12, .13), r=.5):
        k.box((.6, .975, 2.53), (1.02, .30, .05))
    with k.ink(c=(1, .55, .1), e=9.0):
        k.box((.6, .975, 2.59), (.9, .22, .09), .02)


def service_van(k):
    van(k, "liv2")
    if k.lod < 2:
        drum(k, -3.6, .4); drum(k, -3.5, 1.4)
        for i in range(4):
            cone(k, 3.4 + (i % 2) * .5, .1 + (i // 2) * .6)
        with k.ink(c=(.05, .05, .055), r=.5):
            k.tube([(-3.6, .1, .04), (-2.4, -.7, .03), (-.6, -.9, .03), (1.2, -.6, .03), (3.6, -1.0, .03)], .03, 5)
            k.tube([(-3.5, .1, .04), (-2.0, -.9, .03), (.4, -1.1, .03), (3.6, -1.1, .03)], .025, 5)
        with k.at(-.8, -.9, 0, 30):
            P.marshal(k, 1)
        with k.at(.6, -1.2, 0, 200):
            P.person(k, "board", top=(.30, .32, .36), legs=(.14, .15, .2), vest=(.72, .86, .12), skin=1, cap=(.7, .7, .68))


def barrier_row(k):
    """Crowd barriers with printed skirts, a cable ramp and a few photographers behind."""
    for i in range(4):
        x = -3.75 + i * 2.5
        with k.ink(c=GALV, r=.4, m=1):
            for z in (.18, 1.08):
                k.cyl((x - 1.2, 0, z), (x + 1.2, 0, z), .021, 6)
            for s in (-1, 1):
                k.cyl((x + s * 1.2, 0, 0), (x + s * 1.2, 0, 1.08), .021, 6); k.box((x + s * .9, 0, .02), (.06, .55, .03))
            if k.lod == 0:
                for j in range(13):
                    k.box((x - 1.05 + j * .175, 0, .63), (.012, .012, .88))
        with k.ink(c=WHITE, r=.6):
            for w in (-1, 1):
                q = [(x - 1.15, w * .03, .32), (x + 1.15, w * .03, .32), (x + 1.15, w * .03, .92), (x - 1.15, w * .03, .92)]
                k.face(q if w < 0 else [q[1], q[0], q[3], q[2]], ("ban0", "ban1", "ban3", "ban2")[i])
    if k.lod < 2:
        for i, q in enumerate(("camera", "arms", "camera", "phone", "wave") if k.lod == 0 else ("camera", "arms", "camera")):
            with k.at(-4.2 + i * 2.0 + .3 * (i % 2), .75, 0, 10 * (i % 3 - 1)):
                if q == "wave":
                    P.marshal(k, 0)
                else:
                    P.person(k, q, top=P.STREET[(i + 2) % 8]["top"], legs=(.14, .15, .2), vest=(.95, .50, .08) if q == "camera" else None, skin=i % 4, cap=(.12, .13, .16) if i % 2 else None)
        with k.ink(c=(.84, .64, .1), r=.6):
            for i in range(9):
                k.box((-4.5 + i * 1.0, 1.5, .03), (.96, .36, .05), .015)


def tyre_stacks(k):
    rng = random.Random(8)
    for i in range(5):
        for j in range(2):
            stack(k, -1.6 + i * .72, j * .72, rng.choice((3, 4, 5)))
    if k.lod < 2:
        with k.ink(c=(.72, .14, .10), r=.4):
            for i in range(4):
                k.box((2.1 + (i % 2) * .4, (i // 2) * .4, .25), (.34, .22, .50), .02)
        with k.ink(c=(.75, .76, .78), r=.35, m=1):                # trolley jack
            k.box((-2.8, .3, .12), (.5, 1.2, .12)); k.cyl((-2.8, -.3, .2), (-2.8, -1.1, .95), .025, 6)


# ------------------------------------------------------------------------------------------------ start gantry
KIT = "/Users/chirag13/development/racing-game/assets-src/track_kit/roadside/gates/SM_Roadside_StartFinishGantry.fbx"


def start_gantry():
    """The kit's gantry without its light rig (its lamp caps lost most of their triangles in the export), painted slots kept."""
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.fbx(filepath=KIT)
    obs = [o for o in bpy.data.objects if o.type == "MESH"]
    for o in obs:
        o.data.transform(o.matrix_world)
        o.matrix_world.identity()
    src = next(o for o in obs if not o.name.startswith("UCX"))
    bm = bmesh.new()
    bm.from_mesh(src.data)
    kill = [f for f in bm.faces if 6.1 < f.calc_center_median().z < 8.19 and abs(f.calc_center_median().y) < 5.3 and max(v.co.z for v in f.verts) < 8.25]
    print("GANTRY cut", len(kill))
    bmesh.ops.delete(bm, geom=kill, context='FACES')
    bm.to_mesh(src.data)
    bm.free()
    src.name = src.data.name = "SM_City_StartGantry"
    out = [src]
    for i, u in enumerate(sorted((o for o in obs if o.name.startswith("UCX")), key=lambda o: o.name)):
        u.name = u.data.name = "UCX_SM_City_StartGantry_%02d" % i
        if i == 2:
            for v in u.data.vertices:
                v.co.z = max(v.co.z, 7.0)
        out.append(u)
    # metres again: the exporter writes centimetres
    C.export_ue_fbx(os.path.join(OUT, "SM_City_StartGantry.fbx"), out)
    print("KIT SM_City_StartGantry")


def start_lights(k):
    """Five pods facing the grid (-X in the game = -X here). Each lens its own slot group, so the countdown can light them."""
    with k.ink(c=(.15, .16, .18), r=.45):
        k.box((0, 0, 1.62), (.22, 11.6, .16), .02, bottom=True)
    with k.ink(c=GALV, r=.4, m=1):
        for y in (-5.0, -1.7, 1.7, 5.0):
            k.box((0, y, 2.2), (.08, .08, 1.1))
            if k.lod == 0:
                k.box((0, y, 1.75), (.3, .3, .1), .02)
    for i in range(5):
        y = (i - 2) * 2.5
        with k.ink(c=(.055, .057, .062), r=.55):
            k.box((.12, y, .62), (.34, 1.62, 1.86), .05, bottom=True)           # housing
        with k.ink(c=(.20, .21, .23), r=.4):
            k.box((-.055, y, .62), (.02, 1.70, 1.94), 0, bottom=True)           # backboard rim
        with k.ink(c=(.05, .052, .056), r=.7):
            k.box((-.07, y, .62), (.02, 1.60, 1.84), 0, bottom=True)
        for row, z in enumerate((1.16, .54, -.08)):
            for s in (-.40, .40):
                yy = y + s
                r = .265
                with k.ink(c=(.10, .10, .11), r=.35):                           # bezel ring and hood
                    k.cyl((-.08, yy, z), (-.12, yy, z), r + .035, 20, caps=(False, False))
                    n = 14 if k.lod == 0 else 8
                    for a in range(n):
                        t0, t1 = math.radians(-18 + 216 * a / n), math.radians(-18 + 216 * (a + 1) / n)
                        q = [(-.08, yy + (r + .04) * math.cos(t0), z + (r + .04) * math.sin(t0)), (-.08, yy + (r + .04) * math.cos(t1), z + (r + .04) * math.sin(t1)),
                             (-.42 + .10 * abs(math.cos(t1)), yy + (r + .04) * math.cos(t1), z + (r + .04) * math.sin(t1)), (-.42 + .10 * abs(math.cos(t0)), yy + (r + .04) * math.cos(t0), z + (r + .04) * math.sin(t0))]
                        k.face(q); k.face(list(reversed(q)))
                grp = "M_StartLamp_Go" if row == 2 else "M_StartLamp_%d" % (1 + min(i, 4 - i))
                with k.ink(c=WHITE, r=.2, slot=grp):
                    ring = [Vector((-.10, yy + r * math.cos(2 * math.pi * a / 20), z + r * math.sin(2 * math.pi * a / 20))) for a in range(20)]
                    c0 = Vector((-.15, yy, z))                                    # shallow dome; UV0 = lens coordinates
                    for a in range(20):
                        b = (a + 1) % 20
                        uv = [(.5, .5), (.5 + .5 * math.cos(2 * math.pi * a / 20), .5 + .5 * math.sin(2 * math.pi * a / 20)), (.5 + .5 * math.cos(2 * math.pi * b / 20), .5 + .5 * math.sin(2 * math.pi * b / 20))]
                        k.face([c0, ring[a], ring[b]] if k.lod < 9 else [], uvs=uv, raw_uv=True, want=(-1, 0, 0))


PIECES = [("SM_City_PitRow_22", pit_row, dict(ao=2.2, floor=.38, gain=1.5)), ("SM_City_PitWall_10", pit_wall, dict(gain=2.0)), ("SM_City_Apron_10", apron, dict(ao=None)),
          ("SM_City_Transporter", transporter, dict(gain=2.0)), ("SM_City_TeamTent", tent, dict(gain=1.6)), ("SM_City_TeamTent_B", lambda k: tent(k, "ban2", (.14, .20, .27)), dict(gain=1.6)),
          ("SM_City_MarshalPost", marshal_post, {}), ("SM_City_ServiceVan", service_van, {}),
          ("SM_City_BarrierRow_10", barrier_row, {}), ("SM_City_TyreStacks", tyre_stacks, {}), ("SM_City_StartLights", start_lights, dict(ground=False, ao=.7))]

if __name__ == "__main__":
    a = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if "--preview" in a:
        o = a[-1]
        D = dict((n, (f, kw)) for n, f, kw in PIECES)
        q = lambda n, *p: (n, D[n][0], D[n][1], p)
        preview([q("SM_City_PitRow_22", 0, 0, 0)], o + "_pit.png", (4, -17, 4.2), (0, 0, 3.2), 30, (1800, 1000))
        preview([q("SM_City_PitWall_10", 0, 0, 0), q("SM_City_TeamTent", 10, 2, 0), q("SM_City_MarshalPost", 17, 0, 0), q("SM_City_Transporter", 4, 9, 0)], o + "_a.png", (9, -12, 4.0), (8, 3, 1.4), 28, (1800, 1000))
        preview([q("SM_City_BarrierRow_10", 0, 0, 0), q("SM_City_TyreStacks", 8, 0, 0), q("SM_City_ServiceVan", 14, 1, 0), q("SM_City_StartLights", 5, 5, 3, 90)], o + "_b.png", (8, -12, 3.4), (8, 1, 1.8), 28, (1800, 1000))
    else:
        for n, f, kw in PIECES:
            if not a or n in a:
                export(OUT, n, f, **kw)
        if not a or "SM_City_StartGantry" in a:
            start_gantry()
    print("PADDOCK DONE")
