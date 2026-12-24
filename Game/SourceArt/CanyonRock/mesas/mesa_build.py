"""Assemble a mesa definition (mesa_defs) into mesh data + Blender objects, collision hulls, UVs.

assemble(defn, scale)  -> Mesa (columns, talus, blocks as (verts, faces) parts, tri count)
fit(defn)              -> Mesa whose LOD0 tri count is within [0.86, 1.0] x budget (scales sample spacing)
Mesa.to_object(name, mat, block_min=0) -> one mesh object (all parts, triangulated, box UV0 at 4 m, UV1 lightmap)
Mesa.hulls(name)       -> UCX_<name>_NN convex hull objects (column wedges, talus wedges, big blocks)
"""
import math
import random
import bpy
import bmesh
import numpy as np
from mathutils import Vector
import mesa_lib as ML


def hull_data(points, grid=0.01):
    """Robust incremental 3D convex hull (numpy). bmesh.ops.convex_hull silently drops points of
    large near-coplanar sets (the z = 0 footprint projections), so it is not used for UCX."""
    P = np.asarray(points, dtype=float)
    # weld exact / near-exact duplicates only (1 cm)
    _, keep = np.unique(np.round(P / grid).astype(np.int64), axis=0, return_index=True)
    P = P[np.sort(keep)]
    span = float(np.linalg.norm(P.max(0) - P.min(0))) or 1.0
    eps = 1e-6 * span + 1e-5
    # initial tetrahedron from extreme points
    i0 = int(np.argmin(P[:, 0])); i1 = int(np.argmax(np.linalg.norm(P - P[i0], axis=1)))
    d = P[i1] - P[i0]
    cr = np.linalg.norm(np.cross(P - P[i0], d), axis=1); i2 = int(np.argmax(cr))
    n = np.cross(P[i1] - P[i0], P[i2] - P[i0])
    vol = (P - P[i0]) @ n; i3 = int(np.argmax(np.abs(vol)))
    if abs(vol[i3]) < eps * np.linalg.norm(n):
        raise ValueError("degenerate hull input")
    faces = []
    def add(a, b, c):
        nn = np.cross(P[b] - P[a], P[c] - P[a]); ln = np.linalg.norm(nn)
        faces.append([a, b, c, nn / max(ln, 1e-12), True])
    base = [i0, i1, i2] if vol[i3] < 0 else [i0, i2, i1]
    a, b, c = base
    add(a, b, c); add(a, i3, b); add(b, i3, c); add(c, i3, a)
    rng = np.random.default_rng(len(P))
    order = [i for i in rng.permutation(len(P)) if i not in (i0, i1, i2, i3)]
    for p in order:
        x = P[p]
        vis = [f for f in faces if f[4] and (x - P[f[0]]) @ f[3] > eps]
        if not vis:
            continue
        edges = set()
        for f in vis:
            f[4] = False
            for e in ((f[0], f[1]), (f[1], f[2]), (f[2], f[0])):
                edges.add(e)
        for (u, v) in edges:
            if (v, u) not in edges:
                add(u, v, p)
        faces = [f for f in faces if f[4]]
    used = sorted({i for f in faces for i in f[:3]})
    remap = {o: k for k, o in enumerate(used)}
    verts = [tuple(P[i]) for i in used]
    tris = [(remap[f[0]], remap[f[1]], remap[f[2]]) for f in faces]
    return verts, tris


