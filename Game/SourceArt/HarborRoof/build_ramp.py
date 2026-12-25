"""The rooftop jump's steelwork, over the kit's roofs (same pivots): 

  SM_City_JumpRamp     take-off ramp in SM_SP_Rooftop_Takeoff's frame (foot x 38, lip x 54, 2.82 m up, 14 m wide)
  SM_City_LandRamp     receiving ramp, sloped nose and crash cushions in SM_SP_Rooftop_Landing's frame (nose x -0.2, foot x 26)
  SM_City_KickDeck     plate deck of the canyon's billboard kicker, in SM_SP_BreakBillboard_LaunchRamp's frame (foot x 0, lip x 16, 3.2 m up)
  SM_SP_BreakBillboard_LaunchRamp  the kit's kicker without its stretched deck and neon arrows, collision as it was
  SM_SP_Rooftop_Takeoff  the kit's roof A without its old ramp (stretched chequer strip, neon beams), collision as it was

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/HarborRoof/build_ramp.py [-- --preview out.png]
"""
import sys
sys.dont_write_bytecode = True
import os, math
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "HarborLine"))
import bpy, bmesh
import harbor_kit as H
from harbor_kit import *
OUT = os.path.join(HERE, "meshes")
K0, K1, KH, RW = 38.0, 54.0, 16.0 * math.tan(math.radians(10.0)), 7.0
LR0, LR1, LRH, LW = 2.0, 26.0, 2.5, 8.0


def deck_quads(k, slot, x0, x1, z0, z1, hw, n, m, up=0.012):
    """Deck surface; UV0 = 0..1 along and across the art."""
    n, m = max(1, n >> k.lod), max(1, m >> k.lod)
    with k.ink(c=WHITE, r=.5, slot=slot):
        for i in range(n):
            for j in range(m):
                a, b = i / n, (i + 1) / n
                c, d = j / m, (j + 1) / m
                P = lambda u, v: (x0 + (x1 - x0) * u, -hw + 2 * hw * v, z0 + (z1 - z0) * u + up)
                k.face([P(a, c), P(b, c), P(b, d), P(a, d)], uvs=[(a, c), (b, c), (b, d), (a, d)], raw_uv=True, want=(0, 0, 1))


def floodpost(k, x, y, z, aim, h=2.6):
    """Work light on a post outside the lane, head turned on to the deck."""
    s = 1 if y > 0 else -1
    with k.ink(c=DARK, r=.5):
        k.box((x, y, z + .05), (.4, .4, .1)); k.box((x, y, z + h / 2), (.09, .09, h))
        k.box((x, y - s * .10, z + h), (.72, .20, .34), .02, bottom=True)
    with k.ink(c=WARM, e=46.0):
        q = [(x - .32, y - s * .205, z + h - .16), (x + .32, y - s * .205, z + h - .16), (x + .32, y - s * .15, z + h + .14), (x - .32, y - s * .15, z + h + .14)]
        k.face(q, want=(0, -s, -.5))
        k.face([(x - .32, y - s * .02, z + h - .175), (x + .32, y - s * .02, z + h - .175), (x + .32, y - s * .2, z + h - .175), (x - .32, y - s * .2, z + h - .175)], want=(0, 0, -1))


def side_rail(k, x0, z0, x1, z1, hw):
    """Painted edge beam with a scuffed hazard face, rub rail and gussets."""
    for s in (-1, 1):
        y = s * (hw + .16)
        with k.ink(c=(.80, .56, .08), r=.45):
            k.strut((x0, y, z0 - .06), (x1, y, z1 - .06), .30, .44)
        with k.ink(c=WHITE, r=.55):
            n = max(1, int((x1 - x0) / 2) >> k.lod)
            for i in range(n):
                a, b = i / n, (i + 1) / n
                P = lambda t, dz: (x0 + (x1 - x0) * t, s * (hw + .315), z0 + (z1 - z0) * t - .06 + dz)
                k.face([P(a, -.2), P(b, -.2), P(b, .2), P(a, .2)], "hazard", want=(0, s, 0))
        with k.ink(c=STEEL, r=.35, m=1):
            k.strut((x0, y, z0 + .175), (x1, y, z1 + .175), .20, .03)


