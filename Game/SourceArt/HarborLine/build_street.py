"""Pavement life and the cut down to the bay tunnel.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/HarborLine/build_street.py [-- names | --preview out]

  SM_City_Pave_*         groups for the pavement behind the barrier, 3-6 m along X, front (road) = +Y in the game. Built to be read over a
                         1.1 m wall at 200 km/h: umbrellas, awnings, lit machines, sign poles, people. One mesh and one draw a group.
  SM_City_TrenchWall_NN  10 m of retaining wall NN metres high (03 05 07 09 11 13): stained concrete, plinth, cable trays, a luminaire
  SM_City_TrenchCope     10 m of coping with a rail, pivot on the ground above the wall
  SM_City_TunnelGantry   sign bridge before the portal: lane signals, name board, height bar, lamps
  SM_City_TunnelPortal_In / _Out  the kit's portals without their neon bands
"""
import sys
sys.dont_write_bytecode = True
import os, math, random
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bpy, bmesh
import harbor_kit as H, people as P
from harbor_kit import *
from build_paddock import van, cone
OUT = os.path.join(HERE, "meshes")
KITT = "/Users/chirag13/development/racing-game/assets-src/track_kit/roadside/tunnel/"


def vending(k, x, y, i):
    with k.ink(c=((.62, .10, .10), (.10, .28, .54), (.80, .80, .78))[i % 3], r=.35):
        k.box((x, y, .98), (1.02, .78, 1.86), .02)
    with k.ink(c=WHITE, e=3.4):
        k.face([(x - .48, y - .402, .10), (x + .48, y - .402, .10), (x + .48, y - .402, 1.88), (x - .48, y - .402, 1.88)], "vend%d" % (i % 3))
    with k.ink(c=DARK, r=.6):
        k.box((x, y, .04), (.94, .7, .08))


def bin_(k, x, y):
    with k.ink(c=(.14, .22, .18), r=.5):
        k.cyl((x, y, 0), (x, y, .86), .25, 10, .28)
    with k.ink(c=(.10, .10, .11), r=.5):
        k.cyl((x, y, .86), (x, y, 1.0), .30, 10, .18)


def bollard(k, x, y):
    with k.ink(c=(.16, .17, .19), r=.45):
        k.cyl((x, y, 0), (x, y, .92), .07, 8); k.cyl((x, y, .92), (x, y, .98), .085, 8)
    with k.ink(c=(.9, .9, .86), r=.3):
        k.cyl((x, y, .74), (x, y, .82), .073, 8, caps=(False, False))


def awning(k, x, y, z, w, d, art, lamps=True):
    n = 1
    with k.ink(c=WHITE, r=.7):
        q = [(x - w / 2, y - d, z - .55), (x + w / 2, y - d, z - .55), (x + w / 2, y, z), (x - w / 2, y, z)]
        k.face(q, art); k.face([q[1], q[0], q[3], q[2]], art)
        k.face([(x - w / 2, y - d, z - .82), (x + w / 2, y - d, z - .82), (x + w / 2, y - d, z - .55), (x - w / 2, y - d, z - .55)], art)
        k.face([(x + w / 2, y - d, z - .82), (x - w / 2, y - d, z - .82), (x - w / 2, y - d, z - .55), (x + w / 2, y - d, z - .55)], art)
    with k.ink(c=DARK, r=.5):
        for s in (-1, 1):
            k.strut((x + s * w / 2, y - d, z - .57), (x + s * w / 2, y, z - .02), .04)
    if lamps:
        with k.ink(c=WARM, e=26.0):
            for i in range(3):
                bx = x - w / 2 + (i + .5) * w / 3
                k.box((bx, y - d * .55, z - .66), (.16, .16, .13), bottom=True)


def pave_vending(k):
    for i in range(3):
        vending(k, -1.6 + i * 1.08, .55, i)
    bin_(k, 1.95, .5)
    with k.ink(c=(.20, .21, .24), r=.5):                          # small roof with a light strip
        k.box((-.52, .35, 2.28), (3.5, 1.4, .08), bottom=True)
        for x in (-2.2, 1.16):
            k.box((x, .95, 1.14), (.06, .06, 2.28))
    with k.ink(c=COOL, e=14.0):
        k.box((-.52, -.1, 2.22), (3.2, .06, .04), bottom=True)
    with k.at(-.5, -.45, 0, 165):
        P.walker(k, 1)
    with k.at(2.6, -.5, 0, -100):
        P.walker(k, 0)
    for x in (-2.6, 0, 2.6):
        bollard(k, x, -1.35)


