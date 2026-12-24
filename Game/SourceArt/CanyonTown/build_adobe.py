"""Adobe houses for the Solar Canyon town: SM_Canyon_Town_AdobeHouse, _B, _C, AdobeStore, YardWall_6m, Oven.
Every wall is one continuous skin that leans in, bulges a little and rolls over into an uneven parapet; openings are cut 30 cm deep
with a chamfered lip. All four sides have something to look at, because the back streets show their backs to the road.
Fronts face -Y (UE +Y), pivot = base centre. No geometry below z 0: the city generator stands a mesh on its lowest point, and
AApexScenery::BuildTownGround banks the soil against the walls. V of the stucco UV = height / 2 m (M_Canyon_AdobeMaster reads
the height above ground from it).
Run: Blender -b --factory-startup --python-exit-code 1 --python build_adobe.py [-- --preview <folder>]
"""
import math
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = "/Users/chirag13/development/racing-game/assets-src/environment/canyon/outpost/src"
sys.path.insert(0, SRC)
import olib as L  # noqa: E402

L.MESHES = os.path.join(HERE, "meshes")
import build_assets as B  # noqa: E402
from build_assets import CO, GV, PC, PR, PT, RU, SG, ST, WD, corrugated  # noqa: E402
from mathutils import Vector, noise  # noqa: E402
from olib import MB, box_pts, cell_uvs  # noqa: E402

FRONT, RIGHT, BACK, LEFT = 0, 1, 2, 3


def win(s, w=0.9, z0=1.0, z1=2.0, region="win_dark", trim=WD, shut=None, bars=False):
    return dict(s0=s - w / 2, s1=s + w / 2, z0=z0, z1=z1, kind="win", region=region, trim=trim, shut=shut, bars=bars)


def door(s, mat=PT, w=0.95, z1=2.15, z0=0.16):
    return dict(s0=s - w / 2, s1=s + w / 2, z0=z0, z1=z1, kind="door", mat=mat)


def hole(s, w, z0, z1):
    return dict(s0=s - w / 2, s1=s + w / 2, z0=z0, z1=z1, kind="hole")