def jump_ramp(k):
    t = KH / (K1 - K0)
    deck_quads(k, "M_City_RampDeck", K0 - .25, K1, 0.0, KH, RW, 16, 14)
    side_rail(k, K0, 0.05, K1, KH + .05, RW)
    with k.ink(c=STEEL, r=.4, m=1):                              # hinge plate at the foot, lip bar
        k.box((K0 - .28, 0, .018), (.5, 2 * RW, .03), sides="xZyY")
        k.box((K1 - .02, 0, KH - .10), (.10, 2 * RW + .3, .24), bottom=True)
    with k.ink(c=(.17, .18, .20), r=.6):                         # frames under the deck, seen from the gap
        for i in range(1, 9):
            x = K0 + i * 2.0 - .2
            z = (x - K0) * t
            k.box((x, 0, z - .16), (.16, 2 * RW, .28), bottom=True)
            for y in (-6.9, -3.5, 0, 3.5, 6.9):
                if z > .5:
                    k.box((x, y, (z - .3) / 2), (.16, .16, z - .3))
            if z > .9 and k.lod < 2:
                for y in (-6.9, -3.5, 0, 3.5):
                    k.strut((x, y, .1), (x, y + 3.4, z - .35), .07)
        for y in (-6.9, -3.5, 0, 3.5, 6.9):
            k.strut((K0 + 1, y, t * 1.0 - .34), (K1 - .1, y, KH - .34), .14, .24)
    with k.ink(c=(.055, .057, .06), r=.8):
        k.face([(K0, -RW, -.01), (K1, -RW, KH - .02), (K1, RW, KH - .02), (K0, RW, -.01)], want=(0, 0, -1))
    with k.ink(c=(1.0, .55, .10), e=11.0):                       # lip markers sunk in the bar: where the deck ends, seen from the car
        for i in range(9):
            k.box((K1 - .10, -6.4 + i * 1.6, KH + .032), (.10, .42, .03))
    # lamps with a job: two pairs of floods wash the deck, amber beacons stand on the lip's corners
    if True:
        for s in (-1, 1):
            for x in (41.0, 50.0):
                floodpost(k, x, s * 8.62, 0.0, 0, (x - K0) * t + 3.4)
            with k.ink(c=DARK, r=.5):
                k.box((K1 - .4, s * 8.62, (KH + 1.0) / 2 + .2), (.14, .14, KH + 1.4))
            with k.ink(c=(1.0, .48, .06), e=30.0):
                k.cyl((K1 - .4, s * 8.62, KH + 1.6), (K1 - .4, s * 8.62, KH + 1.86), .12, 10)
    with k.ink(c=(.72, .72, .69), r=.55):                        # painted arrows on the roof before the ramp (they were neon tubes)
        for x in (10, 18, 26, 33.5):
            for s in (-1, 1):
                k.face([(x + 1.1, 0, .012), (x + 1.7, 0, .012), (x + .3, s * 2.6, .012), (x - .3, s * 2.6, .012)], want=(0, 0, 1))


def cushion(k, x0, x1, y, hw, h):
    """Crash cushion: ribbed plough that turns a car aside before the post behind it."""
    n = 5 if k.lod == 0 else 2
    for i in range(n):
        a, b = i / n, (i + 1) / n
        xa, xb = x0 + (x1 - x0) * a, x0 + (x1 - x0) * b - .05
        wa, wb = .18 + (hw - .18) * a, .18 + (hw - .18) * b
        za, zb = .55 + (h - .55) * a, .55 + (h - .55) * b
        with k.ink(c=(.86, .64, .08) if i % 2 == 0 else (.09, .09, .10), r=.55):
            A = [(xa, y - wa, .05), (xa, y + wa, .05), (xa, y + wa, za), (xa, y - wa, za)]
            B = [(xb, y - wb, .05), (xb, y + wb, .05), (xb, y + wb, zb), (xb, y - wb, zb)]
            k.face(A, want=(-1, 0, 0))
            for j, w in ((0, (0, 0, -1)), (1, (0, 1, 0)), (2, (0, 0, 1)), (3, (0, -1, 0))):
                q = (j + 1) % 4
                k.face([A[j], A[q], B[q], B[j]], want=w)
    with k.ink(c=WHITE, r=.4):
        k.face([(x0 - .012, y - .17, .12), (x0 - .012, y + .17, .12), (x0 - .012, y + .17, .5), (x0 - .012, y - .17, .5)], "s_warn", want=(-1, 0, 0))


