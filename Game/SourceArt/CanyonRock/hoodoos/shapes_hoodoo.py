"""Modified copy of assets-src/environment/canyon/formations/src/shapes_hoodoo.py: the caps are thick blocks a little wider than
their column (they were thin discs on a stick), every 4 m bed breaks on its own set of vertical joints, ledges and runnels cut deeper.

Hoodoos / spires / balanced rocks as implicit fields (numpy). Every piece: pivot base centre, buried base cut flat at
z = 0, caprock undersides and ledges on Solar Canyon band boundaries (z = 3, 4, 7, 8, 11, 12, 15, 16, 23, 24 m...).

Each spec: name, bbox (lo, hi) in m, grid step (hx, hy, hz), field(P) -> d (negative inside), budget (LOD0 tris),
ucx: list of (lo, hi) clip boxes (None = open side) for the convex collision hulls.
"""
import numpy as np
import sdf as S


def _radial(P, prof, seed, ztop, lean=(0.0, 0.0), ell=(1.0, 1.0), twist_deg=0.0, lumpy=0.26, flute=0.42,
            band_s=0.6, dome=0.12, rim_k=0.18, centre=(0.0, 0.0), zbase=0.0, cap_z=None, cap_lumpy=0.10,
            tilt=(0.0, 0.0), warp=0.75, cap_sides=7, joints=0.75):
    """Column with radius profile prof [(z, r), ...] (z ascending; repeat a z for a hard step), elliptic + twisting
    cross-section, lumps, vertical runnels (stronger in soft beds), strata ledges and a flat, chipped caprock
    (cap_z = caprock underside) with a slightly tilted top at ztop."""
    n = S.Perlin(seed)
    x, y, z = P[:, 0], P[:, 1], P[:, 2]
    if warp:
        x = x + warp * n.fbm(P[:, 0] / 3.5, P[:, 1] / 3.5, P[:, 2] / 2.6 + 11.0, 2)
        y = y + warp * n.fbm(P[:, 0] / 3.5 + 7.0, P[:, 1] / 3.5, P[:, 2] / 2.6, 2)
    H = max(ztop - zbase, 1.0)
    zz = np.clip((z - zbase) / H, 0, 1)
    cx = centre[0] + lean[0] * zz ** 1.6
    cy = centre[1] + lean[1] * zz ** 1.6
    qx, qy = x - cx, y - cy
    a = np.radians(twist_deg) * zz
    ca, sa = np.cos(a), np.sin(a)
    rx = (ca * qx + sa * qy) / ell[0]
    ry = (-sa * qx + ca * qy) / ell[1]
    r = np.sqrt(rx * rx + ry * ry)
    zs, rs = zip(*prof)
    R0 = np.interp(z, zs, rs)
    th_x, th_y = rx / np.maximum(r, 1e-4), ry / np.maximum(r, 1e-4)
    R = R0 * (1.0 + lumpy * n.fbm(th_x * 0.9, th_y * 0.9, z / 5.0, 4)
              + 0.45 * lumpy * n(th_x * 2.4, th_y * 2.4, z / 1.8))
    if joints:
        # Each bed is a block bounded by its own joints: a different broken polygon every 4 m, softened at the bed plane.
        th = np.arctan2(ry, rx)
        bed = np.floor(z / 4.0 + 0.12 * n(th_x * 1.5, th_y * 1.5, 3.3))
        f = np.ones(th.shape, np.float32)
        for b in np.unique(bed):
            rng = np.random.RandomState(int(seed * 131 + (b + 5) * 17))
            k = rng.randint(5, 8)
            ang = np.sort(np.arange(k) * 2 * np.pi / k + rng.uniform(-0.35, 0.35, k)) + rng.uniform(0, 6.28)
            apo = rng.uniform(0.74, 1.0, k)
            poly = np.full(th.shape, 9.0, np.float32)
            for ai, hi in zip(ang, apo):
                c = np.cos(th - ai)
                poly = np.minimum(poly, np.where(c > 0.05, hi / np.maximum(c, 0.05), 9.0))
            f = np.where(bed == b, np.minimum(poly, 1.22), f)
        R = R * (1.0 - joints * (1.0 - f))
        # open cracks down the faces, through several beds
        crack = np.abs(n(th_x * 2.6 + 3.0, th_y * 2.6, z / 14.0))
        R = R - 0.55 * ((0.10 - crack).clip(0, None) / 0.10) * np.clip(R0 / 2.0, 0.3, 1.0)
    if cap_z is not None:
        # broken-slab caprock: polygonal outline (random facets) + chipped edges
        rng = np.random.RandomState(seed + 5)
        th = np.arctan2(ry, rx)
        k = cap_sides
        ang = np.sort(rng.uniform(0, 2 * np.pi, k))
        apo = rng.uniform(0.84, 1.0, k)
        poly = np.full(th.shape, 9.0, np.float32)
        for ai, hi in zip(ang, apo):
            c = np.cos(th - ai)
            poly = np.minimum(poly, np.where(c > 0.05, hi / np.maximum(c, 0.05), 9.0))
        poly = np.minimum(poly, 1.35)
        capw = np.clip((z - cap_z + 0.05) / 0.1, 0, 1)
        chip = n.ridged(th_x * 2.2 + 5.0, th_y * 2.2, z / 1.4, 3) - 0.55
        R = R * (1.0 - capw * (1.0 - poly * 0.97)) * (1.0 - capw * cap_lumpy * chip)
    R = R - band_s * S.band_inset(z) * np.clip(R0 / 2.0, 0.35, 1.0)
    soft = 1.0 - S.band_hardness(z)
    circ = np.clip(R0, 0.4, 6.0)
    run = np.abs(n(th_x * circ / 0.95, th_y * circ / 0.95, z / 4.5))
    groove = ((0.32 - run).clip(0, None) / 0.32) ** 1.3
    R = R - flute * (0.4 + 0.9 * soft) * groove * np.clip(R0 / 1.4, 0.3, 1.0)
    d = (r - R) * min(ell)
    rt = np.interp(ztop - 0.01, zs, rs)
    zt = ztop - dome * (r / max(rt, 0.3)) ** 2 + 0.1 * n(x / 1.1, y / 1.1, 7.7) + tilt[0] * qx + tilt[1] * qy
    return S.smax(d, z - zt, rim_k)


