"""Wrecked bodies, thrown bumpers, torn panels and the shock front (UApexVehicleFXComponent).

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/Effects/build_wrecks.py [-- <car id> ...]

SM_Wreck_<Car>         the car's own LOD1 body, crushed: nose pushed in with the bonnet folded up, tail and roof pressed, a door stove in,
                       bumper torn off and one side window gone. Same slot names as the body, so the game puts the car's own
                       materials on it. Vertex colour R = how crushed, G = how exposed to scraping; the importer drops it at the moment, so
                       M_Apex_CarDamage works the same places out from body space.
SM_WreckBumper_<Car>   the piece of nose that came off (pivot at its centre).
SM_FX_Shard_A..D       torn sheet-metal panels, 100 cm long: slot Paint outside, Bare inside.
SM_FX_ShockWall        unit ring (radius 100 cm, 100 cm high) with a breaking-wave section. U round, V up the front.
"""
import math
import os
import random
import sys
sys.dont_write_bytecode = True

import bpy
import bmesh
import numpy as np
from mathutils import Vector, noise

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
CARS = os.path.join(ROOT, "assets-src", "cars")
OUT = os.path.join(ROOT, "Game", "SourceArt", "Effects", "meshes")


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def export(objs, name):
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    bpy.ops.export_scene.fbx(filepath=os.path.join(OUT, name + ".fbx"), use_selection=True, apply_unit_scale=True,
                             apply_scale_options="FBX_SCALE_NONE", axis_forward="-Z", axis_up="Y", object_types={"MESH"},
                             mesh_smooth_type="FACE", use_tspace=False, add_leaf_bones=False, bake_anim=False,
                             path_mode="STRIP", embed_textures=False, colors_type="LINEAR")


def ridged(p, scale, seed):
    """Three decorrelated ridged noises at every point: sharp folds with flat facets between, like buckled sheet."""
    out = np.zeros_like(p)
    for i in range(len(p)):
        q = Vector((p[i] + seed) / scale)
        for k in range(3):
            v = noise.noise(q + Vector((k * 19.7, k * 7.1, k * 31.3)))
            out[i, k] = (1.0 - 2.4 * abs(v)) * 0.5
    return out


def crush(p, lo, hi):
    """Positions of an intact body -> wrecked positions, and the crush amount (0..1) of every point. cm."""
    p = p.copy()
    x, y, z = p[:, 0].copy(), p[:, 1].copy(), p[:, 2].copy()
    w, h = hi[1], hi[2]
    # Nose: pushed in, more on the right corner, sides bulging, the bonnet folded into a tent.
    u = np.clip((x - (hi[0] - 82.0)) / 82.0, 0.0, 1.0)
    bias = 1.0 + 0.55 * np.clip(y / w, -1.0, 1.0)
    p[:, 0] -= u ** 1.3 * 36.0 * bias
    fold = np.clip(1.0 - np.abs(x - (hi[0] - 66.0) - 0.16 * y) / 24.0, 0.0, 1.0)
    top = smooth(0.42 * h, 0.62 * h, z)
    p[:, 2] += fold * top * 15.0 * (0.75 + 0.35 * bias)
    p[:, 2] -= u ** 2 * 7.0 * top
    p[:, 1] += np.sign(y) * np.abs(y / w) * 4.0 * u * (1.0 - u) * 7.0
    # Tail (what the chase camera sees most): stove in on the left corner, the deck lid ridden up over it.
    v = np.clip(((lo[0] + 62.0) - x) / 62.0, 0.0, 1.0)
    p[:, 0] += v ** 1.3 * 25.0 * (1.0 - 0.75 * y / w)
    lid = np.clip(1.0 - np.abs(x - (lo[0] + 46.0) + 0.22 * y) / 20.0, 0.0, 1.0) * smooth(0.5 * h, 0.68 * h, z)
    p[:, 2] += lid * 8.0 * (1.0 - 0.6 * y / w)
    p[:, 2] -= v * smooth(0.0, 1.0, -y / w) * 5.0
    # Roof: pressed down across a diagonal crease, the cabin leaning.
    r = smooth(0.74 * h, 0.97 * h, z)
    crease = np.clip(1.0 - np.abs(x * 0.55 + y + 6.0) / 42.0, 0.0, 1.0)
    p[:, 2] -= r * (5.0 + 8.0 * crease)
    p[:, 1] -= r * 5.0
    # Flanks: left door stove in, right rear quarter caught by the barrier.
    d1 = np.exp(-(((x - 5.0) / 52.0) ** 2 + ((z - 0.45 * h) / 26.0) ** 2)) * smooth(0.45 * w, 0.8 * w, -y)
    d2 = np.exp(-(((x - (lo[0] + 95.0)) / 34.0) ** 2 + ((z - 0.55 * h) / 20.0) ** 2)) * smooth(0.5 * w, 0.8 * w, y)
    p[:, 1] += d1 * 13.0 - d2 * 11.0
    amount = np.clip(1.15 * u + 1.0 * v + 0.6 * lid + 0.75 * r * crease + 1.0 * d1 + 1.0 * d2 + 0.6 * fold * top, 0.0, 1.0)
    base = np.stack([x, y, z], 1)
    p += ridged(base, 34.0, 3.0) * (0.8 + 7.5 * amount)[:, None] + ridged(base, 13.0, 57.0) * (0.25 + 3.4 * amount)[:, None]
    p[:, 2] = np.maximum(p[:, 2], lo[2] - 1.0)
    return p, amount


