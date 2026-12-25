"""The rooftop after the big jump, rebuilt where it looked crude: SM_SP_Rooftop_Landing from the set-piece kit with

  * the hotel sign's two 42 m lattice masts (5 cm braces: at speed they broke up into hanging black dashes) and its two back trusses
    replaced by clad steel pylons and box girders that stay one clean shape at any distance;
  * (both as SM_SP_Rooftop_Tower, placed at the same pivot)
  * the water tower replaced by a real one: staves, hoops, a ring beam on braced legs, a shingled cone roof, ladder and pipework,
    with a lamp under the platform.
Everything else, the collision hulls included, is the kit's mesh as it stands.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/HarborRoof/build_roof.py [-- --render out.png]
"""
import sys
sys.dont_write_bytecode = True
import bpy, bmesh, math, os
from mathutils import Vector
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
KIT = os.path.join(ROOT, "assets-src", "environment", "setpieces")
sys.path.insert(0, os.path.join(KIT, "src"))
import sp_lib as S
import common as C
from sp_lib import V, T, R
NAME = "SM_SP_Rooftop_Landing"
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "meshes")

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.fbx(filepath=os.path.join(KIT, "rooftop", NAME + ".fbx"))
src = bpy.data.objects[NAME]
ucx = sorted((o for o in bpy.data.objects if o.name.startswith("UCX_")), key=lambda o: o.name)
for o in [src] + ucx:                       # centimetre import scale into the data
    o.data.transform(o.matrix_world)
    o.matrix_world.identity()

# ---- cut the old parts out, island by island
bm = bmesh.new()
bm.from_mesh(src.data)
seen, kill, tris0 = set(), [], len(bm.faces)
names = [m.name for m in src.data.materials]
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
    if not isl[0].link_faces:
        continue
    lo = [min(p.co[i] for p in isl) for i in range(3)]
    hi = [max(p.co[i] for p in isl) for i in range(3)]
    trim = names[isl[0].link_faces[0].material_index] == "M_SP_Trim"
    post = trim and lo[0] > 80.7 and hi[0] < 83.4 and 8.8 < min(abs(lo[1]), abs(hi[1])) and max(abs(lo[1]), abs(hi[1])) < 11.6 and hi[2] < 42.8
    girder = trim and lo[0] > 82.0 and hi[0] < 84.0 and lo[2] > 32.5 and hi[2] < 43.2 and max(hi[i] - lo[i] for i in (0, 2)) < 1.5
    tank = trim and lo[0] > 67.0 and hi[0] < 73.0 and lo[1] > 13.0 and hi[1] < 19.0
    # the receiving ramp (stretched chequer strip, pink hatch, neon beams and arrows): SM_City_LandRamp of build_ramp.py stands there
    my = max(abs(lo[1]), abs(hi[1]))
    mat = names[isl[0].link_faces[0].material_index]
    ramp = lo[0] > -0.2 and hi[0] < 26.4 and my < 8.75 and lo[2] > -0.35 and hi[2] < 3.3 and mat != "M_SP_Concrete" and mat != "M_SP_Asphalt"
    paint = mat in ("M_SP_Neon", "M_SP_Lamp") and my < 7.2 and lo[2] > -0.1 and hi[2] < 0.2
    if post or girder or tank or ramp or paint:
        kill += isl
print("ROOF cut", len(kill), "verts")
bmesh.ops.delete(bm, geom=kill, context='VERTS')
bm.to_mesh(src.data)
bm.free()

mb = S.MB("SM_SP_Rooftop_Tower")
LANE = 8.0
SX, SZ = 82.0, 38.0

# ---- pylons: a clad box column with a shadow gap on every face, flanges, a service riser and one line of light
for s in (-1, 1):
    y = s * (LANE + 2.2)
    mb.box((2.0, 2.0, 0.5), T(SX, y, 0.85), "trim:dark")
    # The columns end under the sign; behind it a lighter post carries on. In front of it they hid two letters (the N and the T).
    TOP = SZ - 4.75
    mb.box((1.10, 1.10, TOP - 0.6), T(SX, y, 0.6 + (TOP - 0.6) / 2), "trim:black")           # core, seen in the gaps
    for ax, ay in ((1, 1), (1, -1), (-1, -1), (-1, 1)):                                      # four corner plates
        mb.box((0.62, 0.62, TOP - 0.9), T(SX + ax * 0.36, y + ay * 0.36, 0.9 + (TOP - 0.9) / 2), "trim:dark")
    for z in (1.4, 9.0, 17.0, 25.0, TOP):                                         # bolted flanges
        mb.box((1.62, 1.62, 0.34), T(SX, y, z), "trim:galv")
    mb.cyl(V(SX + 0.95, y, 0.4), V(SX + 0.95, y, TOP), 0.09, 8, "trim:galv")            # riser
    mb.box((0.10, 0.09, 21.0), T(SX - 0.70, y, 21.0), "neon:amber")
    mb.box((2.9, 1.1, 0.5), T(SX + 0.7, y, TOP + 0.35), "trim:dark")                            # corbel back to the post
    mb.box((0.62, 0.62, 9.6), T(SX + 1.65, y, TOP + 0.6 + 4.8), "trim:dark")
    mb.box((1.9, 0.18, 0.18), T(SX + 0.85, y, SZ + 4.9), "trim:galv")                          # arm of the red lamp