def adobe(mb, x0, x1, y0, y1, H, ops=None, lod=0, seed=1, par=0.5, r=0.50, z0=0.0, batter=0.035, roof=True, vigas=None, horn=0.10):
    """One rounded volume. ops: {side: [openings]}, s along the side from its left end as seen from outside."""
    ops = ops or {}
    t = 0.34 if lod < 2 else 0.0
    W, D = x1 - x0, y1 - y0
    lens = (W, D, W, D)
    segs = (5, 3, 2, 1)[lod]
    step = (0.8, 1.6, 4.0, 9.0)[lod]

    def base(side, s, out):
        """Plan point on a side (s from its left end seen from outside), pushed outward by out."""
        if side == FRONT:
            return x0 + s, y0 - out
        if side == RIGHT:
            return x1 + out, y0 + s
        if side == BACK:
            return x1 - s, y1 + out
        return x0 - out, y1 - s

    # stations round the plan: (side, s, corner angle or None)
    st = []
    for side in range(4):
        n = lens[side]
        cuts = {r, n - r}
        for o in ops.get(side, ()):
            cuts |= {o["s0"], o["s1"]}
        cuts = sorted(cuts)
        for a, b in zip(cuts, cuts[1:]):
            k = max(1, int(round((b - a) / step)))
            st += [(side, a + (b - a) * i / k, None) for i in range(k)]
        st.append((side, cuts[-1], None))
        st += [(side, n, i / segs) for i in range(1, segs)]
    top = H + par
    rows = [z0]
    zc = {round(z, 4) for o in sum(ops.values(), []) for z in (o["z0"], o["z1"])} if lod < 3 else set()
    fill = [z0 + 0.45, z0 + (H - z0) * 0.55, H - 0.35, H + 0.1] if lod < 2 else [H]
    rows += sorted(z for z in zc | {f for f in fill if all(abs(f - q) > 0.14 for q in zc)} if z0 < z < top - 0.2)
    crown = [(top - 0.16, 0.0), (top - 0.05, 0.05), (top, 0.16), (top - 0.02, 0.30), (top - 0.10, 0.38)] if lod < 2 else [(top - 0.08, 0.0), (top, 0.14), (top - 0.05, 0.38)]
    if lod == 3:
        crown = [(top, 0.0), (top - 0.02, 0.35)]

    def pt(i, z, inset, crownz=False):
        side, s, ang = st[i % len(st)]
        lift = 0.0
        if ang is None:
            x, y = base(side, s, 0.0)
        else:
            cx, cy = base(side, lens[side] - r, -r)
            a = math.radians(-90 + 90 * side) + ang * math.pi / 2
            x, y = cx + math.cos(a) * r, cy + math.sin(a) * r
        # pull toward the middle by the lean and the inset, along the side's normal (corner points along their radius)
        lean = batter * max(z - z0, 0.0) + inset
        if ang is None:
            nx, ny = ((0, -1), (1, 0), (0, 1), (-1, 0))[side]
        else:
            nx, ny = math.cos(a), math.sin(a)
        if lod < 3:
            lean -= 0.045 * noise.noise(Vector((x * 0.55, y * 0.55, z * 0.7 + seed * 7.3)))
        if crownz and lod < 3:
            lift = 0.13 * noise.noise(Vector((x * 0.45, y * 0.45, seed * 3.1 + 40.0)))
            near = min(math.hypot(x - qx, y - qy) for qx in (x0, x1) for qy in (y0, y1))
            t2 = max(0.0, 1.0 - max(near - 0.45, 0.0) / 1.4)
            lift += horn * t2 * t2 * (3 - 2 * t2)
        return Vector((x - nx * lean, y - ny * lean, z + lift))

    acc = [0.0]
    N = len(st)
    for i in range(N):
        acc.append(acc[-1] + (pt(i + 1, z0, 0) - pt(i, z0, 0)).length)

    def opening_at(i, za, zb):
        side, s, ang = st[i]
        s1 = st[(i + 1) % N]
        if ang is not None or s1[0] != side or s1[2] is not None:
            return None
        m, zm = (s + s1[1]) / 2, (za + zb) / 2
        for o in ops.get(side, ()):
            if o["s0"] - 1e-4 < m < o["s1"] + 1e-4 and o["z0"] - 1e-4 < zm < o["z1"] + 1e-4:
                return o
        return None

    grid = [[pt(i, z, 0.0) for i in range(N)] for z in rows]
    lv = list(rows)
    for z, ins in crown:
        grid.append([pt(i, z, ins, True) for i in range(N)])
        lv.append(z + (0.0 if ins < 0.2 else 0.001))
    for k in range(len(grid) - 1):
        for i in range(N):
            j = (i + 1) % N
            if lod < 3 and k + 1 < len(rows) and opening_at(i, lv[k], lv[k + 1]):
                continue
            q = [grid[k][i], grid[k][j], grid[k + 1][j], grid[k + 1][i]]
            uv = [(acc[i] / 2, q[0].z / 2), (acc[i + 1] / 2, q[1].z / 2), (acc[i + 1] / 2, q[2].z / 2 + 0.02 * (k >= len(rows))), (acc[i] / 2, q[3].z / 2 + 0.02 * (k >= len(rows)))]
            mb.face(q, ST, uv, True)
    # inside of the parapet and the roof
    if roof:
        inner = grid[-1]
        low = [Vector((p.x, p.y, H)) for p in inner]
        for i in range(N):
            j = (i + 1) % N
            mb.face([inner[i], inner[j], low[j], low[i]], ST, [(acc[i] / 2, inner[i].z / 2), (acc[i + 1] / 2, inner[j].z / 2), (acc[i + 1] / 2, H / 2), (acc[i] / 2, H / 2)], True)
        c = Vector(((x0 + x1) / 2, (y0 + y1) / 2, H + 0.05))
        for i in range(N):
            j = (i + 1) % N
            mb.face([low[i], low[j], c], ST, [(p.x / 2, H / 2) for p in (low[i], low[j], c)])

    for side, lst in ops.items():
        nx, ny = ((0, -1), (1, 0), (0, 1), (-1, 0))[side]

        def P(s, z, d):
            x, y = base(side, s, -d)
            k = batter * max(z - z0, 0) * (1.0 if d < 0.1 else 0.0)
            return Vector((x - nx * k, y - ny * k, z))

        def bx(s0, s1, za, zb, d0, d1, mat):
            a, b = P(s0, za, d0), P(s1, zb, d1)
            q0, q1 = base(side, s0, -d0), base(side, s1, -d1)
            mb.box((min(q0[0], q1[0]), min(q0[1], q1[1]), za), (max(q0[0], q1[0]), max(q0[1], q1[1]), zb), mat, grain='z' if (zb - za) > abs(s1 - s0) else ('x' if side in (FRONT, BACK) else 'y'))

        for o in lst:
            a, b, za, zb = o["s0"], o["s1"], o["z0"], o["z1"]
            if lod == 3:
                reg = "win_dark" if o["kind"] != "door" else "black"
                q = [P(a, za, -0.03), P(b, za, -0.03), P(b, zb, -0.03 + batter * zb), P(a, zb, -0.03 + batter * zb)]
                mb.face(q, SG, cell_uvs(reg))
                continue
            # the skin's own edge vertices, then a chamfered lip, then the reveal
            ids = [i for i in range(N) if st[i][0] == side and st[i][2] is None and a - 1e-4 <= st[i][1] <= b + 1e-4]
            rk = [k for k in range(len(rows)) if za - 1e-4 <= rows[k] <= zb + 1e-4]
            if not ids or not rk:
                continue
            loop = [grid[rk[0]][i] for i in ids] + [grid[k][ids[-1]] for k in rk[1:]] + [grid[rk[-1]][i] for i in reversed(ids[:-1])] + [grid[k][ids[0]] for k in reversed(rk[1:-1])]
            cs, cz = (a + b) / 2, (za + zb) / 2
            depth = 0.30 if o["kind"] != "hole" else 0.55

            def inward(p, d, shrink):
                q = Vector((p.x - nx * d, p.y - ny * d, p.z))
                cx, cy = base(side, cs, 0)
                q.x += (cx - q.x) * shrink * (1 if nx == 0 else 0)
                q.y += (cy - q.y) * shrink * (1 if ny == 0 else 0)
                q.z += (cz - q.z) * shrink
                return q
            lip = [inward(p, 0.05, 0.05) for p in loop]
            deep = [inward(p, depth, 0.07) for p in loop]
            for r0, r1, sm in ((loop, lip, True), (lip, deep, False)):
                for i in range(len(loop)):
                    j = (i + 1) % len(loop)
                    q = [r0[i], r0[j], r1[j], r1[i]]
                    mb.face(q, ST, [((v.x + v.y) / 2, v.z / 2) for v in q], sm)
            ins = 0.035 * (b - a)
            s0, s1, w0, w1 = a + ins, b - ins, za + 0.035 * (zb - za), zb - 0.035 * (zb - za)
            back = [P(s0, w0, depth - 0.02), P(s1, w0, depth - 0.02), P(s1, w1, depth - 0.02), P(s0, w1, depth - 0.02)]
            if o["kind"] == "win":
                mb.face(back, SG, cell_uvs(o["region"]))
                f = 0.055
                d0, d1 = depth - 0.10, depth - 0.02
                bx(s0, s0 + f, w0, w1, d0, d1, o["trim"])
                bx(s1 - f, s1, w0, w1, d0, d1, o["trim"])
                bx(s0 + f, s1 - f, w1 - f, w1, d0, d1, o["trim"])
                bx(s0 + f, s1 - f, w0, w0 + f, d0, d1, o["trim"])
                if lod < 2:
                    bx(cs - 0.02, cs + 0.02, w0 + f, w1 - f, d0 + 0.02, d1, o["trim"])
                    bx(s0 + f, s1 - f, cz - 0.02, cz + 0.02, d0 + 0.02, d1, o["trim"])
                    bx(a - 0.10, b + 0.10, za - 0.09, za, -0.09, 0.14, ST if o["trim"] is WD else o["trim"])
                    if o["bars"]:
                        for q in range(1, 5):
                            u = a + (b - a) * q / 5
                            bx(u - 0.012, u + 0.012, za, zb, 0.02, 0.045, RU)
                if o["shut"]:
                    w = (b - a) * 0.52
                    for u in (a - w - 0.03, b + 0.03):
                        bx(u, u + w, za - 0.03, zb + 0.03, -0.075 + batter * za, 0.0, o["shut"])
            elif o["kind"] == "door":
                mb.face(back, SG, cell_uvs("black"))
                k = 5 if lod < 2 else 1
                for q in range(k):
                    u0 = s0 + (s1 - s0) * q / k
                    bx(u0 + 0.006, u0 + (s1 - s0) / k - 0.006, w0, w1, depth - 0.07 - 0.012 * (q % 2), depth - 0.02, o["mat"])
                if lod < 2:
                    bx(s0, s1, w0 + 0.3, w0 + 0.42, depth - 0.11, depth - 0.07, o["mat"])
                    bx(s0, s1, w1 - 0.42, w1 - 0.3, depth - 0.11, depth - 0.07, o["mat"])
                    bx(a - 0.2, b + 0.2, 0.0, max(o["z0"], 0.06), -0.42, 0.05, CO)
            else:
                mb.face(back, SG, cell_uvs("black"))
            if lod < 3 and o["kind"] != "hole":      # timber lintel set into the plaster
                bx(a - 0.24, b + 0.24, zb + 0.01, zb + 0.17, -0.035 + batter * zb, 0.12, WD)
    # roof beams through the wall, on the named sides
    if vigas and lod < 3:
        rnd = random.Random(seed * 13 + 5)
        for side in vigas:
            n = lens[side]
            nx, ny = ((0, -1), (1, 0), (0, 1), (-1, 0))[side]
            k = max(2, int((n - 1.0) / (0.92 if lod < 2 else 1.84)))
            for i in range(k):
                s = 0.62 + (n - 1.24) * i / (k - 1)
                z = H - 0.18 + rnd.uniform(-0.03, 0.03)
                x, y = base(side, s, 0.0)
                o = rnd.uniform(0.36, 0.58)
                mb.cyl((x - nx * 0.25, y - ny * 0.25, z), (x + nx * o, y + ny * o, z - 0.02), rnd.uniform(0.075, 0.105), B.SEG(8, lod), WD)
    return mb