def wreck(car):
    reset()
    name = next(f for f in os.listdir(os.path.join(CARS, car)) if f.startswith("SM_") and f.endswith("_Body_LOD1.fbx"))[3:-14]
    bpy.ops.import_scene.fbx(filepath=os.path.join(CARS, car, "SM_{}_Body_LOD1.fbx".format(name)))
    o = next(b for b in bpy.data.objects if b.type == "MESH")
    bpy.context.view_layer.objects.active = o
    o.select_set(True)
    bpy.ops.mesh.customdata_custom_splitnormals_clear()
    me = o.data
    mats = [m.name.split(".")[0] for m in me.materials]
    P = np.empty(len(me.vertices) * 3)
    me.vertices.foreach_get("co", P)
    P = P.reshape(-1, 3)
    lo, hi = P.min(0), P.max(0)

    # What comes off: the lower nose along a ragged line, and the glass of the right door.
    rag = np.array([noise.noise(Vector(q / 14.0)) for q in P])
    nose = (P[:, 0] > hi[0] - 27.0 - 9.0 * rag + 0.08 * np.abs(P[:, 1])) & (P[:, 2] < lo[2] + 0.47 * (hi[2] - lo[2]) + 5.0 * rag)
    glass = mats.index("M_Glass") if "M_Glass" in mats else -1
    Q, amount = crush(P, lo, hi)
    scrape = np.clip(smooth(0.80, 0.97, P[:, 2] / hi[2]) + smooth(0.90, 0.99, np.abs(P[:, 1]) / hi[1]) * 0.8
                     + smooth(hi[0] - 40.0, hi[0], P[:, 0]) * 0.7 + smooth(lo[0] + 25.0, lo[0], P[:, 0]) * 0.6, 0.0, 1.0)

    bump = o.copy()
    bump.data = me.copy()
    bpy.context.collection.objects.link(bump)
    for obj, keep_nose in ((o, False), (bump, True)):
        bm = bmesh.new()
        bm.from_mesh(obj.data)
        lay = bm.verts.layers.float_color.new("Col")
        for v, q, a, s, n in zip(bm.verts, Q, amount, scrape, rag):
            v.co = q
            v[lay] = (a, s, 0.5 + 0.5 * n, 1.0)
        gone = []
        for f in bm.faces:
            idx = [v.index for v in f.verts]
            in_nose = all(nose[i] for i in idx)
            window = f.material_index == glass and P[idx, 1].mean() > 0.52 * hi[1] and abs(P[idx, 0].mean() - 0.1 * hi[0]) < 95.0
            if (in_nose != keep_nose) or (not keep_nose and window):
                gone.append(f)
        bmesh.ops.delete(bm, geom=gone, context="FACES")
        if not keep_nose:
            # Behind the missing bumper: crash beam, cooler and a dark bulkhead, instead of a view through the shell.
            trim = mats.index("M_Trim") if "M_Trim" in mats else 0
            z0, z1 = lo[2] + 4.0, lo[2] + 0.44 * (hi[2] - lo[2])
            for cx, dx, dy, za, zb, tilt in ((hi[0] - 74.0, 3.0, 0.80, z0, z1 + 8.0, 0.0), (hi[0] - 66.0, 5.0, 0.50, z0 + 5.0, z1 - 2.0, 5.0),
                                             (hi[0] - 57.0, 7.0, 0.68, z0 + 0.52 * (z1 - z0), z0 + 0.82 * (z1 - z0), -13.0)):
                r = bmesh.ops.create_cube(bm, size=1.0)
                for v in r["verts"]:
                    c = v.co
                    y = c.y * 2.0 * dy * hi[1]
                    v.co = (cx + c.x * dx + tilt * y / hi[1], y, za + (c.z + 0.5) * (zb - za))
                    v[lay] = (1.0, 0.4, 0.5, 1.0)
                for f in {f for v in r["verts"] for f in v.link_faces}:
                    f.material_index = trim
        else:
            loose = [v for v in bm.verts if not v.link_faces]
            bmesh.ops.delete(bm, geom=loose, context="VERTS")
            mid = sum((v.co for v in bm.verts), Vector()) / max(len(bm.verts), 1)
            for v in bm.verts:
                v.co -= mid
            # Seen from both sides: give the skin a back.
            back = bmesh.ops.duplicate(bm, geom=bm.verts[:] + bm.edges[:] + bm.faces[:])
            bmesh.ops.reverse_faces(bm, faces=[g for g in back["geom"] if isinstance(g, bmesh.types.BMFace)])
            for g in back["geom"]:
                if isinstance(g, bmesh.types.BMVert):
                    g.co.x -= 0.6
        loose = [v for v in bm.verts if not v.link_faces]
        bmesh.ops.delete(bm, geom=loose, context="VERTS")
        bm.to_mesh(obj.data)
        bm.free()
        for poly in obj.data.polygons:
            poly.use_smooth = True
        obj.data.set_sharp_from_angle(angle=math.radians(24.0))
        obj.data.color_attributes.active_color_index = 0
    o.name = o.data.name = "SM_Wreck_" + name
    bump.name = bump.data.name = "SM_WreckBumper_" + name
    export([o], o.name)
    export([bump], bump.name)
    for obj in (o, bump):
        obj.data.calc_loop_triangles()
        print("##", obj.name, len(obj.data.vertices), len(obj.data.loop_triangles), len(obj.data.materials))
    return o, bump