# ---- box girders behind the sign, with stiffeners and struts to the sign's back
for z in (SZ - 4.3, SZ + 4.3):
    mb.box((0.62, 2 * LANE + 7.0, 0.72), T(SX + 0.95, 0, z), "trim:dark")
    for k in range(-5, 6):
        mb.box((0.70, 0.10, 0.80), T(SX + 0.95, k * 2.2, z), "trim:galv")
for k in range(-2, 3):
    mb.box((0.30, 0.30, 8.0), T(SX + 0.95, k * 5.0, SZ), "trim:dark")

# ---- water tower
cx, cy, r, leg, h = 70.0, 16.0, 2.35, 3.7, 4.1
P = lambda a, rr, z: V(cx + math.cos(a) * rr, cy + math.sin(a) * rr, z)
for k in range(6):
    a0, a1 = 2 * math.pi * (k + 0.5) / 6, 2 * math.pi * (k + 1.5) / 6
    mb.box((0.55, 0.55, 0.22), T(*P(a0, r * 0.86, 0.11)) @ R(0, 0, math.degrees(a0)), "concrete")
    mb.beam(P(a0, r * 0.86, 0.2), P(a0, r * 0.80, leg), 0.22, 0.22, "trim:dark")
    mb.beam(P(a0, r * 0.84, leg * 0.52), P(a1, r * 0.84, leg * 0.52), 0.10, 0.16, "trim:dark")
    mb.beam(P(a0, r * 0.85, 0.35), P(a1, r * 0.83, leg * 0.50), 0.09, 0.09, "trim:rust")
    mb.beam(P(a0, r * 0.83, leg * 0.54), P(a1, r * 0.81, leg - 0.15), 0.09, 0.09, "trim:rust")
mb.cyl(V(cx, cy, leg), V(cx, cy, leg + 0.24), r + 0.50, 18, "trim:dark")                     # ring beam and walkway
for k in range(18):
    a = 2 * math.pi * k / 18
    if k % 2 == 0:
        mb.beam(P(a, r + 0.42, leg + 0.2), P(a, r + 0.42, leg + 1.2), 0.06, 0.06, "trim:galv")
    b = 2 * math.pi * (k + 1) / 18
    mb.beam(P(a, r + 0.42, leg + 1.18), P(b, r + 0.42, leg + 1.18), 0.07, 0.07, "trim:galv")
z0, z1 = leg + 0.24, leg + 0.24 + h
STAVES = 30
for k in range(STAVES):                                                                       # staves: each its own plank, gaps between
    a = 2 * math.pi * (k + 0.5) / STAVES
    w = 2 * math.pi * r / STAVES * 0.93
    off = 0.025 * ((k * 7) % 3)
    mb.box((0.14, w, h - 0.06 * ((k * 5) % 3)), T(*P(a, r - 0.07 + off, z0 + h / 2)) @ R(0, 0, math.degrees(a)), "trim:wood")
mb.cyl(V(cx, cy, z0), V(cx, cy, z1 - 0.1), r - 0.12, 15, "trim:black", caps=False)
for z in (0.25, 0.8, 1.45, 2.2, 3.05, 3.8):                                                   # hoops, closer together low down
    mb.cyl(V(cx, cy, z0 + z), V(cx, cy, z0 + z + 0.09), r + 0.09, 30, "trim:rust")