def canale(mb, x, y, z, nx, ny, lod):
    if lod > 1:
        return
    a, b = (0.10, 0.55)
    mb.box((min(x - ny * a, x + ny * a, x + nx * b), min(y - nx * a, y + nx * a, y + ny * b), z), (max(x - ny * a, x + ny * a, x + nx * b), max(y - nx * a, y + nx * a, y + ny * b), z + 0.14), WD)


def ramada(mb, x0, x1, y0, y1, z, lod, posts=4, seed=2, cloth=False):
    """Pole porch: peeled posts out of true, corbels, beam, rafters and a loose thatch of sticks."""
    r = random.Random(seed)
    for i in range(posts):
        x = x0 + 0.2 + (x1 - x0 - 0.4) * i / max(1, posts - 1)
        mb.cyl((x + r.uniform(-0.05, 0.05), y0 + 0.15, 0), (x, y0 + 0.15, z - 0.2), 0.095, B.SEG(8, lod), WD)
        if lod < 2:
            mb.box((x - 0.38, y0 + 0.06, z - 0.2), (x + 0.38, y0 + 0.24, z - 0.05), WD, grain='x')
    mb.cyl((x0 - 0.2, y0 + 0.15, z + 0.05), (x1 + 0.2, y0 + 0.15, z + 0.08), 0.11, B.SEG(8, lod), WD)
    n = int((x1 - x0) / (0.62 if lod < 2 else 1.6))
    for i in range(n + 1):
        x = x0 + (x1 - x0) * i / n
        o = r.uniform(0.15, 0.45)
        mb.cyl((x, y0 - o, z + 0.21), (x, y1 + 0.2, z + 0.25), 0.055, B.SEG(6, lod), WD)
    if lod == 0:
        y = y0 - 0.2
        while y < y1:
            mb.box((x0 - r.uniform(0.05, 0.4), y, z + 0.28 + r.uniform(0, 0.02)), (x1 + r.uniform(0.05, 0.4), y + 0.10, z + 0.33 + r.uniform(0, 0.03)), WD, grain='x')
            y += r.uniform(0.13, 0.2)
    else:
        mb.box((x0 - 0.2, y0 - 0.15, z + 0.28), (x1 + 0.2, y1, z + 0.33), WD, grain='x')


