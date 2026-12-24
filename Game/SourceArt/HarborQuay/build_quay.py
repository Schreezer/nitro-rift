"""Working quay for the bay of Neon Harbor: what breaks the straight shoreline and throws light on the water.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/HarborQuay/build_quay.py

  SM_City_QuayRun_40   40 m of quay edge (local X along it, +Y out over the water, z 0 = coping): kerb, bollards, tyre fenders,
                       two lamps leaning over the water, ladder, railing gaps, a cable reel or a stack of pallets
  SM_City_Jetty_36     36 m finger pier on piles, lamps, moored skiff
  SM_City_Barge        44 m hopper barge, cargo, lit wheelhouse (z 0 = waterline, +X = bow)
  SM_City_Tug          19 m harbor tug, mast lights, lit bridge
Slots of the environment_city group.
"""
import sys
sys.dont_write_bytecode = True
import bpy, math, os, random
from mathutils import Vector
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "assets-src", "environment", "city", "src"))
import lib_city as L
import common as C
from lib_city import MeshBuilder
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "meshes")
FR, MT, PT, WH, AM, RD, CB = "M_Bld_Frame", "M_Bld_Metal", "M_Boat_Paint", "M_Neon_White", "M_Neon_Amber", "M_Neon_Red", "M_Curb"
LT, JT = "M_Quay_Lit", "M_Jetty_Lit"      # concrete that works out its own lamp light (M_Apex_QuayLit; lamp positions = lamp() below)
# Blender +Y becomes UE -Y on export (the axes are mirrored), so everything seaward is built at -Y here.
SEA = -1.0


def strut(mb, a, b, w, m, h=None):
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


def quad(mb, pts, m, s=2.0):
    pts = [Vector(p) for p in pts]
    mb.face(pts, L.box_uv(pts, s), m)


def lamp(mb, x, y, lod, reach=2.6):
    """8 m mast with a head leaning out over the water; the lens looks down and is big enough to stay a point of light at 600 m."""
    strut(mb, (x, y, 0.0), (x, y, 7.4), 0.16, MT)
    strut(mb, (x, y, 7.3), (x, y + SEA * reach, 7.95), 0.10, MT)
    mb.box((x, y + SEA * (reach + 0.35), 7.98), (0.42, 1.0, 0.14), FR, skip_bottom=False)
    mb.box((x, y + SEA * (reach + 0.35), 7.86), (0.40, 0.96, 0.16), AM, skip_bottom=False)
    if lod == 0:
        mb.box((x, y, 0.25), (0.45, 0.45, 0.5), CB)


def tyre(mb, x, y, z, r=0.55, n=10):
    pts = [(math.cos(2 * math.pi * i / n), math.sin(2 * math.pi * i / n)) for i in range(n)]
    for i in range(n):
        a, b = pts[i], pts[(i + 1) % n]
        for r0, r1, y0, y1 in ((r, r, 0.0, 0.26), (r, r * 0.55, 0.26, 0.26)):
            quad(mb, [(x + a[0] * r0, y + SEA * y0, z + a[1] * r0), (x + b[0] * r0, y + SEA * y0, z + b[1] * r0),
                      (x + b[0] * r1, y + SEA * y1, z + b[1] * r1), (x + a[0] * r1, y + SEA * y1, z + a[1] * r1)], FR)