rings = [(r + 0.42, z1 - 0.08), (r + 0.40, z1 + 0.06), (r * 0.66, z1 + 0.62), (r * 0.64, z1 + 0.70), (r * 0.30, z1 + 1.24), (r * 0.28, z1 + 1.30), (0.12, z1 + 1.62)]
mb.loft([[P(2 * math.pi * i / 15, rr, z) for i in range(15)] for rr, z in rings], "trim:dark")
mb.cyl(V(cx, cy, z1 + 1.5), V(cx, cy, z1 + 2.1), 0.14, 8, "trim:galv")
mb.cyl(V(cx + 0.5, cy - 0.4, 0.0), V(cx + 0.5, cy - 0.4, leg + 0.1), 0.16, 8, "trim:galv")     # riser pipe
ly = cy - r - 0.62                                                                              # ladder on the lane side
for s in (-0.24, 0.24):
    mb.beam(V(cx - 0.9 + s, ly, 0), V(cx - 0.9 + s, ly, z1 + 0.2), 0.07, 0.07, "trim:galv")
for k in range(int((z1 - 0.3) / 0.45)):
    mb.beam(V(cx - 1.14, ly, 0.4 + k * 0.45), V(cx - 0.66, ly, 0.4 + k * 0.45), 0.05, 0.05, "trim:galv")
for a in (math.pi * 1.25, math.pi * 1.75):                                                      # bulkhead lamps under the platform
    mb.box((0.34, 0.34, 0.16), T(*P(a, r + 0.2, leg - 0.10)), "lamp:amber")

# ---- collision: a slope instead of the square step under the receiving ramp, and ploughs before the sign's pylons
def hull(name, pts):
    b2 = bmesh.new()
    for p in pts:
        b2.verts.new(p)
    bmesh.ops.convex_hull(b2, input=b2.verts)
    m2 = bpy.data.meshes.new(name)
    b2.to_mesh(m2)
    b2.free()
    u = bpy.data.objects.new(name, m2)
    bpy.context.scene.collection.objects.link(u)
    ucx.append(u)


hull("UCX_%s_%02d" % (NAME, len(ucx)), [(x, y, z) for y in (-8.0, 8.0) for x, z in ((-0.18, 0.0), (2.05, 0.0), (2.05, 2.5))])
for s in (-1, 1):
    y = s * 10.2
    hull("UCX_%s_%02d" % (NAME, len(ucx)), [(72.9, y - .18, 0), (72.9, y + .18, 0), (72.9, y - .18, .5), (72.9, y + .18, .5),
                                            (80.9, y - 1.25, 0), (80.9, y + 1.25, 0), (80.9, y - 1.25, 3.0), (80.9, y + 1.25, 3.0)])

mats = {n: bpy.data.materials.get(n) or bpy.data.materials.new(n) for n in set(S.MATNAME.values())}
new, _ = mb.build(mats)
print("ROOF new parts", len(new.data.polygons), "tris; kit kept", len(src.data.polygons), "of", tris0)
C.shade_smooth(new, 30) if hasattr(C, "shade_smooth") else None
# The new parts go out as a mesh of their own, under the 5000 triangles from which the importer makes a Nanite mesh: on this Mac
# (no Nanite) such a mesh draws as its simplified fallback, and that is what had crumpled the water tower and the masts.
S.prep_export_mesh(src)
S.prep_export_mesh(new)
os.makedirs(OUT, exist_ok=True)
print("ROOF DONE", len(src.data.polygons), len(new.data.polygons), [m.name for m in new.data.materials], len(ucx), "hulls")
if "--render" not in sys.argv:              # (the exporter reloads the scene: names, not references, after the first)
    un = [o.name for o in ucx]
    C.export_ue_fbx(os.path.join(OUT, NAME + ".fbx"), [src] + ucx)
    C.export_ue_fbx(os.path.join(OUT, "SM_SP_Rooftop_Tower.fbx"), [bpy.data.objects["SM_SP_Rooftop_Tower"]])
if "--render" in sys.argv:
    for o in ucx:
        o.hide_render = True
    cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam")); bpy.context.scene.collection.objects.link(cam)
    cam.location = (52, 4, 6); cam.data.lens = 22
    cam.rotation_euler = (Vector((76, 9, 9)) - Vector(cam.location)).to_track_quat("-Z", "Y").to_euler()
    bpy.context.scene.camera = cam
    sun = bpy.data.objects.new("sun", bpy.data.lights.new("sun", "SUN")); sun.data.energy = 4.0; sun.rotation_euler = (0.9, -0.5, -0.5); bpy.context.scene.collection.objects.link(sun)
    w = bpy.data.worlds.new("w"); w.color = (0.2, 0.22, 0.26); bpy.context.scene.world = w
    r_ = bpy.context.scene.render; r_.resolution_x, r_.resolution_y = 1600, 900; r_.filepath = sys.argv[-1]
    bpy.ops.render.render(write_still=True)
