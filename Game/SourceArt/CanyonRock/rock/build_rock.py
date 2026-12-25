"""Builds the Solar Canyon walls: meshes (LOD0-3, UCX, sockets) and their baked maps.

  Blender -b --factory-startup --python-exit-code 1 --python build_rock.py -- [name part ...] [--preview DIR]

Writes ../meshes/SM_Canyon_<piece>.fbx (+ _LOD1..3) and ../textures/T_CanyonR_<piece>_N.png / _M.png:
  _N  R G = object-space normal X and Z in Unreal's axes (Y is always positive: a face looks along local +Y);
  _M  R = sky occlusion, G = open cracks, B = desert varnish, A = tone of the rock (0.5 = the common red).
UV0 = one chart, U along the wall, V up the face. Vertex colour: B = 1 on the baked rock, less on the rounded ends; R = talus;
G = 1 on the face, 0 on the back: the back is the face again, mirrored and squeezed (the lap sees most walls from behind too),
with the same maps, so the shader turns the normal's Y round there.
Pieces keep the kit's contract: base-centre pivot, wall foot on y = 0, talus to y = -3 at the joints, sockets Start / End.
Every piece runs 5 m past its sockets, inside its neighbour: 0.5 m as it is, then a tongue that stands further back and rounds
off. No sky shows through a joint where two pieces turn or tilt against each other, and a run that ends ends in rock, not in a cut.
"""
import json
import math
import os
import struct
import sys
import zlib

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import rocklib as R   # noqa: E402

OUT = os.path.normpath(os.path.join(HERE, ".."))
ARGS = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
PREVIEW = ARGS[ARGS.index("--preview") + 1] if "--preview" in ARGS else None
ONLY = [a for i, a in enumerate(ARGS) if not a.startswith("--") and (i == 0 or ARGS[i - 1] != "--preview")]
FAST = "--fast" in ARGS
SKIRT = 0.5
NEW = ("Cliff_30m_P15_B", "Cliff_40m_P30_C", "Cliff_40m_P60_B", "Cliff_40m_P60_C")
SINK = 0.6
CREST = [15.0, 14.0, 15.5]          # where the back starts to fall away, by class height
SQUEEZE = 0.45
BACK_TRIS = 0.24
SKIRT_BACK = 4.0
TONGUE = ((0.3, 0.08), (1.6, 0.9), (3.0, 1.4))      # past the socket, further into the rock; then it rounds off:
NOSE = ((4.2, 0.24), (4.8, 0.5))                   # past the socket, share of the wall's thickness


def write_png(path, a):
    a = np.clip(a * 255.0 + 0.5, 0, 255).astype(np.uint8)
    h, w, c = a.shape
    raw = np.zeros((h, w * c + 1), np.uint8)
    raw[:, 0] = 2                                   # "up" filter
    flat = a.reshape(h, -1).astype(np.int16)
    raw[0, 1:] = flat[0]
    raw[1:, 1:] = (flat[1:] - flat[:-1]) & 255

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, {3: 2, 4: 6}[c], 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw.tobytes(), 6)) + chunk(b"IEND", b""))


# ------------------------------------------------------------------------------------------------ pieces
class Piece:
    def __init__(self, name, seed, L, h0, h1=None, tex=(1024, 1024), tris=13000, angle=0.0, Rad=0.0, concave=False, **kw):
        self.name, self.seed, self.L, self.h0, self.h1 = name, seed, L, h0, h1 or h0
        self.tex, self.tris, self.kw = tex, tris, kw
        self.angle, self.Rad, self.concave = math.radians(angle), Rad, concave
        if angle:
            self.L = self.angle * Rad

    def world(self, u, y, z):
        """Blender metres. Corners: the foot line is an arc, pivot at its middle (cliffs of the kit, frame())."""
        if not self.angle:
            return u - self.L * 0.5, y, z
        th = (u - self.L * 0.5) / self.Rad
        s = -1.0 if self.concave else 1.0          # concave: the arc bends toward the road, centre in front of the wall
        r = self.Rad - s * y
        return r * np.sin(th), s * (self.Rad - r * np.cos(th)), z

    def socket(self, end):
        u = self.L if end else 0.0
        x, y, _ = self.world(np.float64(u), 0.0, 0.0)
        th = ((u - self.L * 0.5) / self.Rad if self.angle else 0.0) * (-1.0 if self.concave else 1.0)
        return float(x), float(y), th