def fill_under(S, U, margin=2.5, band=16.0, step=0.25):
    """Push the top `band` m of support column S outward along its own rays (blend 0 -> 1 from top - band to
    top - 4) so its top lip encloses the base of upper column U by >= margin m. Returns (max push, n samples)."""
    ctr = np.array([S.cx, S.cy])
    lip = S.V[-1][:, :2] - ctr
    r_lip = np.linalg.norm(lip, axis=1)
    dirs = lip / np.maximum(r_lip, 1e-6)[:, None]
    Pu = [U.V[k][:, :2] for k in range(len(U.V)) if U.V[k, 0, 2] <= U.z0 + 4.0]
    rs = np.arange(0.0, r_lip.max() + 40.0, step)
    pts = (ctr[None, None] + rs[:, None, None] * dirs[None]).reshape(-1, 2)
    sd = np.max(np.stack([ML.signed_dist_poly(pts, P) for P in Pu]), 0).reshape(len(rs), -1)
    near = sd > -margin
    r_need = np.where(near.any(0), rs[::-1][np.argmax(near[::-1], 0)] + step, 0.0)
    delta = np.maximum(r_need - r_lip, 0.0)
    if not delta.any():
        return (0.0, 0)
    for k in range(len(S.V)):
        z = float(S.V[k, 0, 2])
        w = ML.smoothstep(S.top - band, S.top - 4.0, z)
        if w <= 0:
            continue
        S.V[k, :, :2] += (w * delta)[:, None] * dirs
    return (round(float(delta.max()), 2), int((delta > 0).sum()))


def hull_nonconvex(verts, faces, min_area=0.2):
    """Worst distance (m) of a hull vertex above the plane of a face of >= min_area m2 (0 for a clean hull)."""
    V = np.asarray(verts)
    worst = 0.0
    for f in faces:
        a = V[f[0]]
        n = np.cross(V[f[1]] - a, V[f[2]] - a)
        ln = np.linalg.norm(n)
        if 0.5 * ln < min_area:
            continue
        worst = max(worst, float(((V - a) @ (n / ln)).max()))
    return worst


def robust_hull(points):
    """hull_data, re-run with coarser welding when near-duplicate points (0.35 m joint pairs) leave a dent > 2 cm."""
    P0 = np.asarray(points, dtype=float)
    best = None
    for k, grid in enumerate((0.01, 0.01, 0.05, 0.05, 0.15, 0.3)):
        # big coplanar point sets (the z-floor projections) can derail the incremental hull: retry with a few mm of
        # jitter (different insertion order / no exact coplanarity) and coarser welding
        P = P0 if k == 0 else P0 + np.random.default_rng(k).normal(0.0, 0.004, P0.shape)
        try:
            v, f = hull_data(P, grid=grid)
        except ValueError:
            continue
        diag = float(np.linalg.norm(np.ptp(np.asarray(v), axis=0)))
        bad = max(hull_nonconvex(v, f), hull_worst(P0, v, f) - 0.02)
        if best is None or bad < best[0]:
            best = (bad, v, f)
        if bad <= max(0.015, 0.0008 * diag):
            return v, f
    return best[1], best[2]


def hull_worst(points, verts, faces):
    P = np.asarray(points, dtype=float); V = np.asarray(verts)
    worst = -1e9
    for f in faces:
        a = V[f[0]]; n = np.cross(V[f[1]] - a, V[f[2]] - a); ln = np.linalg.norm(n)
        if ln < 1e-12:
            continue
        worst = max(worst, float(((P - a) @ (n / ln)).max()))
    return worst


def tris_of(faces):
    return sum(len(f) - 2 for f in faces)


