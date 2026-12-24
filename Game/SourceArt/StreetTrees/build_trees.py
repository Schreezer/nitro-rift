"""Night street trees for Neon Harbor: SM_Street_TreeA / TreeB / TreeC_Small and their textures.

The first set hung leaf cards with 15 cm leaves on a ball of card clumps, which read as plastic next to a lamp. Here the leaves
are 6-9 cm: a spray of about a hundred modelled leaves is rendered to a card texture (colour + alpha, normal), and the cards hang
from the twig ends of a real branch structure, so the crown has gaps, a dark inside and a lit rim.

  T_Tree_Leaves_BC.png  RGBA, 2 x 2 sprays      T_Tree_Leaves_N.png  tangent-space normal (DirectX green)
  T_Tree_Bark_BC.png / _N.png                   meshes/SM_Street_Tree*.fbx + _LOD1.._LOD3
Vertex colour: R = light reaching the card (0 deep inside, 1 rim), G = random per card, B = height in the crown.
Run: Blender -b --factory-startup --python-exit-code 1 --python build_trees.py [-- textures|meshes]
"""
import math
import os
import random
import sys

import bpy
import numpy as np
from mathutils import Matrix, Vector, noise

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, "/Users/chirag13/development/racing-game/assets-src/tools")
import common as C  # noqa: E402

ARGS = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else ["textures", "meshes"]
MESH_DIR = os.path.join(HERE, "meshes")
os.makedirs(MESH_DIR, exist_ok=True)


# ------------------------------------------------------------------------------------------------ spray textures
def leaf_mesh(length, width, fold, droop, rng):
    """A pointed leaf along +X from the origin, folded along the midrib and bent down: 3 stations x 3 points + tip."""
    st = [(0.0, 0.06), (0.22, 0.8), (0.48, 1.0), (0.76, 0.68)]
    v, f = [], []
    for t, w in st:
        z = -droop * t * t * length
        hw = 0.5 * width * w
        v += [(t * length, -hw, z + fold * hw), (t * length, 0, z), (t * length, hw, z + fold * hw)]
    v.append((length, 0, -droop * length))
    for i in range(len(st) - 1):
        a, b = i * 3, i * 3 + 3
        f += [(a, a + 1, b + 1, b), (a + 1, a + 2, b + 2, b + 1)]
    a = (len(st) - 1) * 3
    f += [(a, a + 1, a + 3), (a + 1, a + 2, a + 3)]
    return v, f


def spray(rng, style):
    """Leaves and twigs of one spray in the unit square: stem from (0.5, 0) up. Returns (verts, faces, vertex colours)."""
    V, F, K = [], [], []

    def add(v, f, m, col, rib=None):
        o = len(V)
        V.extend([m @ Vector(p) for p in v])
        F.extend([tuple(o + i for i in q) for q in f])
        for i in range(len(v)):
            c = col
            if rib and i % 3 == 1:
                c = tuple(min(1.0, x * 1.25 + 0.015) for x in col)
            K.append(c)

    def twig(p0, p1, r0, r1, col=(0.055, 0.04, 0.028)):
        d = (p1 - p0)
        n = Vector((-d.y, d.x, 0)).normalized()
        add([p0 - n * r0, p0 + n * r0, p1 + n * r1, p1 - n * r1], [(0, 3, 2, 1)], Matrix.Identity(4), col)

    def leaf(p, ang, z, size):
        h = rng.random()
        dry = rng.random() < 0.03
        base = (0.085, 0.15, 0.032) if not dry else (0.2, 0.14, 0.035)
        k = rng.uniform(0.6, 1.35)
        col = (base[0] * k * (1.0 + 0.35 * h), base[1] * k, base[2] * k * (1.2 - 0.5 * h))
        m = Matrix.Translation(Vector((p.x, p.y, z))) @ Matrix.Rotation(ang, 4, 'Z') @ Matrix.Rotation(rng.uniform(-0.5, 0.5), 4, 'X') \
            @ Matrix.Rotation(rng.uniform(-0.25, 0.35), 4, 'Y')
        v, f = leaf_mesh(size, size * rng.uniform(0.42, 0.56), rng.uniform(0.25, 0.6), rng.uniform(0.05, 0.4), rng)
        add(v, f, m, col, rib=True)

    n_side, reach, dens, lsize = style
    stem = [Vector((0.5, 0.0, 0.0))]
    a = math.pi / 2
    for i in range(7):
        a += rng.uniform(-0.13, 0.13)
        a = max(math.pi / 2 - 0.3, min(math.pi / 2 + 0.3, a))
        stem.append(stem[-1] + Vector((math.cos(a), math.sin(a), 0)) * 0.12)
    for i in range(7):
        twig(stem[i], stem[i + 1], 0.0055 - 0.0006 * i, 0.0049 - 0.0006 * i)
    ends = []
    for i in range(n_side):
        t = 0.8 + i * (5.6 / n_side)
        k = int(t)
        p = stem[k].lerp(stem[k + 1], t - k)
        sd = 1 if i % 2 == 0 else -1
        ln = reach * (1.0 - 0.45 * abs(i / n_side - 0.35)) * rng.uniform(0.8, 1.1)
        an = math.pi / 2 - sd * rng.uniform(0.65, 1.0)
        q = p
        for s in range(4):
            q2 = q + Vector((math.cos(an), math.sin(an), 0)) * ln / 4
            twig(q, q2, 0.003 - 0.0005 * s, 0.0025 - 0.0005 * s)
            ends.append((q, q2, an))
            q = q2
            an += sd * rng.uniform(-0.05, 0.22)
    ends += [(stem[i], stem[i + 1], math.pi / 2) for i in range(3, 7)]
    z = 0.0
    items = []
    for q, q2, an in ends:
        for _ in range(dens):
            u = rng.random()
            items.append((q.lerp(q2, u), an + rng.choice((-1, 1)) * rng.uniform(0.35, 1.25)))
    for q, q2, an in ends[3::4] + ends[-1:]:
        items.append((q2, an))
    rng.shuffle(items)
    for p, an in items:
        z += 0.0006
        leaf(p, an, z, lsize * rng.uniform(0.7, 1.2))
    return V, F, K


