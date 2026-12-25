"""Builds the Solar Canyon mesas and buttes with the same rock as the walls (rocklib.Face, closed on itself).

  Blender -b --factory-startup --python-exit-code 1 --python build_mesas.py -- [name part ...] [--preview DIR]

A mesa is one to five masses, each an outline (metres) with a face round it, a talus apron and a top. One map pair per mesa
(T_CanyonR_Mesa_<name>_N / _M), the masses stacked as rows; _N holds all three components of the object-space normal.
Every mesa is a different landform: what tells them apart on the horizon is the outline, so that is what is designed here.
"""
import json
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_rock as B   # noqa: E402
import rocklib as R      # noqa: E402


class Mass:
    """at (x, y) metres, yaw deg, half sizes a, b, height h; box: 2 = ellipse, 4 = square-shouldered; base = height it stands on.
    talus: how far the apron runs out per metre of height; sky(s) = height share along the outline (s = 0..1, 0 at +X)."""

    def __init__(self, x, y, a, b, h, yaw=0.0, box=3.0, base=0.0, talus=0.5, lam=2.4, rough=0.12, sky=None, seed=1, rows=1.0, foot=0.40, **kw):
        self.__dict__.update(locals())
        del self.__dict__["self"]


def lerpsky(*pts):
    xs, ys = zip(*pts)
    return lambda s: np.interp(s, xs, ys)


MESAS = {
    # long tableland, one end broken down, a low shoulder
    "Anvil": dict(seed=11, tris=24000, masses=[
        Mass(8, 6, 78, 50, 84, 12, 3.6, rows=1.0, sky=lerpsky((0, 1), (0.30, 1), (0.33, 0.93), (0.42, 0.92), (0.45, 0.66), (0.55, 0.62), (0.58, 0.95), (1, 1))),
        Mass(-66, -34, 34, 24, 47, 30, 2.6, rows=0.5, talus=0.55),
        Mass(66, -40, 9, 7, 61, 0, 2.4, rows=0.35, lam=1.3, talus=0.2)]),
    # tall narrow butte with a needle standing off its flank, on a wide cone
    "Sentinel": dict(seed=23, tris=20000, masses=[
        Mass(4, 3, 27, 20, 132, 20, 3.4, rows=1.0, talus=0.46, foot=0.44, sky=lerpsky((0, 1), (0.2, 1), (0.23, 0.92), (0.48, 0.90), (0.5, 0.97), (0.8, 1), (1, 1))),
        Mass(-31, -10, 8.5, 7, 104, 0, 2.3, rows=0.5, lam=1.5, talus=0.40, foot=0.46)]),
    # two steps: a broad bench and a second mesa on top of it
    "Terrace": dict(seed=37, tris=25000, masses=[
        Mass(0, 0, 84, 58, 52, 8, 3.0, rows=0.8, talus=0.62, foot=0.34),
        Mass(14, 5, 46, 30, 66, 22, 3.6, base=42, rows=0.8, talus=0.30, foot=0.28, sky=lerpsky((0, 1), (0.4, 1), (0.42, 0.88), (0.6, 0.86), (0.62, 1), (1, 1)))]),
    # two buttes on one apron, not the same height
    "Twins": dict(seed=41, tris=24000, masses=[
        Mass(-42, 4, 31, 23, 120, 10, 3.5, rows=0.8, talus=0.42),
        Mass(44, -6, 22, 19, 98, 40, 2.6, rows=0.65, talus=0.45, sky=lerpsky((0, 1), (0.5, 1), (0.52, 0.86), (0.8, 0.84), (0.82, 1), (1, 1)))]),
    # a wall one can see past: long, thin, notched, breaking up into pillars at one end
    "Fin": dict(seed=53, tris=22000, masses=[
        Mass(-14, 0, 68, 11, 72, 0, 3.2, rows=0.9, talus=0.36, lam=1.9, foot=0.34, rough=0.05,
             sky=lerpsky((0, 0.70), (0.08, 0.72), (0.09, 0.90), (0.24, 1), (0.36, 0.97), (0.38, 0.74), (0.46, 0.70), (0.54, 0.70), (0.62, 0.74), (0.64, 0.97), (0.76, 1), (0.91, 0.90), (0.92, 0.72), (1, 0.70))),
        Mass(68, 3, 8, 6.5, 58, 15, 2.4, rows=0.4, lam=1.4, talus=0.34, foot=0.38),
        Mass(90, -2, 5.5, 5, 43, 50, 2.2, rows=0.3, lam=1.1, talus=0.34, foot=0.40)]),
    # low ruins: a gutted mesa, lumps and pillars in a ring
    "Broken": dict(seed=67, tris=26000, masses=[
        Mass(-45, 20, 58, 34, 60, 20, 3.0, rows=0.8, talus=0.55, sky=lerpsky((0, 0.8), (0.12, 0.8), (0.14, 1), (0.5, 1), (0.53, 0.68), (0.7, 0.62), (0.72, 0.8), (1, 0.8))),
        Mass(62, -28, 36, 24, 44, -25, 2.6, rows=0.55, talus=0.6),
        Mass(40, 46, 9, 8, 52, 0, 2.3, rows=0.35, lam=1.4, talus=0.42),
        Mass(18, -78, 20, 14, 30, 60, 2.6, rows=0.35, talus=0.7, lam=1.8),
        Mass(88, 26, 6, 5, 36, 0, 2.2, rows=0.25, lam=1.1, talus=0.4)]),
    # the great one: rises toward a sheer prow
    "Prow": dict(seed=79, tris=27000, masses=[
        Mass(10, 0, 96, 46, 144, 0, 2.7, rows=1.0, talus=0.44, foot=0.42, lam=3.0,
             sky=lerpsky((0, 1), (0.16, 1), (0.18, 0.93), (0.30, 0.90), (0.32, 0.80), (0.44, 0.78), (0.46, 0.63), (0.56, 0.62), (0.58, 0.79), (0.70, 0.81), (0.72, 0.91), (0.84, 0.94), (0.86, 1), (1, 1))),
        Mass(-82, -48, 30, 20, 62, 35, 2.8, rows=0.45, talus=0.6)]),
}
W = 2048
HT = 1024