def pave_cart(k):
    """Noodle cart: counter, burners, awning, lanterns, customers."""
    with k.ink(c=(.42, .12, .09), r=.45):
        k.box((0, .45, .62), (2.5, .95, .80), .02)
    with k.ink(c=WHITE, r=.6, e=.6):
        k.face([(-1.2, -.032, .28), (1.2, -.032, .28), (1.2, -.032, .96), (-1.2, -.032, .96)], "ban3" if False else "s_menu") if False else None
        k.box((-1.55, .1, 1.35), (.03, .62, .86), art={'x': "s_menu", 'X': "s_menu"})
    with k.ink(c=STEEL, r=.3, m=1):
        k.box((0, .45, 1.05), (2.6, 1.05, .06)); k.cyl((-.6, .5, 1.08), (-.6, .5, 1.38), .20, 10); k.cyl((0, .5, 1.08), (0, .5, 1.30), .24, 10)
    with k.ink(c=(.60, .44, .26), r=.8):
        for i in range(4):
            k.cyl((.6 + (i % 2) * .3, .35 + (i // 2) * .3, 1.08), (.6 + (i % 2) * .3, .35 + (i // 2) * .3, 1.17), .11, 8)
    with k.ink(c=DARK, r=.5):
        for x in (-1.25, 1.25):
            k.box((x, .9, 1.6), (.05, .05, 1.3))
        for x in (-.9, .9):
            k.cyl((x, -.05, .30), (x, .06, .30), .30, 12)
    awning(k, 0, .95, 2.75, 2.9, 1.75, "awn0")
    with k.ink(c=(1.0, .30, .12), e=7.0):
        for x in (-1.3, 1.3):
            k.cyl((x, -.78, 1.62), (x, -.78, 1.92), .15, 8)
    with k.at(.1, 1.35, 0, 0):
        P.person(k, "drink" if False else "board", top=(.80, .80, .78), legs=(.14, .14, .16), cap=(.80, .80, .78), skin=1)
    with k.at(-.7, -.75, 0, 170):
        P.walker(k, 6)
    with k.at(.45, -.85, 0, 195):
        P.walker(k, 5)
    with k.at(1.9, -.6, 0, 120):
        P.walker(k, 7)


def pave_stop(k):
    """Taxi and bus stop: shelter, lit map, two people waiting."""
    with k.ink(c=(.22, .24, .27), r=.45):
        k.box((0, .55, 2.45), (4.2, 1.5, .10), .02, bottom=True)
        for x in (-2.0, 0, 2.0):
            k.box((x, 1.2, 1.2), (.08, .08, 2.4))
        k.box((-.6, .95, .46), (2.4, .4, .06), bottom=True); k.box((-1.6, .95, .22), (.06, .3, .44)); k.box((.4, .95, .22), (.06, .3, .44))
    with k.ink(c=(.10, .14, .16), r=.08):
        k.box((-1.0, 1.22, 1.25), (1.9, .02, 1.7)); k.box((1.0, 1.22, 1.25), (1.9, .02, 1.7))
    with k.ink(c=WARM, e=20.0):
        k.box((0, .5, 2.38), (3.4, .10, .05), bottom=True)
    with k.ink(c=WHITE, r=.4, e=3.0):
        k.box((2.05, .55, 1.25), (.10, 1.2, 1.7), art={'x': "ban2" if False else "s_info", 'X': "s_info"})
    with k.ink(c=GALV, r=.45, m=1):
        k.cyl((-2.7, -.6, 0), (-2.7, -.6, 3.1), .045, 8)
    with k.ink(c=WHITE, r=.5, e=1.0):
        k.box((-2.7, -.6, 2.75), (.70, .06, .70), art={'y': "s_info", 'Y': "s_info"})
    with k.at(-1.1, .85, 0, 5):
        P.person(k, "sit", top=(.50, .42, .32), legs=(.14, .14, .18), skin=0)
    with k.at(.9, .2, 0, 20):
        P.walker(k, 3)
    with k.at(-2.1, -.3, 0, 40):
        P.walker(k, 1)


def pave_walkers(k):
    for i, (x, y, a) in enumerate(((-1.5, .2, 84), (-.8, -.3, 92), (1.4, .4, -88))):
        with k.at(x, y, 0, a):
            P.walker(k, (0, 2, 7)[i])
    bollard(k, -2.4, -1.3); bollard(k, 0, -1.3); bollard(k, 2.4, -1.3)
    bin_(k, 2.5, .6)


def pave_walkers2(k):
    for i, (x, y, a) in enumerate(((-1.2, .3, -90), (.5, .1, -80), (1.1, .5, -84))):
        with k.at(x, y, 0, a):
            P.walker(k, (5, 3, 4)[i])
    bollard(k, -1.2, -1.3); bollard(k, 1.2, -1.3)


def pave_grocer(k):
    """Crates of fruit under an awning, a hand cart, the owner."""
    awning(k, 0, 1.1, 2.7, 3.8, 1.9, "awn1")
    with k.ink(c=DARK, r=.5):
        for x in (-1.85, 1.85):
            k.box((x, -.78, 1.05), (.05, .05, 2.1))
    cols = [(.80, .30, .08), (.72, .12, .08), (.36, .52, .14), (.86, .68, .14), (.50, .20, .36), (.62, .70, .30)]
    for row in range(2 if k.lod < 2 else 1):
        for i in range(5):
            x, y, z = -1.45 + i * .72, -.1 + row * .55, .55 + row * .28
            with k.ink(c=(.58, .44, .28), r=.8):
                k.box((x, y, z - .10), (.66, .5, .24), art={'y': "wood"})
            with k.ink(c=cols[(i + row * 2) % 6], r=.45):
                if k.lod == 0:
                    for a in range(4):
                        for b in range(3):
                            k.cyl((x - .24 + a * .16, y - .16 + b * .16, z), (x - .24 + a * .16, y - .16 + b * .16, z + .10), .078, 6, .045)
                else:
                    k.box((x, y, z + .05), (.6, .44, .10))
    with k.ink(c=(.30, .24, .18), r=.8):
        k.box((0, .15, .22), (3.7, 1.0, .42))
    with k.at(1.0, .95, 0, 0):
        P.person(k, "hips", top=(.20, .34, .24), legs=(.16, .16, .20), skin=3, cap=(.56, .52, .42))
    with k.at(-.9, -.75, 0, 185):
        P.walker(k, 2)
    with k.at(2.3, -.5, 0, 200):
        P.walker(k, 0)


def pave_bikes(k):
    r = random.Random(4)
    for i in range(5):
        x = -1.8 + i * .85
        c = ((.50, .10, .10), (.12, .30, .42), (.70, .70, .68), (.16, .16, .18), (.62, .46, .10))[i]
        with k.at(x, .2, 0, 90 + r.uniform(-7, 7), 0, r.uniform(-5, 5)):
            with k.ink(c=(.09, .09, .10), r=.6):
                for wx in (-.52, .52):
                    n = 14 if k.lod == 0 else 8
                    pts = [(wx + .33 * math.cos(2 * math.pi * a / n), 0, .34 + .33 * math.sin(2 * math.pi * a / n)) for a in range(n + 1)]
                    for a, b in zip(pts, pts[1:]):
                        k.strut(a, b, .035)
                k.box((.12 - .30, 0, .98), (.26, .13, .06), bottom=True)
            with k.ink(c=c, r=.35):
                for a, b in (((-.52, 0, .34), (-.18, 0, .92)), ((-.18, 0, .82), (.40, 0, .80)), ((-.06, 0, .32), (.42, 0, .74)), ((-.52, 0, .34), (-.06, 0, .32)), ((-.18, 0, .9), (-.06, 0, .32)), ((.52, 0, .34), (.38, 0, 1.0))):
                    k.strut(a, b, .035)
                k.strut((.36, -.27, 1.02), (.36, .27, 1.02), .03)
    with k.ink(c=GALV, r=.4, m=1):
        for i in range(6):
            k.strut((-2.2 + i * .85, .2, 0), (-2.2 + i * .85, .2, .8), .04)
    with k.at(2.6, -.2, 0, -30):
        P.walker(k, 4)
    with k.ink(c=GALV, r=.45, m=1):
        k.cyl((-2.7, -.7, 0), (-2.7, -.7, 3.0), .045, 8)
    with k.ink(c=WHITE, r=.5, e=.6):
        k.box((-2.7, -.7, 2.6), (.62, .06, .62), art={'y': "s_menu" if False else "s_speed" if False else "s_info", 'Y': "s_info"})


def pave_van(k):
    van(k, "liv3")
    with k.at(-3.3, .5, 0, 90):
        P.person(k, "push", top=(.20, .30, .48), legs=(.16, .17, .22), skin=1, cap=(.20, .30, .48))
    with k.ink(c=(.62, .48, .32), r=.8):
        for i in range(3):
            k.box((-4.05, .5, .42 + i * .40), (.52, .62 - i * .06, .39), art={'y': "wood"} if i == 0 else None)
    with k.ink(c=(.7, .14, .1), r=.5):
        k.box((-4.05, .5, .14), (.6, .7, .05)); k.strut((-3.72, .25, .15), (-3.62, .25, 1.2), .04); k.strut((-3.72, .75, .15), (-3.62, .75, 1.2), .04)


# ------------------------------------------------------------------------------------------------ trench
def trench(k, hgt, kind=0):
    """Pivot at road level, wall face at y = 0 looking to -Y here; 10 m along X."""
    z0, z1 = -.6, hgt - .6
    n = 8 if k.lod == 0 else (4 if k.lod == 1 else 2)
    m = max(1, int(round((z1 - z0) / (1.25 if k.lod == 0 else 2.5))))
    with k.ink(c=(.56, .555, .54), r=.72):
        for i in range(n):
            for j in range(m):
                xa, xb = -5 + 10.0 * i / n, -5 + 10.0 * (i + 1) / n
                za, zb = z0 + (z1 - z0) * j / m, z0 + (z1 - z0) * (j + 1) / m
                f = (.02, .02, .98, .98)
                u0, u1 = ((xa + 5) % 5) / 5, ((xa + 5) % 5) / 5 + 10.0 / n / 5
                v0 = (z1 - za) / 5.0
                v1 = (z1 - zb) / 5.0
                b = math.floor(v1 + 1e-4)
                v0, v1 = 1 - min(v0 - b, 1.0), 1 - (v1 - b)
                k.face([(xa, 0, za), (xb, 0, za), (xb, 0, zb), (xa, 0, zb)], "conc", [(u0, v0), (u1, v0), (u1, v1), (u0, v1)], want=(0, -1, 0))
    with k.ink(c=(.50, .495, .48), r=.75):                          # pilaster at the joint
        k.box((-5, -.18, (z0 + z1) / 2), (.7, .36, z1 - z0), .04, sides="xXy")
    with k.ink(c=(.20, .20, .205), r=.7):                           # splash plinth, black with road dirt
        k.box((0, -.10, .35), (10, .2, 1.9), 0, sides="yZ")
    if hgt >= 5:
        lz = min(z1 - .9, 4.9)
        for dz, c in ((.62, (.34, .35, .37)), (.94, (.34, .35, .37))):   # cable trays with their cables
            with k.ink(c=c, r=.5, m=1):
                k.box((0, -.20, lz + dz), (10, .30, .035), bottom=True); k.box((0, -.345, lz + dz + .05), (10, .015, .10), sides="yY")
            if k.lod < 2:
                with k.ink(c=(.07, .07, .075), r=.6):
                    for q in range(3):
                        k.cyl((-5, -.09 - q * .085, lz + dz + .055), (5, -.09 - q * .085, lz + dz + .055), .035, 5, caps=(False, False))
        with k.ink(c=(.42, .43, .45), r=.45, m=1):
            for x in (-3.75, -1.25, 1.25, 3.75):
                k.box((x, -.17, lz + .72), (.05, .36, .60))
        with k.ink(c=DARK, r=.5):                                    # luminaire on a bracket
            k.box((0, -.42, lz + .10), (1.36, .34, .18), .02); k.box((0, -.15, lz + .16), (.10, .3, .08))
        with k.ink(c=SOD if kind != 1 else WARM, e=52.0):
            k.box((0, -.42, lz), (1.26, .26, .04), bottom=True)
        if k.lod < 2:
            with k.ink(c=(.45, .46, .48), r=.5, m=1):
                k.cyl((2.6, -.05, 1.3), (2.6, -.05, lz + .6), .03, 5); k.box((2.6, -.09, 1.45), (.34, .16, .46), .01)
        if kind == 1:
            with k.ink(c=WHITE, r=.4, e=2.2):
                k.face([(-3.5, -.12, 2.3), (-2.1, -.12, 2.3), (-2.1, -.12, 3.7), (-3.5, -.12, 3.7)], "s_phone")
            with k.ink(c=(.72, .20, .08), r=.4):
                k.box((-2.8, -.16, 1.75), (.6, .3, .8), .02)
        elif kind == 2:
            with k.ink(c=(.10, .105, .11), r=.6):
                k.box((3.6, -.03, 2.7), (1.5, .06, 1.9))
            with k.ink(c=(.42, .43, .45), r=.5, m=1):
                for q in range(9 if k.lod == 0 else 4):
                    k.box((3.6, -.08, 1.88 + q * .2 * (1 if k.lod == 0 else 2.2)), (1.4, .10, .05))
            with k.ink(c=(.33, .34, .36), r=.4, m=1):
                k.cyl((-2.4, -.14, z0), (-2.4, -.14, z1), .11, 8, caps=(False, False))
    else:
        with k.ink(c=DARK, r=.5):
            k.box((0, -.24, hgt - 1.35), (.9, .3, .14))
        with k.ink(c=SOD, e=40.0):
            k.box((0, -.24, hgt - 1.43), (.8, .22, .03), bottom=True)


def coping(k):
    with k.ink(c=(.50, .495, .48), r=.7):
        k.box((0, .10, .05), (10.02, .95, .42), .03, bottom=True)
    with k.ink(c=GALV, r=.45, m=1):
        for z in (.62, .95, 1.28):
            k.cyl((-5, .2, z), (5, .2, z), .026, 6, caps=(False, False))
        for i in range(5):
            k.box((-4 + i * 2, .2, .76), (.06, .05, 1.06))


def gantry(k):
    """Pivot on the road axis; faces -Y here = the oncoming cars. Span +-12.6 m."""
    with k.ink(c=(.36, .38, .41), r=.45):
        for s in (-1, 1):
            k.box((s * 12.2, 0, 4.2), (.5, .5, 9.4), .03); k.box((s * 12.2, 0, .1), (1.1, 1.1, .5), .03)
        k.box((0, 0, 8.25), (24.9, .45, .55), .03, bottom=True); k.box((0, .1, 6.95), (24.4, .25, .30), .02, bottom=True)
        for i in range(-5, 6):
            k.box((i * 2.2, 0, 7.6), (.14, .16, 1.1))
    for i in range(4):                                               # lane signals
        x = -7.2 + i * 4.8
        with k.ink(c=BLACK, r=.5):
            k.box((x, -.28, 7.45), (1.62, .34, 1.62), .03, bottom=True)
        with k.ink(c=WHITE, r=.4, e=9.0):
            k.face([(x - .72, -.455, 6.73), (x + .72, -.455, 6.73), (x + .72, -.455, 8.17), (x - .72, -.455, 8.17)], "led_ok" if i in (1, 2) else ("led_80" if i == 0 else "led_ok"))
    with k.ink(c=(.40, .42, .45), r=.5):                              # name board with its lamps
        k.box((0, -.05, 9.75), (9.4, .16, 2.42), .03, bottom=True)
    with k.ink(c=WHITE, r=.4, e=.22):
        k.face([(-4.6, -.14, 8.62), (4.6, -.14, 8.62), (4.6, -.14, 10.9), (-4.6, -.14, 10.9)], "s_tunnel")
        k.face([(6.0, -.24, 8.62), (8.3, -.24, 8.62), (8.3, -.24, 10.92), (6.0, -.24, 10.92)], "s_height"); k.face([(-8.9, -.24, 8.62), (-5.5, -.24, 8.62), (-5.5, -.24, 10.3), (-8.9, -.24, 10.3)], "s_lights")
    for x in (-7.2, -3.0, 0, 3.0, 7.2):
        with k.ink(c=DARK, r=.5):
            k.strut((x, -.2, 8.45), (x, -1.0, 8.40), .06); k.box((x, -1.1, 8.40), (.8, .2, .14))
        with k.ink(c=WARM, e=60.0):
            k.face([(x - .36, -1.05, 8.48), (x + .36, -1.05, 8.48), (x + .36, -.99, 8.42), (x - .36, -.99, 8.42)], want=(0, .5, 1))
    for x in (-9.6, -4.8, 0, 4.8, 9.6):                              # road lamps under the beam
        with k.ink(c=DARK, r=.5):
            k.box((x, .1, 6.74), (1.5, .34, .14))
        with k.ink(c=SOD, e=70.0):
            k.box((x, .1, 6.66), (1.4, .26, .03), bottom=True)
    if k.lod < 2:                                                    # height bar on chains
        with k.ink(c=WHITE, r=.5):
            for i in range(10):
                x = -9 + i * 2
                k.box((x, -1.9, 5.9), (1.96, .10, .20), art={'y': "hazard", 'Y': "hazard"}, bottom=True)
        with k.ink(c=GALV, r=.5, m=1):
            for i in range(6):
                k.strut((-9.5 + i * 3.8, -1.9, 6.0), (-9.5 + i * 3.8, -.3, 7.0), .03)


def portal(src_name, out_name):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.fbx(filepath=KITT + src_name)
    obs = [o for o in bpy.data.objects if o.type == "MESH"]
    for o in obs:
        o.data.transform(o.matrix_world)
        o.matrix_world.identity()
    src = next(o for o in obs if not o.name.startswith("UCX"))
    names = [m.name for m in src.data.materials]
    bm = bmesh.new()
    bm.from_mesh(src.data)
    kill = [f for f in bm.faces if "Neon" in names[f.material_index]]
    print("PORTAL", src_name, names, "cut", len(kill), "of", len(bm.faces))
    bmesh.ops.delete(bm, geom=kill, context='FACES')
    bm.to_mesh(src.data)
    bm.free()
    src.name = src.data.name = out_name
    out = [src]
    for i, u in enumerate(sorted((o for o in obs if o.name.startswith("UCX")), key=lambda o: o.name)):
        u.name = u.data.name = "UCX_%s_%02d" % (out_name, i)
        out.append(u)
    C.export_ue_fbx(os.path.join(OUT, out_name + ".fbx"), out)


PV = dict(ao=1.2, gain=1.6, cell=1.0)
PIECES = [("SM_City_Pave_Vending", pave_vending, PV), ("SM_City_Pave_Cart", pave_cart, PV), ("SM_City_Pave_Stop", pave_stop, PV), ("SM_City_Pave_Walkers", pave_walkers, PV),
          ("SM_City_Pave_Walkers2", pave_walkers2, PV), ("SM_City_Pave_Grocer", pave_grocer, PV), ("SM_City_Pave_Bikes", pave_bikes, PV), ("SM_City_Pave_Van", pave_van, PV)] + \
         [("SM_City_TrenchWall_%02d%s" % (h, "ABC"[q]), (lambda k, h=h, q=q: trench(k, h, q)), dict(ao=1.4, gain=9.0, cell=1.3, rays=20)) for h in (3, 5, 7, 9, 11, 13) for q in ((0,) if h < 5 else (0, 1, 2))] + \
         [("SM_City_TrenchCope", coping, dict(ao=1.0)), ("SM_City_TunnelGantry", gantry, dict(ao=1.6, gain=5.0))]

if __name__ == "__main__":
    a = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    D = dict((n, (f, kw)) for n, f, kw in PIECES)
    if "--preview" in a:
        q = lambda n, *p: (n, D[n][0], D[n][1], p)
        preview([q("SM_City_Pave_" + n, i * 6.2, 0, 0) for i, n in enumerate(("Vending", "Cart", "Stop", "Walkers"))], a[-1] + "_s0.png", (9, -13, 2.6), (9, 0, 1.2), 24, (1900, 900))
        preview([q("SM_City_Pave_" + n, i * 6.2, 0, 0) for i, n in enumerate(("Grocer", "Bikes", "Van", "Walkers2"))], a[-1] + "_s1.png", (9, -13, 2.6), (9, 0, 1.2), 24, (1900, 900))
        preview([q("SM_City_TrenchWall_11" + n, i * 10, 0, 0) for i, n in enumerate("ABCA")] + [q("SM_City_TrenchCope", i * 10, 0, 10.4) for i in range(4)] + [q("SM_City_TunnelGantry", 15, -14, 0)], a[-1] + "_s2.png", (15, -38, 3), (15, 0, 5.4), 24, (1900, 1000))
    else:
        for n, f, kw in PIECES:
            if not a or n in a:
                export(OUT, n, f, **kw)
        if not a or "portals" in a:
            portal("SM_Roadside_TunnelPortal_Entrance.fbx", "SM_City_TunnelPortal_In")
            portal("SM_Roadside_TunnelPortal_Exit.fbx", "SM_City_TunnelPortal_Out")
    print("STREET DONE")