def kit():
    P = Piece
    big, mid = (1024, 2048), (1024, 1024)
    return [
        P("Cliff_30m_P15_A", 111, 30, 15, tex=(1024, 512), tris=6500),
        P("Cliff_30m_P15_B", 118, 30, 15, tex=(1024, 512), tris=6500),
        P("Cliff_40m_P30_A", 123, 40, 30, tex=mid, tris=11000),
        P("Cliff_40m_P30_C", 131, 40, 30, tex=mid, tris=11000, pillar=0.7),
        P("Cliff_20m_P30_B", 137, 20, 30, tex=(512, 1024), tris=6500),
        P("Cliff_40m_P60_A", 141, 40, 60, tex=big, tris=14000),
        P("Cliff_40m_P60_B", 149, 40, 60, tex=big, tris=14000, pillar=0.75),
        P("Cliff_40m_P60_C", 157, 40, 60, tex=big, tris=14000, pillar=0.15, alcove=2.0),
        P("Cliff_30m_P15toP30_A", 163, 30, 15, 30, tex=mid, tris=9000),
        P("Cliff_40m_P30toP60_A", 167, 40, 30, 60, tex=big, tris=13000),
        P("CliffCorner_30_Concave", 171, 0, 30, angle=30, Rad=48.0, concave=True, tex=mid, tris=8000),
        P("CliffCorner_30_Convex", 179, 0, 30, angle=30, Rad=44.0, tex=mid, tris=8000),
        P("CliffCorner_60_Concave", 183, 0, 30, angle=60, Rad=36.0, concave=True, tex=mid, tris=10500),
        P("CliffCorner_60_Convex", 189, 0, 30, angle=60, Rad=36.0, tex=mid, tris=10500, pillar=0.6),
    ]


# ------------------------------------------------------------------------------------------------ field on a grid
def field(face, L, W, H, ss=2, plateau=0.055, back=R.BACK, skirt=SKIRT, crest=False):
    """Everything on an H x W grid (row 0 = the ground), evaluated ss times finer and pooled."""
    W2, H2 = W * ss, H * ss
    u = ((np.arange(W2) + 0.5) / W2 * (L + 2 * skirt) - skirt).astype(R.F)
    Hp = int(round(H * plateau)) * ss
    Hf = H2 - Hp
    # rows spaced by the true length up the face (talus and ledges get their share)
    q0 = np.linspace(0, 1, 700, dtype=R.F)
    uc = np.linspace(0.8, L - 0.8, 60, dtype=R.F)
    _, hl0 = face.lip(uc)
    z0 = -SINK + (hl0[None] + SINK) * q0[:, None]
    y0 = face.eval(np.broadcast_to(uc[None], z0.shape), z0)["y"]
    seg = np.sqrt(np.gradient(z0, axis=0) ** 2 + (0.8 * np.gradient(y0, axis=0)) ** 2).mean(1)
    cum = np.concatenate([[0], np.cumsum(seg)[1:]])
    arc = float(cum[-1])
    q = np.interp((np.arange(Hf) + 0.5) / Hf, (cum - cum[0]) / (cum[-1] - cum[0]), q0).astype(R.F)
    q[-1] = 1.0
    hc, hl = face.lip(u)
    keys = ("y", "crack", "var", "tone", "talus", "fresh")
    acc = {k: [] for k in keys}
    zs = []
    for a in range(0, Hf, 256):
        z = (-SINK + (hl[None] + SINK) * q[a:a + 256, None]).astype(R.F)
        f = face.eval(np.broadcast_to(u[None], z.shape), z)
        zs.append(z)
        for k in keys:
            acc[k].append(f[k].astype(R.F))
    F = {k: np.concatenate(v) for k, v in acc.items()}
    z = np.concatenate(zs)
    # plateau
    ylip = F["y"][-1]
    if crest:
        back = np.maximum(np.interp(hc, R.CLASS_H, CREST), ylip + 1.2)[None].astype(R.F)
    t = ((np.arange(Hp) + 1.0) / Hp)[:, None].astype(R.F)
    yp = ylip[None] + (back - ylip[None]) * t
    zp = hl[None] + face.lam * (0.35 * R.fbm(face._x(np.broadcast_to(u[None], yp.shape), 3.0 * face.lam), yp / (2.6 * face.lam), face.seed + 5, 3, 0.5, face._p(3.0 * face.lam)) + 0.25) * R.ss(0, 0.25, t)
    fill = dict(y=yp, crack=0 * yp, var=0 * yp, tone=0 * yp + 0.35, talus=0 * yp, fresh=0 * yp)
    F = {k: np.concatenate([F[k], fill[k].astype(R.F)]) for k in keys}
    z = np.concatenate([z, zp.astype(R.F)])
    return u, z, F, Hf, arc