def land_ramp(k):
    deck_quads(k, "M_City_LandDeck", LR0 - .02, LR1 + .11, LRH, 0.0, LW, 20, 14)
    side_rail(k, LR0, LRH + .05, LR1, 0.05, LW)
    with k.ink(c=WHITE, r=.55):                                  # sloped nose toward the gap
        for i in range(8 if k.lod == 0 else 4):
            n = 8 if k.lod == 0 else 4
            y0, y1 = -LW + 2 * LW * i / n, -LW + 2 * LW * (i + 1) / n
            k.face([(-.18, y1, .02), (-.18, y0, .02), (LR0, y0, LRH), (LR0, y1, LRH)], "hazard", want=(-1, 0, .5))
    with k.ink(c=(.16, .17, .19), r=.6):
        for s in (-1, 1):
            k.face([(-.18, s * LW, .02), (LR0, s * LW, .02), (LR0, s * LW, LRH)], want=(0, s, 0))
    with k.ink(c=STEEL, r=.35, m=1):
        k.box((LR0, 0, LRH + .005), (.12, 2 * LW, .06))
    with k.ink(c=(1.0, .55, .10), e=11.0):
        for i in range(10):
            k.box((LR0 - .10, -7.2 + i * 1.6, LRH - .03), (.08, .42, .05))
    for s in (-1, 1):
        cushion(k, 73.0, 80.7, s * 10.2, 1.22, 3.0)              # before the sign's pylons
        for x in (6.0, 19.0):
            floodpost(k, x, s * 9.15, 0.0, 0, LRH * (1 - x / LR1) + 3.0)
    with k.ink(c=(.72, .72, .69), r=.55):                        # landing zone paint
        for x in (34, 42, 50, 58):
            for s in (-1, 1):
                k.face([(x + 1.1, 0, .012), (x + 1.7, 0, .012), (x + .3, s * 2.4, .012), (x - .3, s * 2.4, .012)], want=(0, 0, 1))


def kick_deck(k):
    deck_quads(k, "M_City_KickDeck", 0.0, 16.0, 0.0, 3.2, 5.0, 16, 10, up=0.004)
    with k.ink(c=STEEL, r=.4, m=1):
        k.box((15.98, 0, 3.10), (.10, 10.0, .22), bottom=True)


KIT = "/Users/chirag13/development/racing-game/assets-src/environment/setpieces/rooftop/SM_SP_Rooftop_Takeoff.fbx"


def islands(bm):
    seen = set()
    for v in list(bm.verts):
        if v in seen:
            continue
        stack, isl = [v], []
        seen.add(v)
        while stack:
            a = stack.pop()
            isl.append(a)
            for e in a.link_edges:
                b = e.other_vert(a)
                if b not in seen:
                    seen.add(b)
                    stack.append(b)
        if isl[0].link_faces:
            yield isl, [min(p.co[i] for p in isl) for i in range(3)], [max(p.co[i] for p in isl) for i in range(3)], isl[0].link_faces[0].material_index


