"""Sand and gravel that lie over the edge of the asphalt: T_CanyonG_Verge_BC (A = coverage) / _N / _ORM and four mesh decals.

  Blender -b --factory-startup --python-exit-code 1 --python bake_verge.py [-- out_dir]

Four strips of 16 x 4 m share one 2048 atlas, top row first:
  A  blown sand: a thin sheet along the wall's foot that frays into streaks toward the lanes;
  B  a tongue of silt and gravel washed through under the wall, 3 to 4 m out;
  C  loose gravel and grit over a film of dust, thinning out from the wall;
  D  a drift: sand banked against the wall (the mesh rises 7 cm there) with a broken edge.
Every strip runs out to nothing at both ends, so strips can start and stop anywhere and overlap.
Mesh axes in Unreal: X along the road, wall at Y = 0, the road toward -Y.
"""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "CanyonRock", "rock"))
sys.argv = [a for a in sys.argv]
import rocklib as R      # noqa: E402
import build_rock as B   # noqa: E402

OUT = sys.argv[sys.argv.index("--") + 1] if "--" in sys.argv else HERE
W, H = 2048, 512
LX, LY = 16.0, 4.0
PX = LX / W                       # 7.8 mm

rng = np.random.RandomState(5)
u = (np.arange(W) + 0.5) / W * LX
v = (np.arange(H) + 0.5) / H * LY          # 0 = wall foot
U, V = np.meshgrid(u, v)
U, V = U.astype(np.float32), V.astype(np.float32)


def stones(cover, seed, n, rmin, rmax):
    """Scatter n stones where cover (0..1) allows: height (m), tint, mask."""
    r = np.random.RandomState(seed)
    h = np.zeros((H, W), np.float32)
    tint = np.zeros((H, W), np.float32)
    for _ in range(n):
        x, y = r.randint(0, W), int(r.uniform(0, 1) ** 1.4 * H)
        if r.uniform() > cover[y, x]:
            continue
        rad = rmin + (rmax - rmin) * r.uniform() ** 3
        k = max(1, int(np.ceil(rad / PX * 1.3)))
        yy, xx = np.mgrid[-k:k + 1, -k:k + 1] * PX
        a = r.uniform(0, 3.14)
        c, s = np.cos(a), np.sin(a)
        px, py = xx * c + yy * s, (yy * c - xx * s) * r.uniform(1.1, 1.8)
        d = np.maximum(np.maximum(np.abs(px), np.abs(py)) * 1.12, np.hypot(px, py)) / rad
        hh = np.clip(1 - d ** 2.4, 0, 1) * rad * 0.75
        ys, xs = np.arange(y - k, y + k + 1), np.arange(x - k, x + k + 1)
        ok = (ys >= 0) & (ys < H)
        ys = ys[ok]
        ix = np.ix_(ys, xs % W)
        hh = hh[ok]
        new = hh > h[ix]
        h[ix] = np.where(new, hh, h[ix])
        tint[ix] = np.where(new, r.uniform(-1, 1), tint[ix])
    return h, tint