class Mesa:
    def __init__(self, defn, scale=1.0):
        self.defn = defn
        self.scale = scale
        seed = defn["seed"]
        self.cols = []
        self.parts = []      # dict(kind, verts, faces, size, col)
        for ci, cs in enumerate(defn["columns"]):
            col = ML.Column(cs, random.Random(seed * 31 + ci), seed * 13 + ci)
            tal = cs.get("talus")
            zlow = col.z0 + (tal.get("hmin", 0.55 * tal["h"]) - 2.0 if tal else 0.0)
            col.build(cs.get("spacing", 3.0) * scale, zlow)
            self.cols.append(col)
        # elevated tiers: find the column each stands on; close the support's channel / bay notches under the upper
        # tier so neither its rock nor its tread sand ever hangs over the cliff below
        self.support = {}
        self.fill = {}
        for ci, col in enumerate(self.cols):
            if col.z0 <= 0:
                continue
            cand = [c for c in self.cols if abs(c.top - col.z0) < 1e-6]
            if cand:
                ctr = np.array([[col.cx, col.cy]])
                sup = max(cand, key=lambda c: float(ML.signed_dist_poly(ctr, c.V[-1][:, :2])[0]))
                self.support[ci] = sup
                self.fill[ci] = fill_under(sup, col, margin=defn.get("tread_margin", 2.5))
        for ci, (cs, col) in enumerate(zip(defn["columns"], self.cols)):
            v, f = col.mesh()
            self.parts.append(dict(kind="column", verts=v, faces=f, size=1e9, col=ci, mat=0))
            if cs.get("talus"):
                col.build_talus(pedestal_top=(col.z0 if col.z0 > 0 else None), support=self.support.get(ci),
                                inset=defn.get("tread_inset", 1.0))
                v, f = col.talus_mesh()
                self.parts.append(dict(kind="talus", verts=v, faces=f, size=1e9, col=ci, mat=1))
        self.place_blocks(random.Random(seed * 7 + 5))
        self.check = self.self_check()
        self.tris = sum(tris_of(p["faces"]) for p in self.parts)

    def self_check(self):
        """Self-intersections of every column ring, cap ring and talus ring in plan (must be 0)."""
        bad = {}
        for ci, col in enumerate(self.cols):
            caps, _ = col.cap_rings()
            rings = [col.V[k] for k in range(len(col.V))] + caps
            n = sum(ML.ring_self_intersections(r[:, :2]) for r in rings)
            nt = sum(ML.ring_self_intersections(col.G[k, :, :2]) for k in range(1, col.G.shape[0])) \
                if col.sp.get("talus") else 0
            if n or nt:
                bad[ci] = (n, nt)
        return bad

    def surface_bvh(self):
        """BVH of the column shells + talus sheets (what blocks rest on)."""
        from mathutils.bvhtree import BVHTree
        V, F = [], []
        for p in self.parts:
            if p["kind"] in ("column", "talus"):
                o = len(V)
                V += [tuple(v) for v in p["verts"]]
                F += [tuple(o + i for i in f) for f in p["faces"]]
        return BVHTree.FromPolygons(V, F)

    def surface_z(self, x, y, z0, up=12.0):
        """Height of the first surface below (x, y, z0 + up); ground plane 0 when nothing is hit."""
        hit = self._bvh.ray_cast(Vector((x, y, z0 + up)), Vector((0.0, 0.0, -1.0)), up + 400.0)
        return max(float(hit[0].z), 0.0) if hit[0] is not None else 0.0

    def s_to_if(self, col, s):
        """Arc length -> fractional sample index (samples are not evenly spaced: joint pairs at facet corners)."""
        L = col.fp.L
        ss = np.concatenate([col.s, [col.s[0] + L]])
        return float(np.interp(s % L if s % L >= col.s[0] else s % L + L, ss, np.arange(len(ss)))) % len(col.s)

    def place_blocks(self, rng):
        bd = self.defn.get("blocks", {})
        ground = [c for c in self.cols if c.z0 <= 0 and c.sp.get("talus")]
        if not ground:
            return
        self._bvh = self.surface_bvh()
        placed = []
        self.blocks = []
        self.settle_moves = []

        def try_place(col, size, t, i_f, scree=False):
            p = col.talus_point(i_f, t)
            r = size * 0.5
            for (q, rq) in placed:
                if (p[0] - q[0]) ** 2 + (p[1] - q[1]) ** 2 < (0.75 * (r + rq)) ** 2:
                    return False
            # scree and blocks under 2 m: a few chipped corners only (cheap); bigger blocks fully chipped + fractured
            nch = rng.choice([2, 3, 3, 4]) if (scree or size < 2.0) else None
            pts = ML.block_shape(rng, size, chips=not scree and nch is None, nchip=nch)
            Rm = ML.rot_matrix(rng.uniform(0, 2 * math.pi), rng.uniform(-0.3, 0.3), rng.uniform(-0.3, 0.3))
            pts = pts @ Rm.T
            zmin = pts[:, 2].min()
            sink = rng.uniform(0.25, 0.45) * (pts[:, 2].max() - zmin)
            pts = pts + np.array([p[0], p[1], p[2] - zmin - sink])
            # settle: every vertex of the lower half reaches >= 0.15 m below the surface under it (slope-aware), so
            # the downhill side never hovers (low sun would show light under it); the hull is re-taken below
            zc = 0.5 * (pts[:, 2].min() + pts[:, 2].max())
            mv = 0.0
            for q in pts:
                if q[2] < zc:
                    sz = self.surface_z(q[0], q[1], q[2])
                    if q[2] > sz - 0.15:
                        mv = max(mv, q[2] - (sz - 0.15))
                        q[2] = sz - 0.15
            self.settle_moves.append(mv)
            pts[:, 2] = np.maximum(pts[:, 2], 0.0)     # flatten anything under the ground plane (pivot min Z = 0)
            v, f = hull_data(pts)
            self.parts.append(dict(kind="scree" if scree else "block", verts=v, faces=f, size=size, col=-1, mat=0))
            if not scree:
                placed.append((p, r))
            return True

        n = bd.get("n", 50)
        smin, smax = bd.get("size", (1.0, 5.0))
        weights = [col.fp.L for col in ground]
        tries = 0
        cnt = 0
        while cnt < n and tries < n * 30:
            tries += 1
            col = rng.choices(ground, weights)[0]
            size = smin + (smax - smin) * rng.random() ** 2.4
            t = min(1.25, max(0.18, rng.betavariate(2.2, 1.6) * 1.15 + 0.1))
            if size > 0.6 * smax:
                t = min(1.3, t + 0.15)      # big blocks roll furthest
            i_f = self.s_to_if(col, rng.uniform(0, col.fp.L))
            if try_place(col, size, t, i_f):
                cnt += 1
        # scree: chipped small blocks in CLUSTERS - fans below channels / bays / joints and debris piles along the
        # toe - with a sparse scatter between (an even scatter read as dice)
        ns = int(bd.get("scree", 120) * bd.get("scree_keep", 0.45))
        centres = []
        for col in ground:
            for c in col.channels:
                centres.append((col, c["s"], rng.uniform(0.35, 0.8), 1.6 if c.get("bay") else 1.2))
            for j in col.joints[: max(1, len(col.joints) // 2)]:
                centres.append((col, j["s"], rng.uniform(0.3, 0.75), 0.7))
            for _ in range(max(3, int(col.fp.L / 70.0))):
                centres.append((col, rng.uniform(0, col.fp.L), rng.uniform(0.82, 1.02), 1.0))
        cw = [c[3] for c in centres]
        k = 0
        tries = 0
        while k < ns and tries < ns * 12:
            tries += 1
            if rng.random() < 0.15:     # sparse scatter
                col = rng.choices(ground, weights)[0]
                s_ = rng.uniform(0, col.fp.L)
                t = rng.uniform(0.1, 1.1)
                size = 0.45 + 1.1 * rng.random() ** 1.8
            else:
                col, sc, tc, _ = rng.choices(centres, cw)[0]
                ds = rng.gauss(0.0, 6.0)
                dt = rng.gauss(0.0, 0.09)
                s_ = sc + ds
                t = min(1.12, max(0.06, tc + dt + 0.25 * abs(ds) / 30.0))
                near = math.exp(-(ds / 6.0) ** 2 - (dt / 0.09) ** 2)
                size = 0.45 + (0.7 + 1.4 * near) * rng.random() ** 1.5
            if try_place(col, size, t, self.s_to_if(col, s_), scree=True):
                k += 1
        # landslide blocks in front of a collapse scar
        for col in ground:
            if not col.scar:
                continue
            k = 0
            tries = 0
            a, b = bd.get("scar_size", (4.0, 10.0))
            while k < bd.get("scar_big", 0) and tries < 2000:
                tries += 1
                s_ = rng.uniform(0, col.fp.L)
                w = col.scar_w(s_)
                if rng.random() > w:
                    continue
                size = rng.uniform(a, b) if rng.random() < 0.6 else rng.uniform(smin * 1.5, a)
                if try_place(col, size, rng.uniform(0.3, 1.25), self.s_to_if(col, s_)):
                    k += 1
        self._bvh = None

    # ---------------------------------------------------------------- objects
    def to_object(self, name, mats, block_min=0.0, scree=True, kinds=None, piece_dirs=None):
        """kinds: restrict to these part kinds. piece_dirs: {kind: directions}; those parts are rebuilt as the
        convex hull of their extreme vertices along these directions (clean closed low-poly LOD pieces)."""
        bm = bmesh.new()
        for p in self.parts:
            if kinds is not None and p["kind"] not in kinds:
                continue
            if p["kind"] == "block" and p["size"] < block_min:
                continue
            if p["kind"] == "scree" and not scree:
                continue
            verts, faces = p["verts"], p["faces"]
            if piece_dirs is not None and p["kind"] in piece_dirs:
                V = np.asarray(verts)
                sel = sorted(set(int(i) for i in np.argmax(V @ piece_dirs[p["kind"]].T, axis=0)))
                if len(sel) >= 4:
                    try:
                        verts, faces = hull_data(V[sel], grid=1e-3)
                    except ValueError:
                        pass
            vs = [bm.verts.new(v) for v in verts]
            for f in faces:
                try:
                    bf = bm.faces.new([vs[i] for i in f])
                    bf.material_index = p["mat"]
                except ValueError:
                    pass
        bmesh.ops.triangulate(bm, faces=bm.faces[:], quad_method='BEAUTY', ngon_method='BEAUTY')
        me = bpy.data.meshes.new(name)
        bm.to_mesh(me)
        bm.free()
        ob = bpy.data.objects.new(name, me)
        bpy.context.scene.collection.objects.link(ob)
        for m in mats:
            me.materials.append(m)
        finish_mesh(ob)
        return ob

    def hulls(self, name, coll=None, tol=0.8, piece_tol=0.3, min_piece=0.9, cover=0.9, reach_z=3.0, link=1.2, max_span=12.0):
        """UCX hulls: column wedges + talus sectors (toe sectors split until they hug the toe within tol m), then
        EVERY fallen block / scree piece of >= min_piece m that is not already >= cover inside those hulls (0.3 m
        tolerance) gets a hull: pieces closer than `link` m share one (pile span <= max_span), so air bridged by a
        shared pile hull stays ~1 m.
        No 99-hull cap (UE takes any number of UCX_ hulls; names run _00 .. _NNN)."""
        sets = self.hull_sets(tol)
        self.hull_tol = tol
        planes = []
        for pts in sets:
            v, f = robust_hull(pts)
            V = np.asarray(v)
            F = np.asarray(f)
            n = np.cross(V[F[:, 1]] - V[F[:, 0]], V[F[:, 2]] - V[F[:, 0]])
            ln = np.linalg.norm(n, axis=1)
            ok = ln > 1e-9
            planes.append((n[ok] / ln[ok][:, None], V[F[ok, 0]], V.min(0) - 1, V.max(0) + 1))

        def frac_in(P):
            ins = np.zeros(len(P), bool)
            for n, a, lo, hi in planes:
                m = ~ins & (P >= lo).all(1) & (P <= hi).all(1)
                if not m.any():
                    continue
                q = P[m]
                ins[np.where(m)[0][(((q[:, None, :] - a[None]) * n[None]).sum(-1) <= piece_tol).all(1)]] = True
            return float(ins.mean())

        unc = []
        for p in self.parts:
            if p["kind"] not in ("block", "scree"):
                continue
            P = np.asarray(p["verts"])
            ext = float((P.max(0) - P.min(0)).max())
            if ext < min_piece:
                continue
            # pieces up on the apron (lowest point > 3 m, smaller than 3.5 m) sit on sand that is itself inside the
            # apron hulls, out of a car's reach: no hull needed (keeps the hull count down)
            if P[:, 2].min() > reach_z and ext < 3.5:
                continue
            if frac_in(P) >= cover:
                continue
            unc.append(dict(P=P, c=P.mean(0), r=0.5 * ext, ext=ext))
        unc.sort(key=lambda q: -q["ext"])
        # union-find over close pieces (bounding-sphere gap and real vertex gap <= link)
        par = list(range(len(unc)))
        glo = {i: q["P"].min(0) for i, q in enumerate(unc)}
        ghi = {i: q["P"].max(0) for i, q in enumerate(unc)}

        def find(i):
            while par[i] != i:
                par[i] = par[par[i]]
                i = par[i]
            return i
        for i in range(len(unc)):
            for j in range(i + 1, len(unc)):
                a, b = unc[i], unc[j]
                dc = float(np.linalg.norm(a["c"] - b["c"]))
                if dc - a["r"] - b["r"] > link:
                    continue
                dmin = float(np.min(np.linalg.norm(a["P"][:, None] - b["P"][None], axis=-1)))
                ri, rj = find(i), find(j)
                if dmin <= link and ri != rj:
                    lo = np.minimum(glo[ri], glo[rj])
                    hi = np.maximum(ghi[ri], ghi[rj])
                    if float(np.linalg.norm((hi - lo)[:2])) <= max_span:     # piles only, never long chains
                        par[ri] = rj
                        glo[rj], ghi[rj] = lo, hi
        groups = {}
        for i in range(len(unc)):
            groups.setdefault(find(i), []).append(i)
        self.piece_hulls = len(groups)
        self.piece_uncovered = len(unc)
        for g in sorted(groups.values(), key=lambda g: -max(unc[i]["ext"] for i in g)):
            sets.append(np.vstack([unc[i]["P"] for i in g]))
        out = []
        width = 2 if len(sets) <= 100 else 3
        for points in sets:
            v, f = robust_hull(points)
            nm = f"UCX_{name}_{len(out):0{width}d}"
            me = bpy.data.meshes.new(nm)
            me.from_pydata(v, [], f)
            me.update()
            ob = bpy.data.objects.new(nm, me)
            (coll or bpy.context.scene.collection).objects.link(ob)
            ob.display_type = 'WIRE'
            out.append(ob)
        return out

    def hull_sets(self, tol):
        out = []
        add = out.append
        for col in self.cols:
            Ns = len(col.s)
            ground = col.z0 <= 0
            K = 8 if ground else 4
            if col.fp.L < 150:
                K = min(K, 3 if not ground else 5)
            cut = np.linspace(0, Ns, K + 1).astype(int)
            ctr = np.array([col.cx, col.cy])
            zb = col.V[0, 0, 2]
            tal_h = col.sp["talus"]["hmin"] if col.sp.get("talus") else 0.0
            zsplit = min(col.top - 4, col.z0 + tal_h + 14.0) if ground else (col.z0 + col.top) * 0.5
            sections = [(zb, zsplit), (zsplit, col.top)]
            for a, b in zip(cut[:-1], cut[1:]):
                idx = list(range(a, b + 1))
                idx = [i % Ns for i in idx]
                sub = idx[::2] + ([idx[-1]] if (len(idx) - 1) % 2 else [])
                for (za, zz) in sections:
                    pts = []
                    for zq in np.linspace(za, zz, 6 if zz - za > 24 else 4):
                        for i in sub:
                            w = col.wall_xy(i, min(zq, col.top - 4.0))
                            pts.append((w[0], w[1], zq))
                        pts.append((ctr[0], ctr[1], zq))
                    out_pts = np.array(pts)
                    add(out_pts)
            if col.sp.get("talus"):
                G = col.G
                T = col.T
                zfloor = 0.0 if ground else col.z0 - 0.3
                if ground:
                    Kt = int(np.clip(round(col.fp.L / 40.0), 8, 16))   # long perimeters: narrower sectors
                    # 4 radial bands: the concave-up apron toe is hugged closely (cars can reach it)
                    bands = [(1, 3), (3, 5), (5, 6), (6, len(T) - 1)]
                else:
                    # tread sand on an elevated tier (one hull around a small pinnacle: it is inside the rock anyway)
                    Kt = 1 if col.fp.L < 120 else int(np.clip(round(col.fp.L / 45.0), 2, 6))
                    bands = [(1, len(T) - 1)]
                clip = getattr(col, "talus_clip", None)
                cut = np.linspace(0, Ns, Kt + 1).astype(int)
                for a, b in zip(cut[:-1], cut[1:]):
                    sub = [i % Ns for i in range(a, b + 1)]      # every sample: hull hugs the apron in plan
                    if clip is not None:
                        sub = [i for i in sub if clip[i] >= 0.12]
                        if len(sub) < 2:
                            continue
                    for (k0, k1) in bands:
                      for ss in (toe_split(G, sub, k0, k1, tol) if ground and k1 >= len(T) - 2 else [sub]):
                        pts = []
                        for k in range(k0, k1 + 1):
                            for i in ss:
                                p = G[k, i]
                                pts.append(tuple(p))
                                pts.append((p[0], p[1], zfloor))
                        if k0 == 1:     # close against the cliff: the buried top ring (sand meets rock)
                            for i in ss:
                                p = G[0, i]
                                pts.append(tuple(p))
                                pts.append((p[0], p[1], zfloor))
                        add(np.array(pts))
        return out


def hull2d(P):
    """Monotone-chain convex hull (CCW) of 2D points."""
    P = sorted(set(map(tuple, np.round(P, 4))))
    if len(P) < 3:
        return np.array(P)

    def half(pts):
        h = []
        for p in pts:
            while len(h) >= 2 and ((h[-1][0] - h[-2][0]) * (p[1] - h[-2][1]) - (h[-1][1] - h[-2][1]) * (p[0] - h[-2][0])) <= 0:
                h.pop()
            h.append(p)
        return h
    lo, hi = half(P), half(P[::-1])
    return np.array(lo[:-1] + hi[:-1])


def toe_dent(G, sub, k0, k1):
    """How far (m, plan) the convex hull of this apron sector bridges past its toe ring (dents in the toe outline)."""
    P = G[k0:k1 + 1][:, sub, :2].reshape(-1, 2)
    H = hull2d(P)
    if len(H) < 3:
        return 0.0
    toe = G[k1, sub, :2]
    a, b = H, np.roll(H, -1, 0)
    ab = b - a
    ap = toe[:, None, :] - a[None]
    t = np.clip((ap * ab[None]).sum(-1) / np.maximum((ab * ab).sum(-1), 1e-12)[None], 0, 1)
    d = np.linalg.norm(ap - t[..., None] * ab[None], axis=-1).min(1)
    return float(d.max())


def toe_split(G, sub, k0, k1, tol=0.8, min_len=4):
    """Split an apron sector (list of sample indices) in halves until its hull hugs the toe within tol m."""
    if len(sub) < min_len or toe_dent(G, sub, k0, k1) <= tol:
        return [sub]
    m = len(sub) // 2
    return toe_split(G, sub[:m + 1], k0, k1, tol, min_len) + toe_split(G, sub[m:], k0, k1, tol, min_len)


def piece_directions(n):
    """6 (axes), 14 (+corners) or 26 (+edges) unit directions."""
    D = []
    for x in (-1, 0, 1):
        for y in (-1, 0, 1):
            for z in (-1, 0, 1):
                k = abs(x) + abs(y) + abs(z)
                if k == 0 or (n == 6 and k != 1) or (n == 14 and k == 2):
                    continue
                D.append((x, y, z))
    D = np.array(D, float)
    return D / np.linalg.norm(D, axis=1)[:, None]


def fix_inverted_islands(ob):
    """Decimation can turn small closed pieces (scree/blocks) inside out or flat: flip negative-volume
    closed islands, delete collapsed ones. Returns (flipped, deleted)."""
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    bm.faces.ensure_lookup_table()
    seen, flipped, dead = set(), 0, []
    for f0 in bm.faces:
        if f0.index in seen:
            continue
        isl, stack = [], [f0]
        seen.add(f0.index)
        while stack:
            f = stack.pop()
            isl.append(f)
            for e in f.edges:
                for g in e.link_faces:
                    if g.index not in seen:
                        seen.add(g.index)
                        stack.append(g)
        edges = {e for f in isl for e in f.edges}
        if not all(len(e.link_faces) == 2 for e in edges):
            continue
        vol, area = 0.0, 0.0
        cen = sum((v.co for f in isl for v in f.verts), isl[0].verts[0].co * 0) / sum(len(f.verts) for f in isl)
        for f in isl:
            vs = [v.co - cen for v in f.verts]
            for i in range(1, len(vs) - 1):
                vol += vs[0].dot(vs[i].cross(vs[i + 1])) / 6.0
            area += f.calc_area()
        if vol < 0:     # also tiny collapsed slivers (kept: they can define the LOD bounds)
            bmesh.ops.reverse_faces(bm, faces=isl)
            flipped += 1
    if dead:
        bmesh.ops.delete(bm, geom=list(set(dead)), context='FACES')
        loose = [v for v in bm.verts if not v.link_faces]
        if loose:
            bmesh.ops.delete(bm, geom=loose, context='VERTS')
    bm.to_mesh(ob.data)
    bm.free()
    ob.data.update()
    return flipped, len(dead)


def finish_mesh(ob, sharp_deg=30.0):
    me = ob.data
    for p in me.polygons:
        p.use_smooth = True
    try:
        me.set_sharp_from_angle(angle=math.radians(sharp_deg))
    except Exception:
        pass
    box_uv(me)


def box_uv(me, tile=4.0, name="UVMap"):
    """UV0: box projection, 1 UV unit = 4 m (contract). Dominant axis per face."""
    uv = me.uv_layers.get(name) or me.uv_layers.new(name=name)
    me.uv_layers.active_index = list(me.uv_layers).index(uv)
    n = len(me.loops)
    co = np.zeros(len(me.vertices) * 3)
    me.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3)
    lv = np.zeros(n, int)
    me.loops.foreach_get("vertex_index", lv)
    pn = np.zeros(len(me.polygons) * 3)
    me.polygons.foreach_get("normal", pn)
    pn = np.abs(pn.reshape(-1, 3))
    ls = np.zeros(len(me.polygons), int)
    me.polygons.foreach_get("loop_start", ls)
    lt = np.zeros(len(me.polygons), int)
    me.polygons.foreach_get("loop_total", lt)
    ax = np.argmax(pn, 1)
    lax = np.repeat(ax, lt)
    P = co[lv]
    u = np.where(lax == 0, P[:, 1], P[:, 0])
    v = np.where(lax == 2, P[:, 1], P[:, 2])
    data = np.stack([u / tile, v / tile], 1).ravel()
    uv.data.foreach_set("uv", data)


def lightmap_uv(ob, name="UVLightmap"):
    me = ob.data
    uv = me.uv_layers.get(name) or me.uv_layers.new(name=name)
    me.uv_layers.active_index = list(me.uv_layers).index(uv)
    bpy.ops.object.select_all(action='DESELECT')
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.mode_set(mode='EDIT')
    bpy.ops.mesh.select_all(action='SELECT')
    bpy.ops.uv.smart_project(angle_limit=math.radians(60), island_margin=0.004)
    bpy.ops.object.mode_set(mode='OBJECT')
    me.uv_layers.active_index = 0
    try:
        me.uv_layers[0].active_render = True
    except Exception:
        pass


def fit(defn, lo=0.86):
    budget = defn["budget"]
    s = 1.0
    best = None
    for it in range(8):
        m = Mesa(defn, s)
        print(f"  fit {defn['name']} scale {s:.3f} -> {m.tris} tris")
        if m.tris <= budget and (best is None or m.tris > best.tris):
            best = m
        if lo * budget <= m.tris <= budget:
            return m
        # tris ~ 1/scale (rings fixed, samples ~ perimeter / spacing): solve for the column part only
        s *= (m.tris / (0.94 * budget)) ** 1.15
    return best or m