def takeoff():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.fbx(filepath=KIT)
    obs = [o for o in bpy.data.objects if o.type == "MESH"]
    for o in obs:
        o.data.transform(o.matrix_world)
        o.matrix_world.identity()
    src = next(o for o in obs if not o.name.startswith("UCX"))
    names = [m.name for m in src.data.materials]
    bm = bmesh.new()
    bm.from_mesh(src.data)
    n0, kill = len(bm.faces), []
    for isl, lo, hi, m in islands(bm):
        my = max(abs(lo[1]), abs(hi[1]))
        ramp = lo[0] > 37.7 and hi[0] < 54.4 and my < 7.95 and lo[2] > -.4 and hi[2] < 3.9
        neon = names[m] == "M_SP_Neon" and my < 8.35 and lo[2] > -.1 and hi[2] < 3.9
        bars = names[m] == "M_SP_Lamp" and my < 7.2 and lo[2] > -.1 and hi[2] < .2
        if ramp or neon or bars:
            kill += isl
    bmesh.ops.delete(bm, geom=kill, context='VERTS')
    print("TAKEOFF kept", len(bm.faces), "of", n0)
    bm.to_mesh(src.data)
    bm.free()
    C.export_ue_fbx(os.path.join(OUT, "SM_SP_Rooftop_Takeoff.fbx"), [src] + sorted((o for o in obs if o.name.startswith("UCX")), key=lambda o: o.name))


def launch_ramp():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.fbx(filepath=os.path.join(os.path.dirname(KIT), "..", "billboard", "SM_SP_BreakBillboard_LaunchRamp.fbx"))
    obs = [o for o in bpy.data.objects if o.type == "MESH"]
    for o in obs:
        o.data.transform(o.matrix_world)
        o.matrix_world.identity()
    src = next(o for o in obs if not o.name.startswith("UCX"))
    names = [m.name for m in src.data.materials]
    bm = bmesh.new()
    bm.from_mesh(src.data)
    n0 = len(bm.faces)
    neon = [f for f in bm.faces if names[f.material_index].startswith("M_SP_Neon")]
    top = [f for f in bm.faces if f not in neon and f.normal.z > .9 and max(abs(v.co.y) for v in f.verts) < 5.05 and f.calc_area() > 40]
    print("LAUNCH faces", n0, "neon", len(neon), "deck", len(top), names)
    bmesh.ops.delete(bm, geom=neon + top, context="FACES")
    bm.to_mesh(src.data)
    bm.free()
    C.export_ue_fbx(os.path.join(OUT, "SM_SP_BreakBillboard_LaunchRamp.fbx"), [src] + sorted((o for o in obs if o.name.startswith("UCX")), key=lambda o: o.name))


if __name__ == "__main__":
    if "--preview" in sys.argv:
        o = sys.argv[-1]
        preview([("SM_City_JumpRamp", jump_ramp, dict(ao=2.0, gain=9.0), (0, 0, 0))], o + "_r0.png", (31, -4, 3.4), (50, 1, 1.6), 24, (1500, 900))
        preview([("SM_City_JumpRamp", jump_ramp, dict(ao=2.0, gain=9.0), (0, 0, 0))], o + "_r1.png", (62, -13, 4), (50, 0, 1.4), 28, (1500, 900))
        preview([("SM_City_LandRamp", land_ramp, dict(ao=2.0, gain=9.0), (0, 0, 0))], o + "_r2.png", (-14, -8, 7), (10, 0, 1), 26, (1500, 900))
        preview([("SM_City_LandRamp", land_ramp, dict(ao=2.0, gain=9.0), (0, 0, 0))], o + "_r3.png", (64, -3, 2.4), (80, -7, 1.4), 26, (1500, 900))
    else:
        if "--kick" in sys.argv:
            export(OUT, "SM_City_KickDeck", kick_deck, lods=1, ao=0.0, gain=9.0)
            launch_ramp()
            sys.exit(0)
        export(OUT, "SM_City_JumpRamp", jump_ramp, ao=2.0, gain=9.0)
        export(OUT, "SM_City_LandRamp", land_ramp, ao=2.0, gain=9.0)
        export(OUT, "SM_City_KickDeck", kick_deck, lods=1, ao=0.0, gain=9.0)
        launch_ramp()
        takeoff()
    print("RAMP DONE")
