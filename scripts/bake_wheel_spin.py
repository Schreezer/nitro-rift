"""Bake the spinning-wheel art from each car's own wheel mesh (run with Blender, reads assets-src, never writes to it).

    /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup -P scripts/bake_wheel_spin.py [-- vanta ...]

A real camera averages a turning wheel over its exposure: anything that is the same all the way round (tyre, barrel,
lip, hub, brake disc) stays sharp, and everything else (spokes, nuts, badges) becomes a see-through surface of
revolution. This script makes exactly that split for every wheel in assets-src/cars and for the traffic wheels:

  <Name>_Base.fbx   the parts of the wheel that are already round, untouched (same slots, UVs and normals)
  <Name>_Rim.fbx    a surface of revolution through the spoke faces; U = angle / 360, V = radius (0 centre, 1 = rmax)
  T_<Name>_Cov.png  (angle, radius) coverage of the parts that are not round: R rim, G accent paint, B chrome, A all
  T_<Name>_Nrm.png  (16-bit) their average normal around the axle: R radial, G tangential (both x coverage), B depth shading
  wheel_spin.json   names, radii and spoke symmetry, read by apex_wheel_materials.py and the game

Each texture stacks 8 bands (128 rows each, 8 rows of padding top and bottom), the same picture smeared by a triangular
exposure of 1.5, 3, 6, 12, 24, 48, 96 degrees (width at half height) and all the way round. M_Apex_WheelBlur blends the
two bands around the angle the wheel turns during one exposure, so the picture goes from crisp spokes to a clean disc
with no stepping, noise or strobing.

Only left wheels are baked: every right wheel is the mirror image (checked below), so the game mirrors the left art.
Output: Game/SourceArt/WheelSpin (plus the angle-averaged tyre strips T_TireSpin_{BC,N,ORM}.png).
"""
import collections
import glob
import json
import math
import os
import struct
import sys
import zlib

import bpy
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(REPO, "assets-src")
OUT = os.path.join(REPO, "Game", "SourceArt", "WheelSpin")

LEVELS_DEG = [1.5, 3.0, 6.0, 12.0, 24.0, 48.0, 96.0, 360.0]
W, BAND, PAD = 512, 128, 8
ROWS = BAND - 2 * PAD
SS_A, SS_R = 4, 3           # ray supersampling (angle, radius)
SEGS = 64
CLASSES = {"M_Rim": 0, "M_PaintAccent": 1, "M_Chrome": 2}


def write_png(path, arr):
    h, w, c = arr.shape
    deep = arr.dtype == np.uint16
    if deep:
        arr = arr.byteswap()                           # PNG is big-endian
    raw = b"".join(b"\0" + arr[y].tobytes() for y in range(h))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))
    kind = {3: 2, 4: 6}[c]
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 16 if deep else 8, kind, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