def bake(p, face, ss=2):
    W, H = p.tex
    if FAST:
        W, H = W // 2, H // 2
    u, z, F, Hf, arc = field(face, p.L, W, H, ss, crest=True)
    X, Y, Z = p.world(u[None], F["y"], z)
    X = np.broadcast_to(X, Y.shape)
    P3 = np.stack([X, Y, Z], -1).astype(R.F)
    n = np.cross(np.gradient(P3, axis=1), np.gradient(P3, axis=0))
    n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)
    n = R.pool(n, ss)
    n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)
    # occlusion at half the map's size is plenty
    y1, z1 = R.pool(F["y"], ss * 2), R.pool(z, ss * 2)
    ao = R.occlusion(y1, (u[1] - u[0]) * ss * 2, z1)
    ao = np.repeat(np.repeat(ao, 2, 0), 2, 1)
    ao[Hf // ss:] = 0.95                         # tops lie open: the height field sees them as the floor of a slot
    G = {k: R.pool(v, ss) for k, v in F.items()}
    pos = R.pool(P3, ss)
    yb = F["y"][-1:] + SQUEEZE * (F["y"][Hf - 1:Hf] - F["y"][:Hf])
    Xb, Yb, Zb = p.world(u[None], yb, z[:Hf])
    posb = R.pool(np.stack([np.broadcast_to(Xb, Yb.shape), Yb, Zb], -1).astype(R.F), ss)
    posb[0] += np.array([0.0, 1.5, -SKIRT_BACK], R.F)            # the ground behind a wall may lie lower than its face stands
    ends = [R.pool(np.stack([a, b], -1), ss)[:, 0 if c == 0 else -1] for a, b, c in ((F["y"][:Hf], yb, 0), (F["y"][:Hf], yb, 1))]
    return dict(n=n, ao=ao, pos=pos, posb=posb, ends=ends, z=R.pool(z, ss), u=u, Hf=Hf // ss, **{k: G[k] for k in ("crack", "var", "tone", "talus", "fresh", "y")}), arc


def maps(b):
    n = b["n"]
    N = np.stack([n[..., 0] * 0.5 + 0.5, n[..., 2] * 0.5 + 0.5, np.ones_like(n[..., 0])], -1)
    M = np.stack([b["ao"], b["crack"], b["var"], b["tone"] * 0.5 + 0.5], -1)
    return N[::-1], M[::-1]                      # image rows run down


# ------------------------------------------------------------------------------------------------ Blender side
def grid_mesh(name, pos, green, talus, keep_rows):
    import bpy
    H, W = pos.shape[:2]
    idx = np.arange(H * W).reshape(H, W)
    quads = np.stack([idx[:-1, :-1], idx[:-1, 1:], idx[1:, 1:], idx[1:, :-1]], -1).reshape(-1, 4)
    me = bpy.data.meshes.new(name)
    me.vertices.add(H * W)
    me.vertices.foreach_set("co", pos.reshape(-1).astype(np.float32))
    me.loops.add(quads.size)
    me.loops.foreach_set("vertex_index", quads.reshape(-1).astype(np.int32))
    me.polygons.add(len(quads))
    me.polygons.foreach_set("loop_start", (np.arange(len(quads)) * 4).astype(np.int32))
    me.update(calc_edges=True)
    uvl = me.uv_layers.new(name="UVMap")
    uu, vv = np.meshgrid((np.arange(W) + 0.5) / W, (np.arange(H) + 0.5) / H)
    uv = np.stack([uu, vv], -1).reshape(-1, 2)[quads.reshape(-1)]
    uvl.data.foreach_set("uv", uv.reshape(-1).astype(np.float32))
    ca = me.color_attributes.new("Col", "BYTE_COLOR", "CORNER")
    c = np.ones((quads.size, 4), np.float32)
    c[:, 0] = talus.reshape(-1)[quads.reshape(-1)]
    c[:, 1] = 1.0 if green is None else green
    ca.data.foreach_set("color_srgb", c.reshape(-1))
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    return ob


def decimate(ob, tris):
    import bpy
    n = sum(len(q.vertices) - 2 for q in ob.data.polygons)
    if n <= tris:
        return
    m = ob.modifiers.new("d", "DECIMATE")
    m.ratio = tris / n
    m.use_collapse_triangulate = True
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.select_all(action="DESELECT")
    ob.select_set(True)
    bpy.ops.object.modifier_apply(modifier=m.name)


def shell(p, b, steps):
    """The rounded tongues past both sockets, coarse: (verts, quads, uv, (R, G, B) of each quad's vertices)."""
    H, W = b["pos"].shape[:2]
    Hf = b["Hf"]
    rows = np.unique(np.linspace(0, Hf - 1, steps).astype(int))
    v, q, uv, col = [], [], [], []
    cu = (p.L + 2 * SKIRT) / W
    for end in (0, 1):
        e = b["ends"][end]
        c0 = 0 if end == 0 else W - 1
        base = len(v)
        for r in rows:
            z = float(b["z"][r, c0])
            yf, yb = float(e[r, 0]), float(e[r, 1])
            ring = [(o, yf + d) for o, d in TONGUE] + [(o, yf + (yb - yf) * f) for o, f in NOSE]
            ring += [(o, yb - (yb - yf) * f) for o, f in NOSE[-2::-1]] + [(o, yb - d) for o, d in TONGUE[::-1]]
            for o, y in ring:
                u = -o if end == 0 else p.L + o
                w = p.world(np.float64(u), y, z)
                v.append((float(w[0]), float(w[1]), z - (SKIRT_BACK if r == 0 and o > 2 else 0)))
                k = int(max(o - 0.3, 0) / cu)                 # its rock is the piece's own, folded over
                uv.append((((k if end == 0 else W - 1 - k) + 0.5) / W, (r + 0.5) / H))
        n, m = len(ring), len(ring) // 2
        for k in range(len(rows) - 1):
            for i in range(n - 1):
                a = base + n * k + i
                f = (a, a + n, a + n + 1, a + 1) if end == 0 else (a, a + 1, a + n + 1, a + n)
                q.append(f)
                tal = 1.0 if b["talus"][rows[k], c0] > 0.5 else 0.0
                col.append((tal, 1.0 if i < m else 0.0, 1.0 if i < 2 or i >= n - 3 else 0.35))
        a = base + n * (len(rows) - 1)
        for i in range(m):
            f = (a + i, a + n - 1 - i, a + n - 2 - i, a + i + 1) if i + 1 < m else (a + i, a + n - 1 - i, a + m)
            q.append(f if end == 0 else f[::-1])
            col.append((0.0, 1.0, 1.0))
    return v, q, uv, col


def join_shell(ob, sh):
    import bpy
    v, q, uv, col = sh
    me = bpy.data.meshes.new("shell")
    me.from_pydata(v, [], q)
    l = me.uv_layers.new(name="UVMap")
    for i, lp in enumerate(me.loops):
        l.data[i].uv = uv[lp.vertex_index]
    ca = me.color_attributes.new("Col", "BYTE_COLOR", "CORNER")
    for f, c in zip(me.polygons, col):
        for li in f.loop_indices:
            ca.data[li].color_srgb = (*c, 1.0)
    s = bpy.data.objects.new("shell", me)
    bpy.context.scene.collection.objects.link(s)
    bpy.ops.object.select_all(action="DESELECT")
    s.select_set(True)
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.join()


def finish(ob, mat):
    ob.data.materials.clear()
    ob.data.materials.append(mat)
    for q in ob.data.polygons:
        q.use_smooth = True
        q.material_index = 0
    ob.data.set_sharp_from_angle(angle=math.radians(50))


def hulls(p, name, pos):
    import bmesh
    import bpy
    H, W = pos.shape[:2]
    nch = max(1, int(round(p.L / (10.0 if not p.angle else 6.5))))
    top = float(pos[..., 2].max())
    bands = [(-SINK, 4.0), (4.0, 14.0)] + ([(14.0, top)] if top > 16 else [])
    out = []
    for c in range(nch):
        a, b = int(W * c / nch), int(W * (c + 1) / nch)
        s = pos[:, a:max(b, a + 2)][:, :: max(1, (b - a) // 6)].reshape(-1, 3)
        u0, u1 = (a / W) * (p.L + 2 * SKIRT) - SKIRT, (b / W) * (p.L + 2 * SKIRT) - SKIRT
        for z0, z1 in bands:
            s2 = s[(s[:, 2] >= z0 - 0.01) & (s[:, 2] <= z1 + 0.01)]
            if len(s2) < 6:
                continue
            pts = [tuple(map(float, x)) for x in s2[:: max(1, len(s2) // 160)]]
            zt = float(s2[:, 2].max())
            for uu in (u0, u1):
                for zz in (z0, zt):
                    w = p.world(np.float64(uu), R.BACK, zz)
                    pts.append((float(w[0]), float(w[1]), zz))
            bm = bmesh.new()
            for x in pts:
                bm.verts.new(x)
            bmesh.ops.convex_hull(bm, input=bm.verts)
            for vv in [vv for vv in bm.verts if not vv.link_faces]:
                bm.verts.remove(vv)
            me = bpy.data.meshes.new("h")
            bm.to_mesh(me)
            bm.free()
            o = bpy.data.objects.new("UCX_{}_{:02d}".format(name, len(out)), me)
            bpy.context.scene.collection.objects.link(o)
            if len(me.polygons) > 60:
                decimate(o, 60)
            out.append(o)
    return out


def export(path, objs):
    """Same settings as the asset kit's export_ue_fbx: centimetres, -Z forward, face smoothing."""
    import bpy
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
        for ch in o.children:
            ch.select_set(True)
    bpy.ops.export_scene.fbx(filepath=path, use_selection=True, apply_unit_scale=True, apply_scale_options="FBX_SCALE_NONE",
                             axis_forward="-Z", axis_up="Y", object_types={"MESH", "EMPTY"}, use_mesh_modifiers=True,
                             mesh_smooth_type="FACE", use_tspace=False, add_leaf_bones=False, bake_anim=False, path_mode="STRIP")


def to_cm(objs):
    import bpy
    from mathutils import Matrix
    bpy.context.scene.unit_settings.scale_length = 0.01
    for o in objs:
        if o.type == "MESH":
            o.data.transform(Matrix.Scale(100.0, 4))
        o.location *= 100.0


def record(name, size_m, mesa):
    """rock_pieces.json: what apex_canyon_materials.py needs to know about each map pair."""
    f = OUT + "/rock_pieces.json"
    d = json.load(open(f)) if os.path.isfile(f) else {}
    d[name] = dict(size_cm=[round(100 * float(x), 1) for x in size_m], mesa=mesa)
    json.dump(d, open(f, "w"), indent=1, sort_keys=True)


def build_piece(p):
    import bpy
    bpy.ops.wm.read_factory_settings(use_empty=True)
    face = R.Face(p.L, p.h0, p.h1, p.seed, **p.kw)
    b, arc = bake(p, face)
    N, M = maps(b)
    os.makedirs(OUT + "/textures", exist_ok=True)
    os.makedirs(OUT + "/meshes", exist_ok=True)
    tdir = PREVIEW or OUT + "/textures"
    write_png("{}/T_CanyonR_{}_N.png".format(tdir, p.name), N)
    write_png("{}/T_CanyonR_{}_M.png".format(tdir, p.name), M)
    name = "SM_Canyon_" + p.name
    mat = bpy.data.materials.new("M_CanyonR_" + p.name)
    objs, tr = [], []
    H, W = b["pos"].shape[:2]
    k = max(1, int(round(0.13 / ((p.L + 1) / W))))
    # rows and columns thinned, the first and last of each kept
    ri = np.unique(np.r_[0:H:k, H - 1])
    ci = np.unique(np.r_[0:W:k, W - 1])
    pos = b["pos"]
    rb = np.unique(np.r_[0:b["Hf"]:k, b["Hf"] - 1])

    def part(nm, src, rows, cols, green, tal, tris):
        ob = grid_mesh(nm, src, green, tal, None)
        uv = np.stack(np.meshgrid((cols + 0.5) / W, (rows + 0.5) / H), -1).reshape(-1, 2)       # the true texel centres
        li = np.zeros(len(ob.data.loops), np.int32)
        ob.data.loops.foreach_get("vertex_index", li)
        ob.data.uv_layers[0].data.foreach_set("uv", uv[li].reshape(-1).astype(np.float32))
        decimate(ob, tris)
        return ob
    for lod, ratio in enumerate((1.0, 0.5, 0.2, 0.07)):
        ob = part(name + ("_LOD%d" % lod if lod else ""), pos[ri][:, ci], ri, ci, 1.0, b["talus"][ri][:, ci], int(p.tris * ratio))
        cb = ci[::-1]
        bk = part("back", b["posb"][rb][:, cb], rb, cb, 0.0, b["talus"][rb][:, cb], max(60, int(p.tris * ratio * BACK_TRIS)))
        bpy.ops.object.select_all(action="DESELECT")
        bk.select_set(True)
        ob.select_set(True)
        bpy.context.view_layer.objects.active = ob
        bpy.ops.object.join()
        join_shell(ob, shell(p, b, (24, 14, 8, 5)[lod]))
        finish(ob, mat)
        objs.append(ob)
        tr.append(sum(len(q.vertices) - 2 for q in ob.data.polygons))
    if PREVIEW:
        for o in objs[1:]:
            o.hide_render = True
        return objs[0], p, tr
    record(p.name, (p.L + 2 * SKIRT, arc * H / b["Hf"]), False)
    hs = hulls(p, name, pos)
    socks = []
    for end, nm in ((0, "SOCKET_Start"), (1, "SOCKET_End")):
        x, y, yaw = p.socket(end)
        e = bpy.data.objects.new(nm, None)
        bpy.context.scene.collection.objects.link(e)
        e.location = (x, y, 0)
        e.rotation_euler = (0, 0, yaw)
        e.parent = objs[0]
        socks.append(e)
    to_cm(objs + hs + socks)
    folder = OUT + ("/variants" if p.name in NEW else "/meshes")      # new names join the kit's group (apex_import_assets.py EXTRA_DIRS)
    os.makedirs(folder, exist_ok=True)
    export("{}/{}.fbx".format(folder, name), [objs[0]] + hs)
    for lod in (1, 2, 3):
        export("{}/{}_LOD{}.fbx".format(folder, name, lod), [objs[lod]])
    print("ROCK", p.name, "arc %.1f m" % arc, "tris", tr, "hulls", len(hs), "lo", pos.reshape(-1, 3).min(0).round(2), "hi", pos.reshape(-1, 3).max(0).round(2), flush=True)
    return objs[0], p, tr


if __name__ == "__main__" and not PREVIEW:
    for p in kit():
        if not ONLY or any(k in p.name for k in ONLY):
            build_piece(p)