def oven(mb, x, y, lod, s=1.0):
    """Horno: a beehive oven on a low plinth."""
    k = B.SEG(14, lod)
    M = L._M((x, y, 0), (0, 0, 0.3), s)
    mb.lathe([(0.95, 0), (0.93, 0.32), (0.80, 0.36), (0.82, 0.7), (0.70, 1.15), (0.42, 1.45), (0.0, 1.56)], k, ST, M)
    if lod < 3:
        mb.box((-0.21, -0.835, 0.42), (0.21, -0.55, 0.86), SG, M, cells={"-y": "black", "-x": "black", "+x": "black", "+z": "black"})


def ladder(mb, a, b, w, lod):
    if lod > 1:
        return
    a, b = Vector(a), Vector(b)
    side = Vector((w / 2, 0, 0))
    for q in (-1, 1):
        mb.cyl(a + side * q, b + (b - a).normalized() * 0.5 + side * q * 0.8, 0.045, 6, WD)
    n = int((b - a).length / 0.34)
    for i in range(1, n):
        p = a.lerp(b, i / n)
        mb.cyl(p - side * 1.15, p + side * 1.15, 0.028, 5, WD)


def firewood(mb, x, y, n, lod, seed=1):
    if lod > 1:
        return
    r = random.Random(seed)
    for k in range(n):
        lay = 0 if k < n * 0.42 else (1 if k < n * 0.75 else 2)
        i = k - (0 if lay == 0 else int(n * 0.42) + 1 if lay == 1 else int(n * 0.75) + 1)
        mb.cyl((x + i * 0.17 + lay * 0.09, y - r.uniform(0.3, 0.42), 0.09 + lay * 0.15), (x + i * 0.17 + lay * 0.09, y + r.uniform(0.25, 0.35), 0.09 + lay * 0.15), r.uniform(0.06, 0.09), 6, WD)