def _debris(P, centre, radius, count, seed, size=(0.5, 1.2)):
    """A few loose blocks on the talus around the base (unioned into the piece, resting on the ground)."""
    rng = np.random.RandomState(seed)
    d = np.full(len(P), 1e3, np.float32)
    for i in range(count):
        a = rng.uniform(0, 2 * np.pi)
        rr = radius * rng.uniform(0.85, 1.25)
        s = rng.uniform(*size)
        c = (centre[0] + rr * np.cos(a), centre[1] + rr * np.sin(a), s * 0.35)
        b = _poly_block(P, c, (s * rng.uniform(0.9, 1.4), s * rng.uniform(0.7, 1.0), s * rng.uniform(0.55, 0.8)),
                        seed * 7 + i, planes=9, k=0.12)
        d = np.minimum(d, b)
    return d


def _talus(P, c, rx, ry, h, seed, k=1.5):
    n = S.Perlin(seed + 99)
    x, y, z = P[:, 0] - c[0], P[:, 1] - c[1], P[:, 2]
    rr = np.sqrt((x / rx) ** 2 + (y / ry) ** 2)
    f = np.clip(1.0 - rr, 0, 1) ** 1.3
    top = h * f + 0.35 * f * n.fbm(x / 2.0, y / 2.0, 0.0, 3) - 0.35 * (1.0 - f) - 0.05
    return (z - top) * 0.7


def _block(P, c, r, rot_deg, seed, p=3.2, lump=0.12):
    """Rounded super-ellipsoid boulder."""
    n = S.Perlin(seed)
    q = P - np.asarray(c)
    a, b = np.radians(rot_deg[0]), np.radians(rot_deg[1])
    x = np.cos(a) * q[:, 0] + np.sin(a) * q[:, 1]
    y = -np.sin(a) * q[:, 0] + np.cos(a) * q[:, 1]
    zz = q[:, 2]
    x, zz = np.cos(b) * x + np.sin(b) * zz, -np.sin(b) * x + np.cos(b) * zz
    k = (np.abs(x / r[0]) ** p + np.abs(y / r[1]) ** p + np.abs(zz / r[2]) ** p) ** (1.0 / p)
    d = (k - 1.0) * min(r)
    return d - lump * min(r) * n.fbm(q[:, 0] / 1.6, q[:, 1] / 1.6, q[:, 2] / 1.6, 3)