def quay(name, lod):
    mb = MeshBuilder(name)
    mb.box((0, 0.22, 0.30), (40.05, 0.75, 0.60), LT, uv_scale=2.0, skip_bottom=False)     # kerb: covers the old edge tube
    quad(mb, [(-20.02, 0.55, 0.07), (20.02, 0.55, 0.07), (20.02, 7.0, 0.07), (-20.02, 7.0, 0.07)], LT)                # apron
    quad(mb, [(-20.02, -0.17, -3.6), (20.02, -0.17, -3.6), (20.02, -0.17, 0.05), (-20.02, -0.17, 0.05)], LT)      # wall to the water
    for x in (-13.0, 9.0):
        lamp(mb, x, 1.5, lod)
    if lod < 2:
        for k in range(5):
            x = -17.0 + k * 8.2
            mb.cylinder(Vector((x, 1.25, 0.0)), 0.24, 0.55, 8, MT, r_top=0.20)
            mb.cylinder(Vector((x, 1.25, 0.5)), 0.34, 0.16, 8, MT)
    if lod == 0:
        for k in range(9):
            tyre(mb, -18.0 + k * 4.4, -0.16, -0.9 - 0.15 * (k % 3))
        for s in (-0.25, 0.25):
            strut(mb, (4.0 + s, -0.22, -2.8), (4.0 + s, -0.22, 0.95), 0.06, MT)
        for k in range(8):
            strut(mb, (3.75, -0.22, -2.6 + k * 0.4), (4.25, -0.22, -2.6 + k * 0.4), 0.05, MT)
        for i in range(4):                                                                 # pallets under a sheet
            mb.box((-5.5 + 1.5 * (i % 2), 3.4, 0.5 + 0.95 * (i // 2)), (1.25, 1.1, 0.9), PT, rot_z=0.06 * i)
        mb.box((14.5, 3.2, 0.95), (1.7, 0.75, 1.9), PT)                                    # switch cabinet
        mb.box((14.5, 2.8, 1.62), (0.5, 0.05, 0.12), AM, skip_bottom=False)
    return mb.finish()


def jetty(name, lod):
    mb = MeshBuilder(name)
    ln, w = 36.0, 3.6
    mb.box((0, SEA * ln / 2, -0.16), (w, ln, 0.32), JT, uv_scale=2.0, skip_bottom=False)
    for s in (-1, 1):
        strut(mb, (s * w / 2, 0, 0.10), (s * w / 2, SEA * ln, 0.10), 0.22, FR)
    n = 7 if lod == 0 else 4
    for k in range(n):
        y = SEA * (2.0 + k * (ln - 3.0) / (n - 1))
        for s in (-1, 1):
            mb.cylinder(Vector((s * (w / 2 + 0.12), y, -6.5)), 0.22, 6.9 + (0.9 if k % 2 == 0 else 0.0), 7, FR)
        if lod == 0:
            strut(mb, (-w / 2, y, -2.2), (w / 2, y, -0.4), 0.10, FR)
    for y in (0.45, 0.97):
        lamp(mb, 1.5, SEA * ln * y, lod, 0.9)
    mb.box((-1.4, SEA * ln, 1.15), (0.14, 0.14, 2.3), MT)
    mb.box((-1.4, SEA * ln, 2.4), (0.3, 0.3, 0.3), RD, skip_bottom=False)
    if lod < 2:                                                                             # skiff alongside
        hull(mb, 5.2, 1.9, 0.75, -2.35, (3.2, SEA * 21.0), 90.0, FR, PT, 5 if lod else 7)
    return mb.finish()


def hull(mb, ln, bm, fb, z0, at, yaw, m_low, m_top, n, sheer=0.35, draft=0.5, stern=0.85):
    """Boat hull: n stations, pointed bow (+X), a dark lower strake and a painted upper one, deck with a bulwark."""
    ca, sa = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))

    def P(x, y, z):
        return Vector((at[0] + x * ca - y * sa, at[1] + x * sa + y * ca, z0 + z))
    st = []
    for i in range(n):
        t = i / (n - 1.0)
        x = -ln / 2 + ln * t
        half = bm / 2 * (stern + (1 - stern) * min(1.0, t * 4.0)) * (1.0 - max(0.0, (t - 0.68) / 0.32) ** 2.2)
        zt = fb + sheer * max(0.0, (t - 0.45) / 0.55) ** 2
        st.append((x, max(half, 0.02), zt))
    for a, b in zip(st, st[1:]):
        for s in (-1, 1):
            rows = [(-draft, 0.72), (fb * 0.42, 0.97), (1.0, 1.0)]
            for (za, fa), (zb, fbk), m in ((rows[0], rows[1], m_low), (rows[1], rows[2], m_top)):
                z = lambda q, r: r if r < 0.999 else q[2]
                f = [P(a[0], s * a[1] * fa, z(a, za)), P(b[0], s * b[1] * fa, z(b, za)), P(b[0], s * b[1] * fbk, z(b, zb)), P(a[0], s * a[1] * fbk, z(a, zb))]
                if s > 0:
                    f.reverse()
                mb.face(f, L.box_uv(f, 2.0), m)
        dk = 0.45 if fb > 1.2 else 0.12
        f = [P(a[0], -a[1] * 0.97, a[2] - dk), P(b[0], -b[1] * 0.97, b[2] - dk), P(b[0], b[1] * 0.97, b[2] - dk), P(a[0], a[1] * 0.97, a[2] - dk)]
        mb.face(f, L.box_uv(f, 2.0), m_low)
    a = st[0]
    f = [P(a[0], a[1] * 0.72, -draft), P(a[0], -a[1] * 0.72, -draft), P(a[0], -a[1], a[2]), P(a[0], a[1], a[2])]
    f.reverse()
    mb.face(f, L.box_uv(f, 2.0), m_top)


def windows(mb, x0, x1, y0, y1, z0, z1, n, lit=1.0):
    """A band of lit panes right round a wheelhouse, with pillars between them."""
    def band(p, q, k):
        p, q = Vector(p), Vector(q)
        o = (q - p).normalized().cross(Vector((0, 0, 1))) * 0.03
        for i in range(k):
            a, b = p + (q - p) * ((i + 0.12) / k), p + (q - p) * ((i + 0.88) / k)
            f = [Vector((a.x, a.y, z0)) + o, Vector((b.x, b.y, z0)) + o, Vector((b.x, b.y, z1)) + o, Vector((a.x, a.y, z1)) + o]
            mb.face(f, [(0, 0), (1, 0), (1, 1), (0, 1)], AM if lit < 1.0 else WH)
    band((x0, y0, 0), (x1, y0, 0), n)
    band((x1, y0, 0), (x1, y1, 0), max(2, n - 1))
    band((x1, y1, 0), (x0, y1, 0), n)
    band((x0, y1, 0), (x0, y0, 0), max(2, n - 1))


def barge(name, lod):
    mb = MeshBuilder(name)
    hull(mb, 44.0, 10.5, 2.6, 0.0, (0, 0), 0.0, FR, PT, (12, 7, 5)[lod], sheer=0.8, draft=0.6, stern=0.95)
    mb.box((3.0, 0, 2.9), (24.0, 8.0, 1.3), FR)
    rng = random.Random(4)
    if lod < 2:
        for k in range(6):
            mb.box((-7.0 + k * 4.0, 0, 3.9), (3.7, 7.4, 0.7 + 0.5 * rng.random()), PT, rot_z=0.0)
    mb.box((-16.5, 0, 4.0), (5.2, 7.6, 3.4), PT)
    mb.box((-16.8, 0, 6.9), (3.8, 5.6, 2.4), PT)
    mb.box((-16.8, 0, 8.2), (4.6, 6.4, 0.2), FR)
    windows(mb, -18.7, -14.9, -2.8, 2.8, 6.9, 7.7, 4)
    if lod == 0:
        for y in (-2.4, 0.2, 2.4):
            mb.box((-13.85, y, 4.6), (0.06, 0.5, 0.5), AM, skip_bottom=False)
        for x in (-20.5, 19.0):
            for y in (-4.6, 4.6):
                strut(mb, (x, y, 2.4), (x, y, 3.5), 0.08, MT)
    strut(mb, (-16.8, 0, 8.2), (-16.8, 0, 12.0), 0.14, MT)
    mb.box((-16.8, 0, 12.1), (0.34, 0.34, 0.34), WH, skip_bottom=False)
    strut(mb, (18.5, 0, 3.0), (18.5, 0, 7.0), 0.12, MT)
    mb.box((18.5, 0, 7.1), (0.3, 0.3, 0.3), RD, skip_bottom=False)
    return mb.finish()


def tug(name, lod):
    mb = MeshBuilder(name)
    hull(mb, 19.0, 6.4, 1.9, 0.0, (0, 0), 0.0, FR, PT, (11, 7, 5)[lod], sheer=1.3, draft=0.6, stern=0.9)
    mb.box((0.6, 0, 2.7), (7.4, 4.4, 2.2), PT)
    mb.box((1.6, 0, 4.9), (3.8, 3.8, 2.3), PT)
    mb.box((1.6, 0, 6.15), (4.5, 4.5, 0.18), FR)
    windows(mb, -0.3, 3.5, -1.9, 1.9, 4.75, 5.65, 4)
    mb.cylinder(Vector((-1.9, 0, 3.8)), 0.62, 2.9, 10 if lod == 0 else 6, FR, r_top=0.55)
    if lod == 0:
        for y in (-2.21, 2.21):
            for x in (-1.6, 0.6, 2.8):
                mb.box((x, y, 3.0), (0.42, 0.05, 0.42), AM, skip_bottom=False)
        for k in range(7):
            tyre(mb, -6.5 + k * 2.1, SEA * 3.0, 1.2, 0.5, 8)
        mb.box((-6.6, 0, 1.9), (1.2, 1.8, 1.0), MT)
    strut(mb, (0.9, 0, 6.2), (0.6, 0, 10.6), 0.13, MT)
    for z in (8.4, 9.5, 10.6):
        mb.box((0.75 - 0.05 * (z - 8.4), 0, z), (0.28, 0.28, 0.24), WH, skip_bottom=False)
    mb.box((1.6, SEA * 2.3, 6.0), (0.3, 0.12, 0.24), RD, skip_bottom=False)
    return mb.finish()


C.reset_scene()
os.makedirs(OUT, exist_ok=True)
for lod in range(3):
    sfx = "" if lod == 0 else "_LOD%d" % lod
    for nm, fn in (("SM_City_QuayRun_40", quay), ("SM_City_Jetty_36", jetty), ("SM_City_Barge", barge), ("SM_City_Tug", tug)):
        ob = fn(nm + sfx, lod)
        L.triangulate(ob)
        C.shade_smooth(ob, 30)
        mn, mx = C.bounds([ob])
        print("QUAY", ob.name, L.tris(ob), [round(v, 2) for v in mn], [round(v, 2) for v in mx])
        L.export(ob, os.path.join(OUT, ob.name + ".fbx"), [])
if "--render" in sys.argv:
    for o in bpy.data.objects:
        o.hide_render = "_LOD" in o.name
    place = {"SM_City_QuayRun_40": (0, 0, 2.9), "SM_City_Jetty_36": (30, 0, 2.5), "SM_City_Barge": (-4, -9, 0), "SM_City_Tug": (52, -8, 0)}
    for k, v in place.items():
        bpy.data.objects[k].location = v
    cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam")); bpy.context.collection.objects.link(cam)
    cam.location = (34, -58, 20); cam.rotation_euler = (Vector((10, -4, 1)) - Vector(cam.location)).to_track_quat("-Z", "Y").to_euler()
    bpy.context.scene.camera = cam
    sun = bpy.data.objects.new("sun", bpy.data.lights.new("sun", "SUN")); sun.data.energy = 2.0; sun.rotation_euler = (0.9, 0.2, -0.5); bpy.context.collection.objects.link(sun)
    r = bpy.context.scene.render; r.resolution_x, r.resolution_y = 1600, 900; r.filepath = sys.argv[-1]
    bpy.ops.render.render(write_still=True)
print("QUAY DONE")