def washing(mb, p, q, z, lod, seed=4):
    if lod > 1:
        return
    r = random.Random(seed)
    p, q = Vector((p[0], p[1], 0)), Vector((q[0], q[1], 0))
    for e in (p, q):
        mb.cyl(e, e + Vector((0, 0, z + 0.15)), 0.05, 6, WD)
    d = (q - p).normalized()
    a = 0.4
    while a < (q - p).length - 0.9:
        w, h = r.uniform(0.4, 0.95), r.uniform(0.5, 1.15)
        c = p + d * a + Vector((0, 0, z - h))
        mb.quad(c, d * w, Vector((0.03, 0.05, h)), (PC, PC, PT, PR, PC)[r.randrange(5)], double=True)
        a += w + r.uniform(0.05, 0.5)


def pots(mb, pts, lod, seed=3):
    r = random.Random(seed)
    if lod > 1:
        return
    for x, y in pts:
        h = r.uniform(0.32, 0.6)
        mb.lathe([(h * 0.28, 0), (h * 0.44, h * 0.45), (h * 0.3, h * 0.85), (h * 0.38, h)], B.SEG(10, lod), RU, L._M((x, y, 0)))


def chimney(mb, x, y, z, lod):
    adobe(mb, x - 0.32, x + 0.32, y - 0.32, y + 0.32, z, None, max(lod, 1), 9, 0.1, 0.16, z - 1.2, 0.05, False)
    if lod < 2:
        mb.cyl((x, y, z), (x, y, z + 0.42), 0.12, B.SEG(8, lod), RU)


def house_a(lod):
    """The front porch house: long low room, a taller room stepped back, oven in the yard."""
    mb = MB()
    adobe(mb, -5.0, 1.7, -2.8, 3.4, 3.2, {FRONT: [win(1.45, 0.95, shut=PT), door(3.3, PT), win(5.3, 1.05, region="win_trailer", shut=PT)],
                                         LEFT: [win(2.0, 0.8, 1.15, 1.95), win(4.4, 0.6, 1.45, 2.0, bars=True)],
                                         BACK: [win(1.8, 0.8, 1.1, 2.0), door(4.2, WD, 0.9), hole(5.7, 0.35, 2.1, 2.5)]}, lod, 1, vigas=(FRONT, BACK))
    adobe(mb, 1.2, 6.0, -1.5, 4.4, 4.3, {FRONT: [win(2.4, 1.25, 1.0, 2.25, region="win_trailer", trim=PT)], RIGHT: [win(1.7, 0.8, 1.2, 2.1), win(4.3, 0.8, 1.2, 2.1, trim=PT)],
                                         BACK: [win(1.5, 0.75, 1.3, 2.1), win(3.3, 0.75, 1.3, 2.1)]}, lod, 2, 0.55, vigas=(FRONT, RIGHT), horn=0.16)
    ramada(mb, -4.7, 1.2, -5.0, -2.7, 2.62, lod)
    mb.box((-4.9, -5.05, 0), (1.4, -2.7, 0.12), CO)
    chimney(mb, 4.9, 3.5, 5.5, lod)
    ladder(mb, (0.35, 4.35, 0.0), (0.35, 3.55, 3.45), 0.5, lod)
    firewood(mb, -4.7, 3.9, 13, lod)
    pots(mb, ((-4.5, -3.2), (-2.6, -3.15), (0.9, -3.2), (4.9, -1.95), (5.4, -2.0)), lod)
    canale(mb, -4.0, -2.75, 3.28, 0, -1, lod)
    canale(mb, 5.95, 1.0, 4.4, 1, 0, lod)
    if lod < 2:
        mb.box((-1.2, -3.35, 0.12), (0.4, -2.95, 0.55), WD, grain='x')
        B.ac_unit(mb, (3.4, 2.2, 4.33), lod=lod)
    return mb