def _poly_block(P, c, r, seed, planes=11, k=0.35, lump=0.08):
    """Angular boulder: smooth intersection of random half-spaces around an ellipsoid (broken block look)."""
    rng = np.random.RandomState(seed)
    q = P - np.asarray(c)
    r = np.asarray(r, float)
    d = None
    nrm = rng.normal(size=(max(planes, 8), 3))
    base = np.array([[0, 0, 1], [0, 0, -1], [1, 0, 0], [-1, 0, 0], [0, 1, 0], [0, -1, 0]], float)
    nrm[:6] = base + np.r_[0.22 * rng.normal(size=(2, 3)), 0.3 * rng.normal(size=(4, 3))]  # bounded: 6 jittered faces
    nrm[2:6, 2] *= 0.3
    nrm /= np.linalg.norm(nrm, axis=1, keepdims=True)
    for i, nv in enumerate(nrm):
        u = rng.uniform(0.82, 1.0)
        h = np.sqrt(((nv * r) ** 2).sum()) * (1.0 if i < 2 else u)
        di = q @ nv - h
        d = di if d is None else S.smax(d, di, k)
    n = S.Perlin(seed + 3)
    return d - lump * min(r) * n.fbm(q[:, 0] / 1.3, q[:, 1] / 1.3, q[:, 2] / 1.3, 3)


def _ground_cut(d, P):
    return np.maximum(d, -P[:, 2])


# ------------------------------------------------------------------ the six pieces
def f_goblin(P):
    """6 m squat hoodoo: rust column, thin dark-rust collar, broad chipped cream caprock (underside z = 4)."""
    prof = [(-1, 2.7), (0.0, 2.55), (1.0, 2.0), (2.2, 1.55), (3.0, 1.3), (3.99, 1.4), (4.0, 2.45), (4.8, 2.45),
            (5.6, 2.3), (6.4, 2.0)]
    d = _radial(P, prof, 3, ztop=5.75, lean=(0.35, -0.2), ell=(1.18, 0.88), twist_deg=15, band_s=0.45, cap_z=4.0,
                tilt=(0.05, -0.03))
    d = S.smin(d, _talus(P, (0.1, 0.0), 4.0, 3.4, 0.9, 3), 0.8)
    d = np.minimum(d, _debris(P, (0.1, 0.0), 3.3, 4, 3, (0.35, 0.8)))
    return _ground_cut(d, P)


def f_sentinel(P):
    """13 m classic capped hoodoo: purple-shale neck pinched under a 1.6 m cream caprock (underside z = 11)."""
    prof = [(-1, 3.6), (0.0, 3.4), (1.5, 2.8), (3.0, 2.25), (4.0, 2.2), (6.0, 2.0), (7.5, 2.15), (8.0, 1.95),
            (9.3, 1.65), (10.2, 1.7), (10.6, 2.3), (11.8, 2.45), (12.9, 2.3), (14.0, 1.9)]
    d = _radial(P, prof, 11, ztop=13.5, lean=(-0.5, 0.35), ell=(1.14, 0.9), twist_deg=-25, band_s=0.6, cap_z=10.6,
                tilt=(-0.04, 0.05))
    d = S.smin(d, _talus(P, (0.0, 0.2), 5.6, 4.8, 1.4, 11), 1.2)
    d = np.minimum(d, _debris(P, (0.0, 0.2), 4.6, 5, 11, (0.5, 1.1)))
    return _ground_cut(d, P)


def f_perch(P):
    """16 m balanced rock: tapering pedestal with a 1 m neck, 7 x 5.5 m block resting off-centre on top."""
    prof = [(-1, 4.0), (0.0, 3.8), (2.0, 3.1), (3.0, 2.6), (4.0, 2.5), (7.0, 2.1), (8.0, 1.7), (9.5, 1.15),
            (10.6, 0.95), (11.2, 1.05), (11.6, 1.0)]
    d = _radial(P, prof, 21, ztop=11.35, lean=(0.3, 0.2), ell=(1.1, 0.95), twist_deg=10, band_s=0.4, dome=0.0,
                rim_k=0.3)
    b = _poly_block(P, (0.9, -0.4, 13.85), (3.8, 3.0, 2.7), 2105, planes=13, k=0.45, lump=0.07)
    d = S.smin(d, b, 0.35)
    d = S.smin(d, _talus(P, (0.0, 0.0), 6.0, 5.2, 1.3, 21), 1.2)
    d = np.minimum(d, _debris(P, (0.0, 0.0), 5.0, 5, 21, (0.5, 1.2)))
    return _ground_cut(d, P)