class Wheel(object):
    """Plain arrays of one wheel mesh, in centimetres, axle along Y, outer face towards +Y (Blender space)."""

    def __init__(self, path):
        bpy.ops.wm.read_factory_settings(use_empty=True)
        bpy.ops.import_scene.fbx(filepath=path)
        ob = [o for o in bpy.data.objects if o.type == "MESH"][0]
        me = ob.data
        self.co = np.array([v.co[:] for v in me.vertices])
        self.faces = [tuple(p.vertices) for p in me.polygons]
        self.mat = [me.materials[p.material_index].name.split(".")[0] for p in me.polygons]
        self.slots = [m.name.split(".")[0] for m in me.materials]
        uv = me.uv_layers[0].data
        cn = me.corner_normals
        self.uv = [[tuple(uv[i].uv) for i in p.loop_indices] for p in me.polygons]
        self.nrm = [[tuple(cn[i].vector) for i in p.loop_indices] for p in me.polygons]
        self.fnrm = [tuple(p.normal) for p in me.polygons]

    def mirror(self):
        self.co[:, 1] *= -1.0
        return self

    def parts(self):
        """Loose parts per slot, joined over coincident vertices (UV seams split them in the file)."""
        key = {}
        weld = []
        for v in self.co:
            weld.append(key.setdefault(tuple(np.round(v, 2)), len(key)))
        by_vert = collections.defaultdict(list)
        for i, f in enumerate(self.faces):
            for v in f:
                by_vert[(self.mat[i], weld[v])].append(i)
        seen, out = set(), []
        for i in range(len(self.faces)):
            if i in seen:
                continue
            seen.add(i)
            stack, comp = [i], []
            while stack:
                a = stack.pop()
                comp.append(a)
                for v in self.faces[a]:
                    for b in by_vert[(self.mat[a], weld[v])]:
                        if b not in seen:
                            seen.add(b)
                            stack.append(b)
            out.append(comp)
        return out

    def is_round(self, comp, min_ring):
        mat = self.mat[comp[0]]
        pts = np.array(sorted({tuple(np.round(self.co[v], 2)) for f in comp for v in self.faces[f]}))
        r = np.hypot(pts[:, 0], pts[:, 2])
        rings = collections.Counter(zip(np.round(r * 5), np.round(pts[:, 1] * 5)))
        frac = np.mean([rings[k] >= min_ring for k in zip(np.round(r * 5), np.round(pts[:, 1] * 5))])
        if mat == "M_Brake":
            return True
        if mat == "M_Trim":
            return len(comp) > 8                      # the disc edge; single quads are the drilled holes
        if mat == "M_Tire":
            return len(comp) > 40                     # the carcass; small loose boxes are knobbly tread
        if mat == "M_Rim" and r.min() < 0.5 and len(comp) >= 64:
            return True                               # the hub dome
        return frac >= 0.6


def tyre_ring(w, uv_tread):
    """Knobbly tyres (Sparrow): the average radius of the turning tread, as an opaque band over the carcass."""
    tri = [f for f, m in zip(w.faces, w.mat) if m == "M_Tire"]
    bvh = BVHTree.FromPolygons([Vector(v) for v in w.co], tri)
    ys = [y for m, f in zip(w.mat, w.faces) if m == "M_Tire" for y in w.co[list(f), 1]]
    y0, y1 = min(ys), max(ys)
    prof = []
    for y in np.linspace(y0 + 0.2, y1 - 0.2, 24):
        rad = []
        for a in np.linspace(0, 2 * math.pi, 360, endpoint=False):
            d = Vector((math.cos(a), 0.0, math.sin(a)))
            hit = bvh.ray_cast(d * 60.0 + Vector((0, y, 0)), -d, 60.0)
            rad.append(60.0 - hit[3] if hit[0] is not None else 0.0)
        prof.append((float(np.mean(rad)), float(y)))
    v0, v1 = uv_tread
    rows = [(r, y, v0 + (v1 - v0) * i / (len(prof) - 1.0)) for i, (r, y) in enumerate(prof)]
    return rows