def house_b(lod):
    """L-shaped, three heights, an outside stair to the roof terrace, washing across the yard."""
    mb = MB()
    adobe(mb, -5.2, 0.6, -0.6, 4.6, 3.0, {FRONT: [win(1.5, 0.85, shut=PR), door(3.6, PR)], LEFT: [win(2.4, 0.85)], BACK: [win(1.6, 0.8, 1.1, 2.0), win(4.2, 0.6, 1.4, 2.0, bars=True)]},
          lod, 4, 0.45, vigas=(FRONT, LEFT))
    adobe(mb, 0.0, 5.4, -4.4, 1.9, 3.5, {FRONT: [win(1.3, 0.85, trim=PT, bars=True), win(3.9, 0.95, region="win_trailer", trim=PT)], LEFT: [door(1.7, PT), win(3.0, 0.6, 1.3, 2.0)] if lod < 9 else [],
                                         RIGHT: [win(1.6, 0.85), win(4.5, 0.85)]}, lod, 5, 0.5, vigas=(FRONT, RIGHT))
    adobe(mb, 0.9, 5.0, 1.3, 5.0, 5.6, {FRONT: [door(1.3, PT, 0.85, 5.5, 3.62)], RIGHT: [win(1.9, 0.8, 1.3, 2.2), win(1.9, 0.8, 4.1, 4.95)], BACK: [win(1.3, 0.8, 1.2, 2.1), win(2.8, 0.8, 4.1, 4.95)],
                                       LEFT: [win(1.7, 0.7, 4.1, 4.9)]}, lod, 6, 0.4, vigas=(BACK, LEFT), horn=0.14)
    if lod < 3:     # stair up the side wall
        for i in range(9 if lod < 2 else 5):
            k = 9 if lod < 2 else 5
            a = i / k
            mb.box((5.35, -2.9 + 3.6 * a, 0), (6.25, -2.9 + 3.6 * (a + 1 / k), 3.5 * (a + 1 / k)), ST)
    ramada(mb, -4.8, -0.3, -2.9, -0.5, 2.45, lod, 3, 7)
    chimney(mb, -4.5, 3.8, 4.1, lod)
    washing(mb, (-5.6, -3.6), (-0.6, -3.9), 1.85, lod)
    pots(mb, ((-3.0, -1.0), (-0.5, -1.0), (0.3, -4.9), (5.2, -4.9)), lod, 5)
    canale(mb, 1.2, -4.35, 3.6, 0, -1, lod)
    canale(mb, -5.15, 1.2, 3.1, -1, 0, lod)
    if lod < 2:
        mb.lathe([(0.0, 3.55), (0.62, 3.55), (0.64, 4.6), (0.5, 4.75), (0.0, 4.8)], B.SEG(12, lod), GV, L._M((4.3, -2.9, 0)))
        firewood(mb, -4.9, 5.0, 10, lod, 8)
    return mb


def house_c(lod):
    """A small old one: thick, slumped, one room and a lean-to of poles and rusted sheet."""
    mb = MB()
    adobe(mb, -4.2, 2.0, -2.4, 2.8, 2.9, {FRONT: [win(1.5, 0.7, 1.05, 1.8, trim=PT), door(3.4, WD, 0.9, 2.05), win(5.1, 0.7, 1.05, 1.8, trim=PT)], LEFT: [win(2.5, 0.6, 1.2, 1.85)],
                                         BACK: [win(3.4, 0.7, 1.15, 1.9), hole(1.2, 0.3, 2.0, 2.35)]}, lod, 7, 0.38, 0.55, batter=0.06, vigas=(FRONT, BACK, LEFT), horn=0.05)
    adobe(mb, -5.6, -3.7, 0.2, 3.4, 2.1, {FRONT: [hole(0.95, 0.75, 0.0, 1.6)]}, lod, 8, 0.25, 0.5, batter=0.07, horn=0.0)
    corrugated(mb, 1.8, 5.6, -2.3, 2.5, 2.15, 2.62, RU, lod=max(lod, 1), pitch=0.3, amp=0.03)
    for x, y, z in ((5.4, -2.1, 2.1), (5.4, 0.1, 2.3), (5.4, 2.3, 2.5), (3.6, -2.1, 2.1)):
        mb.cyl((x, y, 0), (x + 0.04, y, z), 0.08, B.SEG(7, lod), WD)
    if lod < 3:
        for i in range(12 if lod < 2 else 4):       # coyote fence behind the lean-to
            k = 12 if lod < 2 else 4
            x = 2.1 + 3.4 * i / k
            mb.box((x, 2.38, 0), (x + 3.4 / k * 0.82, 2.46, 1.75 + 0.18 * math.sin(i * 2.7)), WD)
    oven(mb, -1.8, -5.0, lod, 0.95)
    chimney(mb, -3.3, -1.5, 3.8, lod)
    firewood(mb, 2.6, 1.4, 16, lod, 3)
    ladder(mb, (1.2, 3.7, 0.0), (1.2, 2.95, 3.1), 0.48, lod)
    pots(mb, ((-1.9, -2.75), (0.6, -2.8), (3.1, -1.6)), lod, 6)
    if lod < 2:
        d = B.drum(lod)
        mb.append(d, L._M((4.6, -1.5, 0)))
        mb.append(d, L._M((5.2, -1.9, 0)))
    return mb