def f_needle(P):
    """30 m needle spire: flattened, twisting blade with ledges at 12/24 m, tapering to a point."""
    prof = [(-1, 5.0), (0.0, 4.7), (2.0, 3.8), (3.0, 3.3), (6.0, 3.0), (8.0, 2.7), (11.0, 2.4), (12.0, 2.55),
            (15.0, 2.25), (16.0, 2.2), (19.0, 1.95), (20.0, 1.7), (23.0, 1.55), (24.0, 1.62), (26.0, 1.4),
            (28.0, 1.2), (29.3, 0.95), (30.4, 0.6)]
    d = _radial(P, prof, 31, ztop=29.6, lean=(1.0, -0.6), ell=(1.35, 0.78), twist_deg=40, band_s=0.8, lumpy=0.26,
                flute=0.55, dome=0.3, rim_k=0.25, warp=0.6)
    sh = _radial(P, [(-1, 2.6), (0, 2.5), (4, 1.9), (8, 1.6), (11, 1.2), (12, 1.3), (14, 1.0), (16.5, 0.6)], 32,
                 ztop=15.8, centre=(2.6, 1.4), lean=(0.9, 0.5), ell=(1.2, 0.8), twist_deg=-30, band_s=0.6, dome=0.3,
                 rim_k=0.25, warp=0.4)
    d = S.smin(d, sh, 1.0)
    d = S.smin(d, _talus(P, (0.0, 0.0), 7.2, 5.8, 2.0, 31), 1.6)
    d = np.minimum(d, _debris(P, (0.0, 0.0), 5.8, 6, 31, (0.5, 1.3)))
    return _ground_cut(d, P)


def f_totem(P):
    """24 m two-tier totem: bulging hard beds, pinched soft beds, a caprock shelf at 11 m and the cap at 23 m."""
    prof = [(-1, 3.9), (0.0, 3.7), (2.0, 3.0), (3.0, 2.6), (3.99, 2.7), (4.0, 2.9), (6.5, 2.7), (7.0, 2.5),
            (8.0, 2.1), (9.5, 1.7), (10.6, 1.8), (11.0, 2.35), (11.9, 2.4), (12.4, 2.15), (14.0, 1.95),
            (15.0, 1.8), (15.99, 1.85), (16.0, 2.3), (18.5, 2.2), (19.0, 1.95), (20.0, 1.7), (21.5, 1.35),
            (22.0, 1.4), (22.4, 1.95), (23.9, 2.1), (25.0, 1.95), (25.6, 1.6)]
    d = _radial(P, prof, 41, ztop=25.0, lean=(-0.8, 0.5), ell=(1.1, 0.92), twist_deg=-35, band_s=0.55, cap_z=22.4,
                tilt=(0.05, 0.03))
    d = S.smin(d, _talus(P, (0.0, 0.0), 6.0, 5.4, 1.6, 41), 1.2)
    d = np.minimum(d, _debris(P, (0.0, 0.0), 5.0, 5, 41, (0.5, 1.1)))
    return _ground_cut(d, P)