def revolve(rows, segs, slot):
    """rows: (radius, y, v), ordered so that the surface faces outwards. Returns vertices, faces, uvs, normals, slot."""
    prof = np.array([(r, y) for r, y, _ in rows])
    tan = np.gradient(prof, axis=0)
    nr, ny = -tan[:, 1], tan[:, 0]                    # rotate the profile direction by 90 degrees
    ln = np.maximum(np.hypot(nr, ny), 1e-6)
    nr, ny = nr / ln, ny / ln
    co, nv = [], []
    for i, (r, y, _) in enumerate(rows):
        for s in range(segs + 1):
            a = 2 * math.pi * s / segs
            co.append((r * math.cos(a), y, r * math.sin(a)))
            nv.append((nr[i] * math.cos(a), ny[i], nr[i] * math.sin(a)))
    faces, uvs, nrm = [], [], []
    n = segs + 1
    for i in range(len(rows) - 1):
        for s in range(segs):
            q = [i * n + s, i * n + s + 1, (i + 1) * n + s + 1, (i + 1) * n + s]
            tris = [q] if min(rows[i][0], rows[i + 1][0]) > 0.02 else ([[q[1], q[2], q[3]]] if rows[i][0] <= 0.02 else [[q[0], q[1], q[2]]])
            for t in tris:
                p = np.array([co[k] for k in t])
                fn = np.cross(p[1] - p[0], p[2] - p[0])
                want = np.sum([nv[k] for k in t], axis=0)
                if np.dot(fn, want) < 0:
                    t = t[::-1]
                faces.append(tuple(t))
                uvs.append([((k % n) / float(segs), rows[k // n][2]) for k in t])
                nrm.append([nv[k] for k in t])
    return co, faces, uvs, nrm, [slot] * len(faces)


def save_mesh(name, pieces, slot_order):
    """pieces: list of (co, faces, uvs, normals, slots)."""
    co, faces, uvs, nrm, mats = [], [], [], [], []
    for c, f, u, n, m in pieces:
        used = sorted({v for q in f for v in q})
        remap = {v: len(co) + i for i, v in enumerate(used)}
        co += [tuple(c[v]) for v in used]
        faces += [tuple(remap[v] for v in q) for q in f]
        uvs += u
        nrm += n
        mats += m
    slots = [s for s in slot_order if s in mats]
    bpy.ops.wm.read_factory_settings(use_empty=True)
    me = bpy.data.meshes.new(name)
    me.from_pydata(co, [], faces)
    for s in slots:
        me.materials.append(bpy.data.materials.new(s))
    layer = me.uv_layers.new(name="UVMap")
    me.polygons.foreach_set("material_index", [slots.index(m) for m in mats])
    me.polygons.foreach_set("use_smooth", [True] * len(faces))
    layer.data.foreach_set("uv", [c for u in uvs for t in u for c in t])
    me.update()
    flat = [Vector(t).normalized() for n in nrm for t in n]
    me.normals_split_custom_set([tuple(t) for t in flat])
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    bpy.context.scene.unit_settings.scale_length = 0.01
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    # Same settings as the car exporter, so the meshes land on the originals in Unreal.
    bpy.ops.export_scene.fbx(filepath=os.path.join(OUT, name + ".fbx"), use_selection=True, apply_unit_scale=True,
                             apply_scale_options="FBX_SCALE_NONE", axis_forward="-Z", axis_up="Y",
                             object_types={"MESH"}, mesh_smooth_type="FACE", use_tspace=True, add_leaf_bones=False,
                             bake_anim=False, path_mode="STRIP", embed_textures=False)
    return sum(len(f) - 2 for f in faces), slots


def cast(w, comps, rmax):
    """(angle, radius) picture of the parts, seen along the axle from outside: coverage per class, normal, depth."""
    faces = [i for c in comps for i in c]
    bvh = BVHTree.FromPolygons([Vector(v) for v in w.co], [w.faces[i] for i in faces])
    na, nr = W * SS_A, ROWS * SS_R
    cov = np.zeros((nr, na, 4))
    nrm = np.zeros((nr, na, 2))
    dep = np.full((nr, na), np.nan)
    down = Vector((0, -1, 0))
    ang = (np.arange(na) + 0.5) / na * 2 * math.pi
    ca, sa = np.cos(ang), np.sin(ang)
    for j in range(nr):
        r = (j + 0.5) / nr * rmax
        for i in range(na):
            hit, n, idx, dist = bvh.ray_cast(Vector((r * ca[i], 60.0, r * sa[i])), down, 120.0)
            if hit is None:
                continue
            if n.y < 0:
                n = -n
            k = CLASSES.get(w.mat[faces[idx]])
            if k is not None:
                cov[j, i, k] = 1.0
            cov[j, i, 3] = 1.0
            nrm[j, i, 0] = n.x * ca[i] + n.z * sa[i]
            nrm[j, i, 1] = -n.x * sa[i] + n.z * ca[i]
            dep[j, i] = hit.y
    return cov, nrm, dep


def smear(img, fwhm):
    """Triangular exposure over the angle axis (circular), full width at half height = fwhm degrees."""
    if fwhm >= 360.0:
        return np.repeat(img.mean(axis=1, keepdims=True), img.shape[1], axis=1)
    n = img.shape[1]
    d = np.minimum(np.arange(n), n - np.arange(n)) * 360.0 / n
    k = np.maximum(0.0, 1.0 - d / fwhm)
    if fwhm > 180.0:
        k = np.ones(n)
    k /= k.sum()
    return np.real(np.fft.ifft(np.fft.fft(img, axis=1) * np.fft.fft(k)[None, :, None], axis=1))


def shrink(img):
    h, w = img.shape[:2]
    return img.reshape(h // SS_R, SS_R, w // SS_A, SS_A, -1).mean(axis=(1, 3))


def bake(name, path, right_path, min_ring):
    w = Wheel(path)
    comps = w.parts()
    is_round = [w.is_round(c, min_ring) for c in comps]
    base = [i for c, k in zip(comps, is_round) if k for i in c]
    knobs = [c for c, k in zip(comps, is_round) if not k and w.mat[c[0]] == "M_Tire"]
    spokes = [c for c, k in zip(comps, is_round) if not k and w.mat[c[0]] not in ("M_Tire", "M_Trim")]
    pts = np.array([w.co[v] for c in spokes for i in c for v in w.faces[i]])
    rad = np.hypot(pts[:, 0], pts[:, 2])
    rmax = float(rad.max())

    pieces = [(w.co, [w.faces[i] for i in base], [w.uv[i] for i in base], [w.nrm[i] for i in base], [w.mat[i] for i in base])]
    if knobs:
        rows = tyre_ring(w, (0.69336, 0.99414))
        pieces.append(revolve(rows[::-1], SEGS, "M_Tire"))
    cov, nrm, dep = cast(w, spokes, rmax)

    # The outermost rows only graze the spoke ends (they are cut square, not to a circle): repeat the last full row, so
    # the smeared disc runs solid into the lip instead of fading out just short of it.
    fill = cov[..., 3].mean(axis=1)
    for j in range(int(0.93 * len(fill)), len(fill)):
        if fill[j] < 0.93 * fill[j - 1]:
            cov[j:], nrm[j:], dep[j:] = cov[j - 1], nrm[j - 1], dep[j - 1]
            break

    # Surface through the spoke faces: mean depth of what the lens sees at each radius, a hair in front of it.
    rows_y = np.array([np.nanmean(dep[j]) if np.isfinite(dep[j]).any() else np.nan for j in range(dep.shape[0])])
    ok = np.isfinite(rows_y)
    x = (np.arange(len(rows_y)) + 0.5) / len(rows_y)
    filled = np.interp(x, x[ok], rows_y[ok])
    ker = np.hanning(15)
    smooth = np.convolve(np.pad(filled, 7, mode="edge"), ker / ker.sum(), mode="valid")
    v_lo, v_hi = x[ok][0], 1.0
    v_lo = 0.0 if v_lo * rmax < 0.6 else max(0.0, v_lo - 0.01)
    count = max(8, int(round((v_hi - v_lo) * rmax / 1.4)))
    prof = [(max(0.001, v * rmax), float(np.interp(v, x, smooth)) + 0.12, float(v)) for v in np.linspace(v_lo, v_hi, count + 1)]
    front = np.interp(x, [p[2] for p in prof], [p[1] for p in prof])

    # Depth shading: chamfers and spoke sides that sit back from the face read darker.
    shade = np.where(np.isfinite(dep), 1.0 - np.clip((front[:, None] - np.nan_to_num(dep)) / 4.0, 0.0, 1.0) * 0.65, 0.0)
    a = cov[..., 3:4]
    t_cov = np.zeros((BAND * len(LEVELS_DEG), W, 4))
    t_nrm = np.zeros((BAND * len(LEVELS_DEG), W, 3))
    n3 = np.concatenate([nrm * a, (shade[..., None]) * a], axis=2)
    for i, deg in enumerate(LEVELS_DEG):
        c = shrink(smear(cov, deg))
        n = shrink(smear(n3, deg))
        n[..., 0:2] = n[..., 0:2] * 0.5 + 0.5
        top = i * BAND
        for tgt, img in ((t_cov, c), (t_nrm, n)):
            tgt[top + PAD:top + PAD + ROWS] = img
            tgt[top:top + PAD] = img[0]
            tgt[top + PAD + ROWS:top + BAND] = img[-1]
    to8 = lambda im: np.clip(np.round(im * 255.0), 0, 255).astype(np.uint8)
    write_png(os.path.join(OUT, "T_%s_Cov.png" % name), to8(t_cov))
    # 16 bits: on a fully smeared (constant) disc one 8-bit step of the normal is a visible sector in the reflections.
    # Half the angle resolution is plenty, normals only show once the spokes are already smeared by 5 degrees.
    half = t_nrm.reshape(t_nrm.shape[0], W // 2, 2, 3).mean(axis=2)
    write_png(os.path.join(OUT, "T_%s_Nrm.png" % name), np.clip(np.round(half * 65535.0), 0, 65535).astype(np.uint16))

    # Spoke count: strongest harmonic of the coverage over the angle (for the log and the numeric checks).
    mid = cov[int(0.35 * cov.shape[0]):int(0.95 * cov.shape[0]), :, 3].mean(axis=0)
    spec = np.abs(np.fft.rfft(mid - mid.mean()))
    count_sp = int(np.argmax(spec[1:80]) + 1)

    mirrored = None
    if right_path and os.path.isfile(right_path):
        w2 = Wheel(right_path).mirror()
        a_set = {tuple(np.round(v, 1) + 0.0) for v in w.co}
        b_set = {tuple(np.round(v, 1) + 0.0) for v in w2.co}
        mirrored = round(len(a_set & b_set) / float(len(a_set)), 3)

    tb, slots = save_mesh("SM_%s_Base" % name, pieces, w.slots)
    lathe = revolve(prof, SEGS, "M_WheelBlur")
    if np.dot(lathe[3][0][0], (0, 1, 0)) < 0:          # face outwards (+Y in Blender space)
        lathe = revolve(prof[::-1], SEGS, "M_WheelBlur")
    tr, _ = save_mesh("SM_%s_Rim" % name, [lathe], ["M_WheelBlur"])
    info = {"r_max": round(rmax, 3), "spokes": count_sp, "base_tris": tb, "rim_tris": tr, "base_slots": slots,
            "mean_coverage": round(float(cov[..., 3].mean()), 3), "right_is_mirror": mirrored, "knobs": len(knobs)}
    print("WHEEL", name, json.dumps(info))
    return info


def tyre_strips():
    """The shared trim sheet (every car ships the same one) averaged over U: U runs once around the tyre."""
    for suffix in ("BC", "N", "ORM"):
        im = bpy.data.images.load(os.path.join(SRC, "cars", "vanta", "T_Vanta_Trim_%s.png" % suffix))
        im.colorspace_settings.name = "Non-Color"
        px = np.array(im.pixels[:], dtype=np.float32).reshape(im.size[1], im.size[0], im.channels)[::-1, :, :3]
        row = px.mean(axis=1, keepdims=True).reshape(im.size[1] // 2, 2, 1, 3).mean(axis=1)
        write_png(os.path.join(OUT, "T_TireSpin_%s.png" % suffix), np.clip(np.round(np.repeat(row, 8, axis=1) * 255), 0, 255).astype(np.uint8))


def main():
    os.makedirs(OUT, exist_ok=True)
    only = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    jpath = os.path.join(OUT, "wheel_spin.json")
    doc = {"levels_deg": LEVELS_DEG, "band_rows": BAND, "band_pad": PAD, "wheels": {}}
    if only and os.path.isfile(jpath):
        doc["wheels"] = json.load(open(jpath))["wheels"]
    jobs = []
    for f in sorted(glob.glob(os.path.join(SRC, "cars", "*", "SM_*_Wheel.fbx")) + glob.glob(os.path.join(SRC, "cars", "*", "SM_*_WheelRear.fbx"))):
        jobs.append((os.path.basename(f)[3:-4], f, f[:-4] + "R.fbx", 20))
    for f in sorted(glob.glob(os.path.join(SRC, "environment", "props", "meshes", "traffic", "SM_*_Wheel.fbx"))):
        jobs.append((os.path.basename(f)[3:-4], f, None, 14))
    tyre_strips()
    for name, f, right, ring in jobs:
        if only and not any(o.lower() in f.lower() for o in only):
            continue
        doc["wheels"][name] = bake(name, f, right, ring)
    with open(jpath, "w") as fh:
        json.dump(doc, fh, indent=1, sort_keys=True)


main()