def render_textures():
    C.reset_scene()
    s = bpy.context.scene
    rng = random.Random(7)
    # (side twigs, reach, leaves per twig segment, leaf length) in card units (one card is about 0.9 m)
    styles = [(11, 0.52, 4, 0.088), (10, 0.5, 4, 0.08), (12, 0.54, 3, 0.094), (9, 0.52, 4, 0.092)]
    for k, st in enumerate(styles):
        V, F, K = spray(rng, st)
        ox, oy = (k % 2), (k // 2)
        V = [Vector((min(max(p.x, 0.012), 0.988) + ox, min(max(p.y, 0.0), 0.988) + oy, p.z)) for p in V]
        me = bpy.data.meshes.new("spray%d" % k)
        me.from_pydata(V, [], F)
        ca = me.color_attributes.new("Col", 'FLOAT_COLOR', 'POINT')
        for i, c in enumerate(K):
            ca.data[i].color = (c[0], c[1], c[2], 1.0)
        ob = bpy.data.objects.new(me.name, me)
        s.collection.objects.link(ob)
    cam = bpy.data.cameras.new("c")
    cam.type = 'ORTHO'
    cam.ortho_scale = 2.0
    co = bpy.data.objects.new("c", cam)
    co.location = (1.0, 1.0, 5.0)
    s.collection.objects.link(co)
    s.camera = co
    s.render.engine = 'CYCLES'
    s.cycles.samples = 24
    s.cycles.use_denoising = False
    s.render.film_transparent = True
    s.render.resolution_x = s.render.resolution_y = 2048
    s.view_settings.view_transform = 'Standard'
    s.render.image_settings.file_format = 'PNG'
    s.render.image_settings.color_mode = 'RGBA'
    for kind in ("BC", "N"):
        m = bpy.data.materials.new(kind)
        m.use_nodes = True
        nt = m.node_tree
        nt.nodes.clear()
        out = nt.nodes.new("ShaderNodeOutputMaterial")
        em = nt.nodes.new("ShaderNodeEmission")
        nt.links.new(em.outputs[0], out.inputs[0])
        if kind == "BC":
            at = nt.nodes.new("ShaderNodeVertexColor")
            at.layer_name = "Col"
            ao = nt.nodes.new("ShaderNodeAmbientOcclusion")
            ao.inputs["Distance"].default_value = 0.05
            ao.samples = 8
            nt.links.new(at.outputs[0], ao.inputs[0])
            nt.links.new(ao.outputs[0], em.inputs[0])
            s.view_settings.view_transform = 'Standard'
        else:
            g = nt.nodes.new("ShaderNodeNewGeometry")
            v = nt.nodes.new("ShaderNodeVectorMath")
            v.operation = 'MULTIPLY_ADD'
            v.inputs[1].default_value = (0.5, -0.5, 0.5)     # DirectX green
            v.inputs[2].default_value = (0.5, 0.5, 0.5)
            nt.links.new(g.outputs["Normal"], v.inputs[0])
            nt.links.new(v.outputs[0], em.inputs[0])
            s.view_settings.view_transform = 'Raw'
        for o in s.collection.objects:
            if o.type == 'MESH':
                o.data.materials.clear()
                o.data.materials.append(m)
        path = os.path.join(HERE, "T_Tree_Leaves_%s.png" % kind)
        s.render.filepath = path
        bpy.ops.render.render(write_still=True)
        im = bpy.data.images.load(path)
        if kind == "N":
            im.colorspace_settings.name = 'Non-Color'
        w, h = im.size
        px = np.array(im.pixels[:], dtype=np.float32).reshape(h, w, 4)
        rgb, al = px[..., :3], px[..., 3:4]
        # Bleed the leaf colour into the clear texels (mips would otherwise pull the background in).
        acc, wt = rgb * (al > 0.5), (al > 0.5).astype(np.float32)
        fill = acc.copy()
        have = wt.copy()
        for _ in range(48):
            sa = sum(np.roll(fill * have, d, ax) for d, ax in ((1, 0), (-1, 0), (1, 1), (-1, 1)))
            sw = sum(np.roll(have, d, ax) for d, ax in ((1, 0), (-1, 0), (1, 1), (-1, 1)))
            new = (have < 0.5) & (sw > 0)
            fill = np.where(new, sa / np.maximum(sw, 1e-6), fill)
            have = np.where(new, 1.0, have)
        mean = (acc.sum((0, 1)) / max(wt.sum(), 1.0)).reshape(1, 1, 3)
        rgb = np.where(have > 0.5, fill, mean if kind == "BC" else np.array([0.5, 0.5, 1.0]).reshape(1, 1, 3))
        px = np.concatenate([rgb, al if kind == "BC" else np.ones_like(al)], -1)
        im.pixels = px.astype(np.float32).ravel()
        im.filepath_raw = path
        im.file_format = 'PNG'
        im.save()
        print("TEX", path, "coverage", float((al > 0.5).mean()))
    bark_textures()


def tile_noise(W, H, fx, fy, seed):
    """Periodic value noise in [0, 1] (fx x fy cells over the tile)."""
    r = np.random.RandomState(seed)
    g = r.rand(fy, fx)
    y = np.arange(H) * fy / H
    x = np.arange(W) * fx / W
    yi, xi = y.astype(int), x.astype(int)
    ty, tx = y - yi, x - xi
    ty, tx = ty * ty * (3 - 2 * ty), tx * tx * (3 - 2 * tx)
    a = g[yi % fy][:, xi % fx]
    b = g[yi % fy][:, (xi + 1) % fx]
    c = g[(yi + 1) % fy][:, xi % fx]
    d = g[(yi + 1) % fy][:, (xi + 1) % fx]
    return (a * (1 - tx) + b * tx) * (1 - ty[:, None]) + (c * (1 - tx) + d * tx) * ty[:, None]


def bark_textures():
    W, H = 512, 1024
    warp = tile_noise(W, H, 6, 9, 1)
    ridge = np.zeros((H, W))
    for k, (fx, fy, a) in enumerate(((14, 5, 0.55), (28, 13, 0.3), (60, 34, 0.15))):
        n = tile_noise(W, H, fx, fy, 10 + k)
        n = np.take_along_axis(n, (np.arange(W)[None] + (warp * 26).astype(int)) % W, 1)
        ridge += a * (1 - np.abs(2 * n - 1)) ** 1.6
    ridge = (ridge - ridge.min()) / (ridge.max() - ridge.min())
    moss = np.clip(tile_noise(W, H, 5, 7, 40) * 1.6 - 0.75, 0, 1)
    grain = tile_noise(W, H, 128, 256, 50)
    lum = 0.035 + 0.13 * ridge ** 1.3 + 0.025 * (grain - 0.5)
    col = np.stack([lum * 1.12, lum * 0.95, lum * 0.78], -1)
    col = col * (1 - 0.45 * moss[..., None]) + np.array([0.045, 0.06, 0.028]) * 0.45 * moss[..., None]
    srgb = np.where(col <= 0.0031308, col * 12.92, 1.055 * np.clip(col, 0, 1) ** (1 / 2.4) - 0.055)
    dx = (np.roll(ridge, -1, 1) - np.roll(ridge, 1, 1)) * 5.0
    dy = (np.roll(ridge, -1, 0) - np.roll(ridge, 1, 0)) * 5.0
    n = np.stack([-dx, dy, np.ones_like(dx)], -1)        # image rows go up in Blender; green flipped for DirectX
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    for nm, arr in (("BC", srgb), ("N", n * 0.5 + 0.5)):
        im = bpy.data.images.new("bark" + nm, W, H, alpha=False)
        im.colorspace_settings.name = 'Non-Color'
        im.pixels = np.concatenate([arr, np.ones((H, W, 1))], -1).astype(np.float32).ravel()
        im.filepath_raw = os.path.join(HERE, "T_Tree_Bark_%s.png" % nm)
        im.file_format = 'PNG'
        im.save()


# ------------------------------------------------------------------------------------------------ trees
class Mesh:
    def __init__(self):
        self.v, self.f, self.uv, self.n, self.c, self.m = [], [], [], [], [], []

    def quad(self, pts, uvs, nrms, cols, mat):
        o = len(self.v)
        self.v += pts
        self.f.append(tuple(range(o, o + len(pts))))
        self.uv += uvs
        self.n += nrms
        self.c += cols
        self.m.append(mat)


def tube(M, pts, rad, seg, shade):
    """Bark tube (slot 0): U around (one tile per 0.5 m of girth at the base), V along at 1 m per tile."""
    rings, v = [], 0.0
    nu = max(1, round(2 * math.pi * rad[0] / 0.45))
    ref = None
    for i, p in enumerate(pts):
        d = (pts[min(i + 1, len(pts) - 1)] - pts[max(i - 1, 0)]).normalized()
        if ref is None:
            ref = d.orthogonal().normalized()
        ref = (ref - d * ref.dot(d)).normalized()
        b = d.cross(ref)
        if i:
            v += (pts[i] - pts[i - 1]).length
        rings.append([(p + (ref * math.cos(a) + b * math.sin(a)) * rad[i], (ref * math.cos(a) + b * math.sin(a)), v, k / seg * nu)
                      for k, a in ((k, 2 * math.pi * k / seg) for k in range(seg + 1))])
    for i in range(len(rings) - 1):
        for k in range(seg):
            q = [rings[i][k], rings[i][k + 1], rings[i + 1][k + 1], rings[i + 1][k]]
            M.quad([a[0] for a in q], [(a[3], a[2]) for a in q], [a[1] for a in q], [(shade, 0.5, 0.0)] * 4, 0)


def bez(a, b, c, n):
    return [a * (1 - t) ** 2 + b * 2 * (1 - t) * t + c * t * t for t in (i / (n - 1) for i in range(n))]


def grow(spec, seed):
    """Branch structure: list of (points, radii, level) and the sites leaf cards hang from: (point, outward dir)."""
    rng = random.Random(seed)
    H, R, tr = spec["h"], spec["r"], spec["trunk"]
    z_f = H * spec["fork"]
    br, sites = [], []
    lean = Vector((rng.uniform(-0.25, 0.25), rng.uniform(-0.25, 0.25), 0))
    trunk_pts = [lean * (t * t) + Vector((0, 0, z_f * t)) + Vector((noise.noise(Vector((t * 2, seed, 0))), noise.noise(Vector((t * 2, 0, seed))), 0)) * 0.06
                 for t in (i / 6 for i in range(7))]
    flare = [1.55, 1.14, 1.0, 0.94, 0.9, 0.88, 0.86]
    br.append((trunk_pts, [tr * f for f in flare], 0))
    top = trunk_pts[-1]
    # crown envelope: a rough ellipsoid, squashed below
    cc = Vector((top.x, top.y, z_f + (H - z_f) * 0.5))
    rz = (H - z_f) * 0.52
    leaders = spec["limbs"]
    a0 = rng.uniform(0, 6.28)
    limbs = []
    for i in range(leaders):
        a = a0 + i * 2.399 + rng.uniform(-0.35, 0.35)
        up = 0.25 + 0.75 * (i + 0.5) / leaders if i else 1.0
        rr = R * rng.uniform(0.72, 1.0) * math.sqrt(max(0.08, 1 - (up * 0.95) ** 2.2)) if i else R * 0.12
        tip = Vector((cc.x + math.cos(a) * rr, cc.y + math.sin(a) * rr, z_f + (H - z_f) * (0.18 + 0.74 * up)))
        start = trunk_pts[-1] if i == 0 else trunk_pts[-1].lerp(trunk_pts[-2], rng.random() * 1.1 * (1.0 - up)) + Vector((0, 0, 0.35 * up))
        mid = start.lerp(tip, 0.45) + Vector((0, 0, 0.18 * (tip - start).length)) * (1.0 if up < 0.7 else 0.2)
        pts = bez(start, mid, tip, 7)
        r0 = tr * (0.86 if i == 0 else rng.uniform(0.38, 0.54))
        br.append((pts, [r0 * (1 - 0.8 * (k / 6)) for k in range(7)], 1))
        limbs.append((pts, r0))
    for pts, r0 in limbs:
        ln = (pts[-1] - pts[0]).length
        n2 = max(4, int(ln / 0.33))
        for j in range(n2):
            t = 0.3 + 0.7 * (j + rng.random() * 0.8) / n2
            k = min(5, int(t * 6))
            p = pts[k].lerp(pts[k + 1], t * 6 - k)
            d = (pts[k + 1] - pts[k]).normalized()
            out = (p - Vector((cc.x, cc.y, cc.z - 0.4 * rz)))
            side = d.cross(Vector((0, 0, 1)))
            side = side.normalized() if side.length > 0.1 else Vector((1, 0, 0))
            dr = (side * rng.choice((-1, 1)) * rng.uniform(0.5, 1.0) + d * 0.55 + out.normalized() * 0.45 + Vector((0, 0, rng.uniform(-0.1, 0.55)))).normalized()
            l2 = rng.uniform(0.55, 1.15) * spec["twig"] * (1.15 - 0.45 * t)
            q = p + dr * l2 + Vector((0, 0, -0.12 * l2))
            sp = bez(p, p.lerp(q, 0.5) + Vector((0, 0, 0.1 * l2)), q, 4)
            r2 = r0 * 0.3
            br.append((sp, [r2, r2 * 0.75, r2 * 0.5, r2 * 0.25], 2))
            for t3 in (0.45, 0.72, 1.0, 1.0):
                b = sp[min(3, int(t3 * 3))]
                d3 = (dr + Vector((rng.gauss(0, 0.5), rng.gauss(0, 0.5), rng.gauss(0.1, 0.4)))).normalized()
                sites.append((b, d3))
        sites.append((pts[-1], (pts[-1] - pts[-2]).normalized()))
        sites.append((pts[-2], (pts[-1] - pts[-2]).normalized()))
    return br, sites, cc, Vector((R, R, rz))


def build(spec, seed, lod):
    br, sites, cc, rad = grow(spec, seed)
    rng = random.Random(seed * 31 + 5)
    M = Mesh()
    segs = {0: (10, 6, 3), 1: (7, 4, 0), 2: (5, 3, 0), 3: (4, 0, 0)}[lod]
    for pts, r, lv in br:
        if segs[lv] == 0:
            continue
        if lod >= 1:
            pts, r = pts[::2] if len(pts) > 4 else pts, r[::2] if len(r) > 4 else r
        tube(M, pts, r, segs[lv], 1.0 if lv == 0 else 0.6)
    keep, size_k = {0: (1.0, 1.0), 1: (0.5, 1.36), 2: (0.2, 2.0), 3: (0.075, 3.0)}[lod]
    order = list(range(len(sites)))
    random.Random(seed).shuffle(order)
    order = order[:max(8, int(len(order) * keep))]
    for i in order:
        r = random.Random(seed * 1009 + i)
        p, d = sites[i]
        size = spec["card"] * r.uniform(0.8, 1.2) * size_k
        o = Vector(((p.x - cc.x) / rad.x, (p.y - cc.y) / rad.y, (p.z - cc.z) / rad.z))
        droop = r.uniform(0.0, 0.5)
        ax = (d + Vector((0, 0, -droop))).normalized()
        nrm = Vector((r.gauss(0, 0.55), r.gauss(0, 0.55), 1.0)) + Vector((o.x, o.y, 0)) * 0.5
        nrm = (nrm - ax * nrm.dot(ax)).normalized()
        side = ax.cross(nrm)
        base = p - ax * size * 0.12
        if lod >= 2:
            base = p - ax * size * 0.45
        su, sv = r.choice(((0, 0), (1, 0), (0, 1), (1, 1)))
        flip = r.random() < 0.5
        depth = min(1.0, o.length)
        light = 0.1 + 0.9 * max(0.0, min(1.0, (depth - 0.38) / 0.62)) ** 1.4
        light *= 0.62 + 0.38 * max(0.0, min(1.0, 0.5 + 0.7 * o.z))
        rnd = r.random()
        sag = size * r.uniform(0.05, 0.16)
        grid = []
        for iy in range(3):
            for ix in (0, 1):
                y = iy / 2
                pt = base + ax * (size * y) + side * (size * (ix - 0.5)) - nrm * (sag * (y * y * 1.6 + 0.25))
                rel = Vector(((pt.x - cc.x) / rad.x, (pt.y - cc.y) / rad.y, (pt.z - cc.z) / rad.z + 0.25))
                n = (rel.normalized() * 0.72 + nrm * 0.38 + Vector((0, 0, 0.12))).normalized()
                u = ((1 - ix) if flip else ix) * 0.98 + 0.01
                grid.append((pt, (0.5 * (u + su), 0.5 * (y * 0.985 + 0.002 + sv)), n, (light * (0.75 + 0.25 * y), rnd, max(0.0, min(1.0, 0.5 + 0.5 * o.z)))))
        for k in (0, 1):
            q = [grid[2 * k], grid[2 * k + 1], grid[2 * k + 3], grid[2 * k + 2]]
            M.quad([a[0] for a in q], [a[1] for a in q], [a[2] for a in q], [a[3] for a in q], 1)
    return M


def to_object(M, name, mats):
    me = bpy.data.meshes.new(name)
    me.from_pydata([tuple(p) for p in M.v], [], M.f)
    uv = me.uv_layers.new(name="UVMap")
    ca = me.color_attributes.new("Col", 'BYTE_COLOR', 'CORNER')
    nl = [None] * len(me.loops)
    for poly in me.polygons:
        poly.material_index = M.m[poly.index]
        poly.use_smooth = True
        for li in poly.loop_indices:
            vi = me.loops[li].vertex_index
            uv.data[li].uv = M.uv[vi]
            c = M.c[vi]
            ca.data[li].color_srgb = (c[0], c[1], c[2], 1.0)      # the FBX carries these bytes as they are
            nl[li] = M.n[vi]
    for m in mats:
        me.materials.append(m)
    me.normals_split_custom_set([tuple(n) for n in nl])
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    return ob


SPECS = {
    "SM_Street_TreeA": (dict(h=6.6, r=2.5, trunk=0.15, fork=0.36, limbs=8, twig=1.05, card=0.92), 11),
    "SM_Street_TreeB": (dict(h=8.6, r=2.05, trunk=0.16, fork=0.32, limbs=11, twig=0.95, card=0.9), 23),
    "SM_Street_TreeC_Small": (dict(h=4.3, r=1.55, trunk=0.085, fork=0.38, limbs=6, twig=0.8, card=0.72), 37),
}


def build_meshes():
    for name, (spec, seed) in SPECS.items():
        rep = []
        for lod in range(4):
            C.reset_scene()
            mats = [C.mat_pbr("M_Street_Bark", (0.1, 0.08, 0.06), 0.0, 0.9), C.mat_pbr("M_Street_Leaves", (0.1, 0.2, 0.05), 0.0, 0.6)]
            nm = name if lod == 0 else "%s_LOD%d" % (name, lod)
            ob = to_object(build(spec, seed, lod), nm, mats)
            rep.append(sum(len(p.vertices) - 2 for p in ob.data.polygons))
            objs = [ob]
            if lod == 0:
                bpy.ops.mesh.primitive_cylinder_add(vertices=8, radius=spec["trunk"] * 1.3, depth=2.4, location=(0, 0, 1.2))
                u = bpy.context.active_object
                u.name = u.data.name = "UCX_%s_00" % name
                objs.append(u)
            C.export_ue_fbx(os.path.join(MESH_DIR, nm + ".fbx"), objs)
        print("TREE", name, "tris", rep)


if "textures" in ARGS:
    render_textures()
if "meshes" in ARGS:
    build_meshes()