def store(lod):
    """Two storeys: shop below under a tin awning, balcony room above, a store room at the side."""
    mb = MB()
    adobe(mb, -5.0, 3.0, -3.2, 4.2, 3.6, {FRONT: [win(1.6, 1.9, 0.8, 2.4, "win_diner", PT), door(3.8, PR, 1.0, 2.45), win(6.1, 1.9, 0.8, 2.4, "win_diner", PT)], LEFT: [win(2.2, 0.9, 1.2, 2.2), win(5.0, 0.9, 1.2, 2.2, bars=True)],
                                         BACK: [door(2.0, WD), win(5.2, 0.9, 1.3, 2.1, bars=True)]}, lod, 11, 0.28, horn=0.05)
    adobe(mb, -4.4, 2.4, -1.6, 4.0, 6.7, {FRONT: [win(1.4, 0.9, 4.6, 5.75, shut=PT), door(3.4, PT, 0.9, 5.95, 3.95), win(5.4, 0.9, 4.6, 5.75, shut=PT)], LEFT: [win(2.6, 0.85, 4.6, 5.6)],
                                          RIGHT: [win(2.6, 0.85, 4.6, 5.6)], BACK: [win(1.8, 0.85, 4.6, 5.6), win(4.9, 0.85, 4.6, 5.6)]}, lod, 12, 0.5, z0=3.5, vigas=(FRONT, LEFT, RIGHT, BACK), horn=0.16)
    adobe(mb, 2.6, 6.2, -2.0, 3.6, 2.8, {FRONT: [hole(1.8, 2.1, 0.0, 2.2)], RIGHT: [win(2.8, 0.7, 1.3, 2.0, bars=True)]}, lod, 13, 0.3, vigas=(RIGHT,), horn=0.05)
    for x in [-4.8 + 7.6 * i / 6 for i in range(7)]:
        mb.cyl((x, -3.05, 3.8), (x, -3.05, 4.85), 0.055, B.SEG(7, lod), WD)
    mb.box((-4.95, -3.12, 4.78), (2.95, -2.98, 4.9), WD, grain='x')
    if lod < 2:
        for i in range(38):
            mb.box((-4.72 + i * 0.2 - 0.016, -3.07, 3.95), (-4.72 + i * 0.2 + 0.016, -3.03, 4.78), WD)
    corrugated(mb, -4.9, 2.9, -4.8, -3.1, 2.68, 3.06, RU, lod=lod)
    for x in (-4.7, -1.0, 2.7):
        mb.cyl((x, -4.65, 0), (x, -4.65, 2.66), 0.07, B.SEG(7, lod), WD)
    mb.box((-3.6, -3.27, 3.12), (1.6, -3.16, 3.72), WD, grain='x')
    mb.quad((-3.5, -3.275, 3.17), (5.0, 0, 0), (0, 0, 0.5), SG, cell_uvs("shop_sign"))
    corrugated(mb, 3.55, 5.35, -1.8, -1.75, 0.05, 2.1, RU, lod=max(lod, 1))
    if lod < 2:
        mb.box((-2.6, -4.0, 0.12), (-1.95, -3.4, 0.72), WD)
        mb.box((1.9, -3.9, 0.12), (2.5, -3.4, 0.55), WD)
        mb.quad((-0.7, -2.9, 1.65), (0.0001 + 0.55, 0, 0), (0, 0, 0.3), SG, cell_uvs("open_sign"))
        B.ac_unit(mb, (-3.0, 2.5, 6.73), lod=lod)
    pots(mb, ((-4.6, -4.2), (2.6, -4.3), (6.0, -2.5)), lod, 9)
    canale(mb, -4.35, 1.6, 6.8, -1, 0, lod)
    chimney(mb, 1.7, 3.2, 7.9, lod)
    mb.box((-5.2, -4.8, 0), (3.2, -3.1, 0.12), CO)
    return mb


def yard_wall(lod):
    """6 m of low adobe wall, slumped and rounded, with a gap worn into its top."""
    mb = MB()
    n = 14 if lod < 2 else 5
    prof = [(-0.30, 0.0), (-0.24, 0.35), (-0.20, 0.80), (-0.13, 0.96), (0.0, 1.0), (0.13, 0.96), (0.20, 0.80), (0.24, 0.35), (0.30, 0.0)]
    rings = []
    for i in range(n + 1):
        x = -3.1 + 6.2 * i / n
        h = 1.22 + 0.16 * noise.noise(Vector((x * 0.7, 3.3, 0))) - 0.34 * math.exp(-((x - 1.1) / 0.55) ** 2)
        e = 0.35 if i in (0, n) else 1.0
        rings.append([Vector((x, y * (0.55 + 0.45 * e) + 0.05 * noise.noise(Vector((x, z * 2, 9.1))), z * h * (0.93 if e < 1 else 1.0))) for y, z in prof])
    for i in range(n):
        for k in range(len(prof) - 1):
            q = [rings[i][k], rings[i + 1][k], rings[i + 1][k + 1], rings[i][k + 1]]
            mb.face(q, ST, [(v.x / 2, v.z / 2) for v in q], True)
    mb.face(list(rings[0]), ST, [(v.y / 2, v.z / 2) for v in rings[0]])
    mb.face(list(reversed(rings[-1])), ST, [(v.y / 2, v.z / 2) for v in reversed(rings[-1])])
    return mb


def oven_piece(lod):
    mb = MB()
    oven(mb, 0, 0, lod)
    firewood(mb, 1.2, 0.2, 9, lod, 12)
    return mb