ends = R.ss(0.0, 3.6, U) * R.ss(0.0, 3.6, LX - U)
big = R.fbm(U / 3.1, V / 2.6, 3, 4)
grain = R.noise(U / 0.016, V / 0.016, 9) * 0.6 + R.noise(U / 0.045, V / 0.035, 10) * 0.6
streak = R.fbm(U / 0.9 + V * 1.1, V / 0.10, 12, 4) + 0.5 * R.noise(U / 0.33 + V * 1.6, V / 0.035, 14)
rows_bc, rows_n = [], []
for k in range(4):
    reach = [1.15, 2.9, 1.5, 1.75][k]
    lobe = R.fbm(U / 2.4 + 7 * k, np.zeros_like(U) + k * 3.3, 20 + k, 4)
    edge = (reach * (1 + 0.9 * lobe) * (0.25 + 0.75 * ends) - V) / reach            # 1 at the wall .. 0 at the edge of the lobe .. < 0
    if k == 1:
        mid = np.exp(-((U - 8.0) / (3.1 + 1.6 * R.noise(V / 1.1, V * 0 + 2.0, 31))) ** 2)
        edge = (3.7 * mid * (1 + 0.45 * lobe) - V) / 3.7
    dens = {0: 1.0, 1: 0.95, 2: 0.6, 3: 1.35}[k]
    s = edge * 1.25 * dens + 0.42 * big + 0.50 * streak * (0.5 + 0.5 * R.ss(0.7, 0.0, edge))
    sand = R.ss(-0.10, 0.34, s * ends ** 0.5 - 0.22 + 0.34 * grain - 0.7 * (1 - ends))
    if k == 2:
        sand *= 0.7
    cov = np.clip(R.ss(-0.35, 0.7, edge) * ends * (0.35 + 0.9 * R.ss(-0.2, 0.4, big)), 0, 1)
    hs, ts = stones(cov, 40 + k, [2600, 9000, 9500, 3600][k], 0.006, [0.022, 0.045, 0.034, 0.028][k])
    st = R.ss(0.0008, 0.003, hs)
    # heights: sand sheet a few mm to a few cm, ripples, stones on top
    ripple = 0.0022 * np.sin((U * 0.35 + V) * 6.283 / 0.085 + 2.5 * R.noise(U / 0.5, V / 0.4, 60)) * R.ss(0.5, 1.0, sand)
    height = 0.006 * sand + ripple + 0.0012 * grain * sand + 0.010 * R.fbm(U / 0.5, V / 0.4, 61, 3) * sand + hs * 1.0
    gx = np.gradient(height, axis=1) / PX
    gy = np.gradient(height, axis=0) / PX
    n = np.stack([-gx, gy, np.ones_like(gx)], -1)         # +G up the image (the row runs away from the wall going down): DirectX
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    col = np.array([0.47, 0.305, 0.180])[None, None] * (1 + 0.14 * big[..., None] + 0.12 * grain[..., None] + 0.10 * streak[..., None] * (sand[..., None] < 0.9))
    sc = np.array([0.40, 0.255, 0.165])[None, None] * (1 + 0.42 * ts[..., None]) * np.where(ts[..., None] > 0.55, np.array([1.05, 1.15, 1.3]), 1.0)
    col = col * (1 - st[..., None]) + sc * st[..., None]
    # a stone darkens the sand and asphalt under its lee
    lee = np.zeros_like(hs)
    for q in range(1, 5):
        lee = np.maximum(lee, np.roll(np.roll(hs, q, 1), q // 2, 0) - 0.0022 * q)
    lee = R.ss(0.0, 0.006, lee) * (1 - st)
    col *= (1 - 0.55 * lee)[..., None]
    a = np.maximum(np.maximum(sand * 0.96, st), lee * 0.55)
    a[:, :6] = 0
    a[:, -6:] = 0
    a[-6:, :] = 0
    if k > 0:
        a[:3, :] *= 0.5
    srgb = np.where(col <= 0.0031308, col * 12.92, 1.055 * np.clip(col, 0, 1) ** (1 / 2.4) - 0.055)
    rows_bc.append(np.concatenate([srgb, a[..., None]], -1))
    rows_n.append(n * 0.5 + 0.5)
os.makedirs(OUT, exist_ok=True)
B.write_png(os.path.join(OUT, "T_CanyonG_Verge_BC.png"), np.concatenate(rows_bc).astype(np.float32))
B.write_png(os.path.join(OUT, "T_CanyonG_Verge_N.png"), np.concatenate(rows_n).astype(np.float32))
B.write_png(os.path.join(OUT, "T_CanyonG_Verge_ORM.png"), np.tile(np.array([1.0, 0.94, 0.0], np.float32), (32, 32, 1)))

import bpy   # noqa: E402
os.makedirs(os.path.join(HERE, "meshes"), exist_ok=True)
for k in range(4):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    nx, ny = 8, 5
    vs, uv, fs = [], [], []
    for j in range(ny + 1):
        y = LY * (j / ny) ** 1.5
        for i in range(nx + 1):
            x = LX * (i / nx - 0.5)
            t = i / nx
            lift = 0.012 + (0.07 * max(0.0, 1 - y / 1.3) ** 2 * min(1.0, 3 * t, 3 * (1 - t)) if k == 3 else 0.0)
            vs.append((x, y, lift))
            uv.append((t, 1.0 - (k + y / LY) / 4.0))
    for j in range(ny):
        for i in range(nx):
            a = j * (nx + 1) + i
            fs.append((a, a + 1, a + nx + 2, a + nx + 1))
    name = "SM_Canyon_Decal_Verge_" + "ABCD"[k]
    me = bpy.data.meshes.new(name)
    me.from_pydata(vs, [], fs)
    l = me.uv_layers.new(name="UVMap")
    for i, lp in enumerate(me.loops):
        l.data[i].uv = uv[lp.vertex_index]
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    me.materials.append(bpy.data.materials.new("M_Canyon_DecalVerge"))
    for p in me.polygons:
        p.use_smooth = True
    B.to_cm([ob])
    B.export(os.path.join(HERE, "meshes", name + ".fbx"), [ob])
print("VERGE DONE")