def outline(ms, seed):
    """Closed plan curve resampled by length: (points, outward normals, perimeter)."""
    t = np.linspace(0, 2 * np.pi, 4000, endpoint=False)
    e = 2.0 / ms.box
    x = ms.a * np.sign(np.cos(t)) * np.abs(np.cos(t)) ** e
    y = ms.b * np.sign(np.sin(t)) * np.abs(np.sin(t)) ** e
    k = 1 + ms.rough * R.noise(np.cos(t) * 1.6 + 5.3, np.sin(t) * 1.6 + 2.1, seed) + 0.5 * ms.rough * R.noise(np.cos(t) * 3.7, np.sin(t) * 3.7 + 9.0, seed + 1)
    p = np.stack([x * k, y * k], -1)
    for _ in range(160):                        # rounded corners
        p = 0.5 * p + 0.25 * (np.roll(p, 1, 0) + np.roll(p, -1, 0))
    c, s = math.cos(math.radians(ms.yaw)), math.sin(math.radians(ms.yaw))
    p = p @ np.array([[c, s], [-s, c]])
    d = np.linalg.norm(np.roll(p, -1, 0) - p, axis=1)
    L = float(d.sum())
    cum = np.concatenate([[0], np.cumsum(d)])
    n = 2048
    q = np.arange(n) / n * L
    pc = np.concatenate([p, p[:1]])
    p = np.stack([np.interp(q, cum, pc[:, i]) for i in (0, 1)], -1)
    tg = np.roll(p, -3, 0) - np.roll(p, 3, 0)
    tg /= np.linalg.norm(tg, axis=1, keepdims=True)
    return p + np.array([ms.x, ms.y]), np.stack([tg[:, 1], -tg[:, 0]], -1), L