def f_trio(P):
    """Cluster of three on one talus fan: 17.5 m capped (cap underside 16 m), 12.5 m capped (11 m), 8.6 m spire."""
    a = _radial(P, [(-1, 3.0), (0, 2.85), (2, 2.3), (4, 2.05), (8, 1.75), (11, 1.5), (12, 1.6), (14.6, 1.3),
                    (15.2, 1.35), (15.5, 1.8), (16.9, 1.95), (18.2, 1.7)], 51, ztop=17.9, centre=(-3.6, 1.2),
                lean=(-0.6, 0.4), ell=(1.1, 0.92), twist_deg=20, band_s=0.5, cap_z=15.5, tilt=(0.04, -0.05))
    b = _radial(P, [(-1, 2.6), (0, 2.5), (2, 2.0), (4, 1.85), (7, 1.65), (8, 1.5), (9.9, 1.25), (10.3, 1.7),
                    (11.9, 1.8), (12.8, 1.5)], 52, ztop=12.5, centre=(2.9, 2.2), lean=(0.5, 0.3), ell=(1.0, 0.9),
                twist_deg=-15, band_s=0.5, cap_z=10.3, tilt=(-0.05, 0.04))
    c = _radial(P, [(-1, 2.3), (0, 2.2), (2, 1.75), (4, 1.6), (6, 1.35), (7.5, 1.1), (8.6, 0.8)], 53, ztop=8.0,
                centre=(0.6, -3.0), lean=(0.4, -0.5), ell=(1.15, 0.85), twist_deg=30, band_s=0.5, dome=0.3,
                rim_k=0.25)
    d = S.smin(S.smin(a, b, 0.9), c, 0.9)
    d = S.smin(d, _talus(P, (-0.2, 0.2), 8.6, 7.0, 2.2, 51), 1.4)
    d = np.minimum(d, _debris(P, (-0.2, 0.2), 7.4, 6, 51, (0.5, 1.2)))
    return _ground_cut(d, P)


def _bands(lo_z, hi_z, edges):
    zs = [lo_z] + list(edges) + [hi_z]
    return list(zip(zs[:-1], zs[1:]))


def _zregions(edges, top, xy=None):
    lo_xy, hi_xy = (xy or ((None, None), (None, None)))
    return [((lo_xy[0], lo_xy[1], z0), (hi_xy[0], hi_xy[1], z1)) for z0, z1 in _bands(0.0, top + 2, edges)]


HOODOOS = {
    "SM_Canyon_Hoodoo_Goblin": dict(field=f_goblin, lo=(-5, -4.5, -0.5), hi=(5, 4.5, 7.2), h=(0.09, 0.09, 0.0833),
                                    budget=4400, ucx=_zregions([1.6, 4.0], 6.5)),
    "SM_Canyon_Hoodoo_Sentinel": dict(field=f_sentinel, lo=(-7, -6, -0.5), hi=(7, 6.5, 13.8), h=(0.12, 0.12, 0.125),
                                      budget=4400, ucx=_zregions([1.6, 5.0, 8.5, 11.0], 13)),
    "SM_Canyon_Hoodoo_Perch": dict(field=f_perch, lo=(-7, -6.5, -0.5), hi=(7, 6.5, 17.5), h=(0.12, 0.12, 0.125),
                                   budget=4400, ucx=_zregions([1.6, 5.0, 8.5, 11.2], 17)),
    "SM_Canyon_Hoodoo_Needle": dict(field=f_needle, lo=(-8.5, -7, -0.5), hi=(8.5, 7, 31.5), h=(0.15, 0.15, 0.125),
                                    budget=4400, ucx=_zregions([2.2, 8.0, 14.0, 20.0, 25.0], 30.5)),
    "SM_Canyon_Hoodoo_Totem": dict(field=f_totem, lo=(-7, -6.5, -0.5), hi=(7, 6.5, 25.6), h=(0.13, 0.13, 0.125),
                                   budget=4400, ucx=_zregions([1.8, 6.0, 11.0, 16.0, 23.0], 25)),
    "SM_Canyon_Hoodoo_Trio": dict(field=f_trio, lo=(-10, -9, -0.5), hi=(9.5, 8.5, 18.6), h=(0.14, 0.14, 0.125),
                                  budget=4400, ucx=None),
}


def trio_ucx():
    """Per-column bands for the cluster (columns at (-3.6,1.2), (2.9,2.2), (0.6,-3.0)) + talus base."""
    regs = [((None, None, 0.0), (None, None, 2.0))]
    for (cx, cy), top, edges in (((-3.6, 1.2), 18.0, [2.0, 8.0, 16.0]), ((2.9, 2.2), 13.0, [2.0, 7.0, 11.0]),
                                 ((0.6, -3.0), 9.0, [2.0, 6.0])):
        bands = _bands(2.0, top, edges[1:])
        for z0, z1 in bands:
            regs.append(((cx - 3.2, cy - 3.0, z0), (cx + 3.2, cy + 3.0, z1)))
    return regs