SPECS = [
    dict(name="SM_Canyon_Town_AdobeHouse", build=house_a, lods=True, ucx=[box_pts((-5, -2.8, 0), (1.7, 3.4, 3.7)), box_pts((1.2, -1.5, 0), (6, 4.4, 4.9)), box_pts((-4.9, -5.2, 2.5), (1.5, -2.8, 3.0))]),
    dict(name="SM_Canyon_Town_AdobeHouse_B", build=house_b, lods=True, ucx=[box_pts((-5.2, -0.6, 0), (0.6, 4.6, 3.5)), box_pts((0, -4.4, 0), (5.4, 1.9, 4.0)), box_pts((0.9, 1.3, 0), (5, 5, 6.0))]),
    dict(name="SM_Canyon_Town_AdobeHouse_C", build=house_c, lods=True, ucx=[box_pts((-4.2, -2.4, 0), (2, 2.8, 3.3)), box_pts((-5.6, 0.2, 0), (-3.7, 3.4, 2.4)), box_pts((1.8, -2.3, 2.0), (5.6, 2.5, 2.7))]),
    dict(name="SM_Canyon_Town_AdobeStore", build=store, lods=True, ucx=[box_pts((-5, -3.2, 0), (3, 4.2, 3.9)), box_pts((-4.4, -1.6, 3.9), (2.4, 4, 7.2)), box_pts((2.6, -2, 0), (6.2, 3.6, 3.1))]),
    dict(name="SM_Canyon_Town_YardWall_6m", build=yard_wall, lods=False, ucx=[box_pts((-3.1, -0.28, 0), (3.1, 0.28, 1.3))]),
    dict(name="SM_Canyon_Town_Oven", build=oven_piece, lods=False, ucx=[]),
]


def preview(folder):
    import bpy
    L.clear()
    cols = {ST: (0.52, 0.36, 0.24), WD: (0.24, 0.19, 0.14), PT: (0.05, 0.25, 0.25), PR: (0.4, 0.06, 0.04), PC: (0.6, 0.55, 0.45), RU: (0.2, 0.09, 0.05), CO: (0.35, 0.33, 0.3), GV: (0.35, 0.36, 0.38), SG: (0.02, 0.025, 0.03)}
    for i, f in enumerate((house_a, house_b, house_c, store)):
        for j, rot in enumerate((0.5, math.pi + 0.45)):
            o = f(0).to_object("p%d%d" % (i, j))
            o.location = (i * 17, j * 19, 0)
            o.rotation_euler = (0, 0, rot)
            print(f.__name__, L.tri_count(o))
    for m in bpy.data.materials:
        m.use_nodes = True
        b = next(n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
        c = cols.get(m.name, (0.5, 0.5, 0.5))
        b.inputs["Base Color"].default_value = c + (1,)
        b.inputs["Roughness"].default_value = 0.9
    bpy.ops.mesh.primitive_plane_add(size=300)
    sc = bpy.context.scene
    sun = bpy.data.objects.new("s", bpy.data.lights.new("s", 'SUN'))
    sun.data.energy = 5
    sun.data.color = (1, 0.75, 0.5)
    sun.rotation_euler = (math.radians(68), 0, math.radians(-35))
    sc.collection.objects.link(sun)
    sc.world = sc.world or bpy.data.worlds.new("w")
    sc.world.use_nodes = True
    bg = next(n for n in sc.world.node_tree.nodes if n.type == "BACKGROUND")
    bg.inputs[0].default_value = (0.35, 0.45, 0.7, 1)
    bg.inputs[1].default_value = 0.6
    cam = bpy.data.objects.new("c", bpy.data.cameras.new("c"))
    sc.collection.objects.link(cam)
    sc.camera = cam
    cam.data.lens = 38
    sc.render.resolution_x, sc.render.resolution_y = 1900, 800
    sc.render.engine = 'CYCLES'
    sc.cycles.samples = 24
    sc.cycles.device = 'CPU'
    sc.cycles.use_denoising = False
    for k, (loc, tgt) in enumerate((((25, -42, 7), (25, 0, 2.5)), ((25, -19, 11), (25, 19, 2.0)))):
        cam.location = loc
        cam.rotation_euler = (Vector(tgt) - Vector(loc)).to_track_quat('-Z', 'Y').to_euler()
        sc.render.filepath = os.path.join(folder, "adobe_%d.png" % k)
        bpy.ops.render.render(write_still=True)


L.C.reset_scene()
argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
if "--preview" in argv:
    preview(argv[argv.index("--preview") + 1])
else:
    for sp in SPECS:
        L.build_asset(sp)
    for n in os.listdir(L.MESHES):
        if "LODGroup" in n or n.startswith("."):
            os.remove(os.path.join(L.MESHES, n))