def build(name, d):
    import bmesh
    import bpy
    bpy.ops.wm.read_factory_settings(use_empty=True)
    seed = d["seed"]
    total = sum(m.rows for m in d["masses"])
    ss = 1 if B.FAST else 2
    w, ht = (W // 2, HT // 2) if B.FAST else (W, HT)
    N = np.zeros((ht, w, 3), np.float32) + 0.5
    M = np.zeros((ht, w, 4), np.float32) + 0.5
    parts, r0 = [], 0
    for i, ms in enumerate(d["masses"]):
        rows = int(ht * ms.rows / total) // 2 * 2 if i + 1 < len(d["masses"]) else ht - r0
        p, nr, L = outline(ms, seed * 7 + i)
        inset = min(ms.a, ms.b)
        h = ms.h
        y1 = min(0.055 * h, inset * 0.34)
        tab = dict(H=[h], zc0=[ms.foot * h], zr=[0.90 * h], y0=[-0.02 * h], yc0=[y1 * 0.6], yc1=[y1 * 0.85], ylip=[y1 * 1.5],
                   amp=[min(0.75 * ms.lam, inset * 0.12)], wide=[6.0 * ms.lam], toe=[-ms.talus * h])
        sky = ms.sky or (lambda s: np.ones_like(s))
        face = R.Face(L, h, h, seed * 13 + i, lam=ms.lam, periodic=True, tab=tab, alcove=0.5, skyline=lambda u, sky=sky, L=L: sky(np.mod(u / L, 1.0)))
        def spot(u, y, p=p, nr=nr, L=L):
            i = np.mod((np.asarray(u) / L * len(p)).astype(int), len(p))
            return (p[i, 0] - nr[i, 0] * y).astype(R.F), (p[i, 1] - nr[i, 1] * y).astype(R.F)
        face.plan = spot
        u, z, F, Hf, arc = B.field(face, L, w, rows, ss, plateau=0.09, back=inset, skirt=0.0)
        s = np.mod(u / L * len(p), len(p))
        i0 = np.floor(s).astype(int) % len(p)
        f = (s - np.floor(s))[:, None]
        pu = p[i0] * (1 - f) + p[(i0 + 1) % len(p)] * f
        nu = nr[i0] * (1 - f) + nr[(i0 + 1) % len(p)] * f
        nu /= np.linalg.norm(nu, axis=1, keepdims=True)
        X = pu[None, :, 0] - nu[None, :, 0] * F["y"]
        Y = pu[None, :, 1] - nu[None, :, 1] * F["y"]
        # the top closes on the spine of the outline
        c, sn = math.cos(math.radians(ms.yaw)), math.sin(math.radians(ms.yaw))
        lx, ly = X[Hf - 1] - ms.x, Y[Hf - 1] - ms.y
        al = np.clip(lx * c + ly * sn, -(ms.a - ms.b * 0.7), ms.a - ms.b * 0.7) if ms.a > ms.b else 0 * lx
        cx, cy = ms.x + al * c, ms.y + al * sn
        t = ((np.arange(F["y"].shape[0] - Hf) + 1.0) / (F["y"].shape[0] - Hf))[:, None]
        X[Hf:] = X[Hf - 1] + (cx - X[Hf - 1]) * t
        Y[Hf:] = Y[Hf - 1] + (cy - Y[Hf - 1]) * t
        z = z + ms.base
        z[Hf:] = z[Hf:] * (1 - t) + t * np.mean(z[-1])
        P3 = np.stack([X, Y, z], -1).astype(R.F)
        du = np.roll(P3, -1, 1) - np.roll(P3, 1, 1)
        n = np.cross(du, np.gradient(P3, axis=0))
        n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)
        n = R.pool(n, ss)
        n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)
        k = 2 * ss
        ao = R.occlusion(R.pool(F["y"], k), (u[1] - u[0]) * k, R.pool(z, k))
        ao = np.repeat(np.repeat(ao, 2, 0), 2, 1)
        ao[Hf // ss:] = 0.95                         # tops lie open: the height field sees them as the floor of a slot
        G = {q: R.pool(v, ss) for q, v in F.items()}
        N[r0:r0 + rows] = n * np.array([0.5, -0.5, 0.5]) + 0.5
        M[r0:r0 + rows] = np.stack([ao, G["crack"], G["var"], G["tone"] * 0.5 + 0.5], -1)
        parts.append((R.pool(P3, ss), G["talus"], r0, rows, ms))
        r0 += rows
    tdir = B.PREVIEW or B.OUT + "/textures"
    os.makedirs(tdir, exist_ok=True)
    B.write_png("{}/T_CanyonR_Mesa_{}_N.png".format(tdir, name), N[::-1])
    B.write_png("{}/T_CanyonR_Mesa_{}_M.png".format(tdir, name), M[::-1])
    full = "SM_Canyon_Mesa_" + name
    mat = bpy.data.materials.new("M_CanyonR_Mesa_" + name)
    objs, tr = [], []
    area = [pp[4].h * (pp[4].a + pp[4].b) for pp in parts]
    for lod, ratio in enumerate((1.0, 0.5, 0.2, 0.08)):
        obs = []
        for (pos, tal, rr, rows, ms), ar in zip(parts, area):
            step = max(1, w // 1024)
            top = rows - int(rows * 0.09 * 0.25)          # the last stretch before the ridge line is one polygon
            ri = np.unique(np.r_[0:top:step, top - 1])
            over = 2                                     # the strip runs a few columns past its own start: no seam to close, U wraps
            ci = np.r_[0:w + over * step:step]
            src = pos[ri][:, ci % w]
            ob = B.grid_mesh(full, src, None, tal[ri][:, ci % w], None)
            uv = np.stack(np.meshgrid((ci + 0.5) / w, (rr + ri + 0.5) / ht), -1).reshape(-1, 2)
            li = np.zeros(len(ob.data.loops), np.int32)
            ob.data.loops.foreach_get("vertex_index", li)
            ob.data.uv_layers[0].data.foreach_set("uv", uv[li].reshape(-1).astype(np.float32))
            bm = bmesh.new()
            bm.from_mesh(ob.data)
            bm.verts.ensure_lookup_table()
            nc = len(ci)
            uvb = bm.loops.layers.uv.active
            f = bm.faces.new([bm.verts[(len(ri) - 1) * nc + q] for q in range(nc - over)])
            for lp in f.loops:
                lp[uvb].uv = uv[lp.vert.index]
            bmesh.ops.triangulate(bm, faces=[f])
            bm.to_mesh(ob.data)
            bm.free()
            B.decimate(ob, int(d["tris"] * ratio * ar / sum(area)))
            obs.append(ob)
        bpy.ops.object.select_all(action="DESELECT")
        for o in obs:
            o.select_set(True)
        bpy.context.view_layer.objects.active = obs[0]
        if len(obs) > 1:
            bpy.ops.object.join()
        obs[0].name = full + ("_LOD%d" % lod if lod else "")
        B.finish(obs[0], mat)
        objs.append(obs[0])
        tr.append(sum(len(q.vertices) - 2 for q in obs[0].data.polygons))
    allp = np.concatenate([pp[0].reshape(-1, 3) for pp in parts])
    print("MESA", name, "tris", tr, "lo", allp.min(0).round(1), "hi", allp.max(0).round(1), flush=True)
    if B.PREVIEW:
        for o in objs[1:]:
            o.hide_render = True
        return objs[0]
    B.record("Mesa_" + name, (400.0, 250.0), True)
    hs = []
    for pos, tal, rr, rows, ms in parts:
        foot = ms.base + ms.foot * ms.h
        for lo, hi in ((ms.base - 1, foot), (foot, 1e9)):
            s = pos[::4, :: w // 48].reshape(-1, 3)
            s = s[(s[:, 2] >= lo) & (s[:, 2] <= hi)]
            bm = bmesh.new()
            for q in s:
                bm.verts.new([float(v) for v in q])
            bmesh.ops.convex_hull(bm, input=bm.verts)
            for v in [v for v in bm.verts if not v.link_faces]:
                bm.verts.remove(v)
            me = bpy.data.meshes.new("h")
            bm.to_mesh(me)
            bm.free()
            o = bpy.data.objects.new("UCX_{}_{:02d}".format(full, len(hs)), me)
            bpy.context.scene.collection.objects.link(o)
            B.decimate(o, 60)
            hs.append(o)
    B.to_cm(objs + hs)
    B.export("{}/meshes/{}.fbx".format(B.OUT, full), [objs[0]] + hs)
    for lod in (1, 2, 3):
        B.export("{}/meshes/{}_LOD{}.fbx".format(B.OUT, full, lod), [objs[lod]])
    return objs[0]


if __name__ == "__main__":
    for nm, dd in MESAS.items():
        if B.ONLY and not any(k in nm for k in B.ONLY):
            continue
        ob = build(nm, dd)
        if B.PREVIEW:
            import preview as V
            import bpy

            class Q:
                name = "Mesa_" + nm
            m = V.node_mat(Q, B.PREVIEW, True)
            ob.data.materials.clear()
            ob.data.materials.append(m)
            V.render("{}/Mesa_{}.png".format(B.PREVIEW, nm), (-120, -330, 9), (0, 0, 48), 52, (1300, 760))