def material(name):
    return bpy.data.materials.get(name) or bpy.data.materials.new(name)


def shard(tag, seed, length, width, bend, twist):
    """A torn piece of body panel: ragged outline, bent, twisted, with a rolled lip on one long edge."""
    rnd = random.Random(seed)
    nx, ny = 14, 8
    bm = bmesh.new()
    grid = {}
    jag = [[rnd.uniform(-1, 1) for _ in range(nx + 1)] for _ in range(2)]
    ends = [[rnd.uniform(-1, 1) for _ in range(ny + 1)] for _ in range(2)]
    for i in range(nx + 1):
        for j in range(ny + 1):
            u, v = i / nx, j / ny
            tap = 1.0 - 0.45 * abs(2 * u - 1) ** 1.8
            e0 = 0.09 * jag[0][i] * (1.0 - v) ** 3 + 0.03 * jag[1][i] * v ** 3
            y = ((v - 0.5) * tap + e0) * width
            x = ((u - 0.5) + 0.07 * (ends[0][j] * (1 - u) ** 4 + ends[1][j] * u ** 4)) * length
            z = bend * (4.0 * (u - 0.5) ** 2) * length * 0.16 + 0.10 * width * (2 * v - 1) ** 2
            z += 0.05 * width * noise.noise(Vector((u * 4.0 + seed, v * 3.0, 0.0))) * 2.0
            if j == ny:
                z -= 0.12 * width
            a = twist * (u - 0.5)
            y, z = y * math.cos(a) - z * math.sin(a), y * math.sin(a) + z * math.cos(a)
            grid[i, j] = (x, y, z)
    for side in (0, 1):
        vs = {k: bm.verts.new((c[0], c[1], c[2] - side * 0.7)) for k, c in grid.items()}
        for i in range(nx):
            for j in range(ny):
                q = [vs[i, j], vs[i + 1, j], vs[i + 1, j + 1], vs[i, j + 1]]
                f = bm.faces.new(q if side == 0 else q[::-1])
                f.material_index = side
                f.smooth = True
    me = bpy.data.meshes.new("SM_FX_Shard_" + tag)
    me.materials.append(material("Paint"))
    me.materials.append(material("Bare"))
    bm.to_mesh(me)
    bm.free()
    me.set_sharp_from_angle(angle=math.radians(30.0))
    me.uv_layers.new(name="UVMap")
    ob = bpy.data.objects.new(me.name, me)
    bpy.context.collection.objects.link(ob)
    ob.scale = (0.01, 0.01, 0.01)
    export([ob], me.name)
    return ob


def shock_wall():
    """Breaking wave: a skirt that leans outwards and curls over at the top."""
    n, m = 96, 7
    prof = []
    for k in range(m + 1):
        a = k / m
        prof.append((100.0 + 16.0 * a ** 2.2, 100.0 * math.sin(a * math.pi * 0.5)))
    me = bpy.data.meshes.new("SM_FX_ShockWall")
    vs, fs, uvs = [], [], []
    for i in range(n + 1):
        t = 2.0 * math.pi * i / n
        for r, z in prof:
            vs.append((r * math.cos(t), r * math.sin(t), z))
    for i in range(n):
        for k in range(m):
            a = i * (m + 1) + k
            fs.append((a, a + m + 1, a + m + 2, a + 1))
            for ii, kk in ((i, k), (i + 1, k), (i + 1, k + 1), (i, k + 1)):
                uvs.append((ii / n, kk / m))
    me.from_pydata(vs, [], fs)
    lay = me.uv_layers.new(name="UVMap")
    for i, uv in enumerate(uvs):
        lay.data[i].uv = uv
    for poly in me.polygons:
        poly.use_smooth = True
    me.materials.append(material("Shock"))
    ob = bpy.data.objects.new(me.name, me)
    bpy.context.collection.objects.link(ob)
    ob.scale = (0.01, 0.01, 0.01)
    export([ob], me.name)


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    want = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if not want or "fx" in want:
        reset()
        shard("A", 3, 100.0, 46.0, 1.0, 0.5)
        shard("B", 11, 100.0, 30.0, -0.8, 1.1)
        shard("C", 23, 100.0, 62.0, 0.6, -0.4)
        shard("D", 41, 100.0, 22.0, 1.6, -1.4)
        shock_wall()
    for car in sorted(os.listdir(CARS)):
        if os.path.isfile(os.path.join(CARS, car, "car.json")) and (not want or car in want):
            wreck(car)
