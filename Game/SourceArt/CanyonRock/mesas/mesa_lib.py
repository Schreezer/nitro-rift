"""Procedural sandstone mesa / butte generator (NITRO RIFT, Solar Canyon kit).

A mesa is a set of COLUMNS (closed shells) + a TALUS apron per column + FALLEN BLOCKS (convex shells).

Column = stack of rings over a faceted footprint polygon C (flat fracture facets with crisp vertical corners).
  vertex(s, ring) = c + S(z) * (C(s) - c) - n(s) * d(s, z)
  s   arc length along C (samples include every facet corner, joint and channel centre, so they stay crisp)
  S   piecewise-linear batter / taper / step scale about the column centre (knots may repeat a z for a step)
  d   recess in metres (+ = into the rock): strata ledge profile per 12 m period (ledges, treads and soffits ON the
      contract band boundaries 3/4/7/8/11/12 m), x per-period amplitude x lateral hardness, + undercut above the
      talus, + caprock overhang, + vertical joints (V clefts), erosion channels (U gullies that notch the caprock),
      alcoves (shelter recesses on band-boundary ring pairs), collapse scar, + fracture panels (tilted planes per
      joint-bounded panel x 4 m band; panels change across 0.35 m joint pairs at the jointed facet corners),
      + vertically stretched noise (fluting) and small grain noise.
Talus = concave-up apron from the cliff foot (rings along the convex footprint normals so rays never cross), cones
  under channels / joints, lumps; ends at the column base z (z = 0 for ground columns).
Blocks = convex hulls of chipped, jittered cuboids sitting on the talus (part of the mesh); big ones get a UCX.

All lengths in metres, Blender Z up. Strata are world-Z (material), so every ledge z is a band boundary.
"""
import math
import random
import numpy as np
from mathutils import Vector, noise

PERIOD = 12.0
# (z inside the 12 m period, recess d in m, side) ; side 'lo' = belongs to the band below z, 'hi' = band above.
# Equal-z lo/hi pairs are horizontal treads (d grows) - sand collects there in the UE material.
PROF_FULL = [
    (0.0, 0.0, 'lo'),     # lip of the 11-12 m cream cap ledge (previous period)
    (0.0, 1.0, 'hi'),     # tread on the cap ledge
    (2.4, 0.75, 'hi'),    # 0-3 rust: moderately soft, leaning slope
    (3.0, 0.25, 'hi'),    # flare into the dark-rust ledge
    (4.0, 0.0, 'lo'),     # 3-4 dark rust: hard ledge lip
    (4.0, 0.3, 'hi'),     # small tread
    (7.0, 0.55, 'lo'),    # 4-7 cream: massive cliff, leans back a little
    (7.15, 0.05, 'hi'),   # 7-8 ochre: hard band, short soffit below it
    (8.0, 0.0, 'lo'),     # ochre lip
    (8.0, 0.5, 'hi'),     # tread
    (8.5, 1.6, 'hi'),     # 8-11 purple-grey: soft, deeply recessed
    (10.7, 1.9, 'hi'),
    (11.0, 0.1, 'hi'),    # 11-12 cream cap: overhang soffit over the purple recess
]
PROF_LITE = [
    (0.0, 0.0, 'lo'),
    (0.0, 0.8, 'hi'),
    (4.0, 0.1, 'lo'),
    (7.0, 0.45, 'hi'),
    (7.3, 0.0, 'hi'),
    (8.6, 1.4, 'hi'),
    (10.8, 1.6, 'hi'),
    (11.0, 0.05, 'hi'),
]
# massive cliff sandstone: near-vertical, only a faint step per band and a small cap overhang
PROF_CLIFF = [
    (0.0, 0.0, 'lo'),
    (0.0, 0.3, 'hi'),
    (4.0, 0.2, 'lo'),
    (8.0, 0.45, 'lo'),
    (8.0, 0.6, 'hi'),
    (11.2, 0.8, 'hi'),
    (11.5, 0.15, 'hi'),
]
# soft slope formation: small ledges; the cumulative inset (zone rate) makes it lean back in the soft bands
PROF_SLOPE = [
    (0.0, 0.0, 'lo'),
    (0.0, 0.6, 'hi'),
    (3.0, 0.4, 'hi'),
    (4.0, 0.0, 'lo'),
    (4.0, 0.4, 'hi'),
    (7.0, 0.3, 'lo'),
    (8.0, 0.0, 'lo'),
    (8.0, 0.5, 'hi'),
    (11.0, 0.5, 'hi'),
]
# Round 7: the ledge rings read as a stack of discs from the road. Bed steps are a third of the first version and the
# relief goes into vertical flutes, joints and tall panels instead (see flute()).
LEDGE = {"ledgy": 0.42, "lite": 0.36, "cliff": 0.45, "slope": 0.5}
PROF_FULL, PROF_LITE, PROF_CLIFF, PROF_SLOPE = [
    [(z, d * LEDGE[k], sd) for z, d, sd in P] for k, P in
    (("ledgy", PROF_FULL), ("lite", PROF_LITE), ("cliff", PROF_CLIFF), ("slope", PROF_SLOPE))]
PROFILES = {"ledgy": PROF_FULL, "lite": PROF_LITE, "cliff": PROF_CLIFF, "slope": PROF_SLOPE}
# per-4 m-band cumulative retreat (m): mean, along-wall variation amplitude (spurs / bays that persist upward)
RETREAT = {"ledgy": (0.32, 0.9), "lite": (0.32, 0.9), "cliff": (0.1, 0.6), "slope": (0.7, 1.0)}
BLOCK_BAND = {"ledgy": 4.0, "lite": 4.0, "cliff": 12.0, "slope": 4.0, "cap": 4.0, "base": 4.0}


def soft_w(zm):
    return 1.5 if (zm < 3.0 or 4.0 <= zm < 7.0 or 8.0 <= zm < 11.0) else 0.15


def soft_integral(z):
    k = math.floor(z / 12.0)
    zm = z - 12 * k
    acc = 13.95 * k
    for a, b in ((0, 3), (3, 4), (4, 7), (7, 8), (8, 11), (11, 12)):
        if zm > a:
            acc += (min(zm, b) - a) * soft_w(a + 1e-3)
    return acc


# caprock: top 4 m band overhangs the band below (dz relative to the top, d, side)
CAP = [
    (-4.0, 1.2, 'lo'),    # recess under the caprock
    (-4.0, -0.35, 'hi'),  # caprock soffit (horizontal, faces down)
    (-3.6, -0.5, 'hi'),
    (-0.7, -0.35, 'hi'),
    (0.0, 0.25, 'hi'),    # rounded lip
]
BURY = 3.0


def wrap(ds, L):
    return (ds + 0.5 * L) % L - 0.5 * L


def smoothstep(a, b, x):
    t = min(max((x - a) / (b - a), 0.0), 1.0) if b != a else (1.0 if x >= a else 0.0)
    return t * t * (3 - 2 * t)


def n3(x, y, z, f, off=0.0):
    return noise.noise(Vector((x * f + off, y * f - off * 0.7, z * f + off * 1.3)))


# ----------------------------------------------------------------------------- footprint
def base_curve(shape, rng, n=720):
    """Dense closed CCW polyline (n, 2) about (0, 0) in column-local coordinates."""
    k = shape.get("kind", "ellipse")
    th = np.linspace(0, 2 * math.pi, n, endpoint=False)
    if k == "ellipse":
        a, b, e = shape["a"], shape["b"], shape.get("n", 2.0)
        c, s = np.cos(th), np.sin(th)
        r = (np.abs(c / a) ** e + np.abs(s / b) ** e) ** (-1.0 / e)
        lob = np.ones(n)
        for (fq, amp, ph) in shape.get("lobes", []):
            lob += amp * np.sin(fq * th + ph)
        r = r * lob
        fb = shape.get("fbm", 0.0)
        if fb:
            # periodic fractal outline: promontories and embayments (sum of random harmonics, 1/f amplitude)
            acc = np.zeros(n)
            for fq in range(3, 24):
                acc += rng.gauss(0, 1) / fq ** 1.15 * np.sin(fq * th + rng.uniform(0, 6.283))
            acc /= np.abs(acc).max() + 1e-9
            r = r * (1 + fb * acc)
        pts = np.stack([r * c, r * s], 1)
    else:
        P = np.array(shape["pts"], float)
        segs = []
        for i in range(len(P)):
            a, b = P[i], P[(i + 1) % len(P)]
            m = max(2, int(np.linalg.norm(b - a) / 0.5))
            for t in np.linspace(0, 1, m, endpoint=False):
                segs.append(a + (b - a) * t)
        pts = np.array(segs)
        # resample uniformly to n by arc length
        pts = resample(pts, n)
        fb = shape.get("fbm", 0.0)
        if fb:
            ctr = pts.mean(0)
            acc = np.zeros(n)
            for fq in range(3, 24):
                acc += rng.gauss(0, 1) / fq ** 1.15 * np.sin(fq * th + rng.uniform(0, 6.283))
            acc /= np.abs(acc).max() + 1e-9
            pts = ctr + (pts - ctr) * (1 + fb * acc)[:, None]
    rot = math.radians(shape.get("rot", 0.0))
    R = np.array([[math.cos(rot), -math.sin(rot)], [math.sin(rot), math.cos(rot)]])
    pts = pts @ R.T
    # CCW check
    area = 0.5 * np.sum(pts[:, 0] * np.roll(pts[:, 1], -1) - np.roll(pts[:, 0], -1) * pts[:, 1])
    if area < 0:
        pts = pts[::-1].copy()
    return pts


def arclen(pts):
    d = np.linalg.norm(np.roll(pts, -1, 0) - pts, axis=1)
    return np.concatenate([[0.0], np.cumsum(d)]), d


def resample(pts, n):
    cum, d = arclen(pts)
    L = cum[-1]
    ss = np.linspace(0, L, n, endpoint=False)
    closed = np.vstack([pts, pts[:1]])
    x = np.interp(ss, cum, closed[:, 0])
    y = np.interp(ss, cum, closed[:, 1])
    return np.stack([x, y], 1)


def facet_polygon(dense, rng, flen=(6.0, 16.0), jitter=1.2):
    """Corners every flen metres along the dense curve, pushed in/out a little: flat fracture facets."""
    cum, _ = arclen(dense)
    L = cum[-1]
    closed = np.vstack([dense, dense[:1]])
    s, corners = rng.uniform(0, flen[0]), []
    s0 = s
    while s < s0 + L - flen[0] * 0.6:
        x = np.interp(s % L, cum, closed[:, 0])
        y = np.interp(s % L, cum, closed[:, 1])
        corners.append([x, y])
        s += rng.uniform(*flen)
    C = np.array(corners)
    # jitter along the local normal
    nrm = poly_normals(C)
    C = C + nrm * np.array([rng.uniform(-jitter, jitter) for _ in range(len(C))])[:, None]
    return C


def poly_normals(C):
    """Vertex normals (bisector of adjacent edge normals) of a CCW polygon."""
    e = np.roll(C, -1, 0) - C
    en = np.stack([e[:, 1], -e[:, 0]], 1)
    en /= np.linalg.norm(en, axis=1)[:, None] + 1e-12
    vn = en + np.roll(en, 1, 0)
    return vn / (np.linalg.norm(vn, axis=1)[:, None] + 1e-12)


class Footprint:
    """Faceted polygon C with arc-length sampling + per-sample point, normal, facet index."""

    def __init__(self, C):
        self.C = C
        self.cum, self.elen = arclen(C)
        self.L = self.cum[-1]
        e = np.roll(C, -1, 0) - C
        en = np.stack([e[:, 1], -e[:, 0]], 1)
        self.en = en / (np.linalg.norm(en, axis=1)[:, None] + 1e-12)

    def corner_s(self):
        return self.cum[:-1].copy()

    def at(self, s):
        s = s % self.L
        i = int(np.searchsorted(self.cum, s, side='right') - 1)
        i = min(max(i, 0), len(self.C) - 1)
        t = (s - self.cum[i]) / max(self.elen[i], 1e-9)
        p = self.C[i] + (self.C[(i + 1) % len(self.C)] - self.C[i]) * t
        return p, i

    def normal(self, s, win):
        """Edge normals averaged over [s - win, s + win] (overlap weighted): flat facets keep one normal."""
        acc = np.zeros(2)
        a, b = s - win, s + win
        for k in range(-2, 3):
            off = k * self.L
            lo = np.maximum(self.cum[:-1] + off, a)
            hi = np.minimum(self.cum[1:] + off, b)
            w = np.clip(hi - lo, 0, None)
            if w.any():
                acc += (self.en * w[:, None]).sum(0)
        return acc / (np.linalg.norm(acc) + 1e-12)


# ----------------------------------------------------------------------------- column
class Column:
    def __init__(self, spec, rng, seed):
        self.sp = spec
        self.rng = rng
        self.seed = seed
        self.cx, self.cy = spec.get("center", (0.0, 0.0))
        self.z0 = spec.get("z0", 0.0)
        self.top = spec["top"]
        dense = base_curve(spec["shape"], rng)
        C = facet_polygon(dense, rng, spec.get("facet", (6.0, 16.0)), spec.get("facet_jitter", 1.2))
        self.fp = Footprint(C)
        # JOINTED corners (a fraction joint_p of the facet corners): panels (fracture planes, ledge strength sets)
        # change only there, across a crisp joint pair. Facets between plain corners share one panel.
        nc = len(C)
        jr = random.Random(seed * 17 + 3)
        jointed = np.array([jr.random() < spec.get("joint_p", 0.55) for _ in range(nc)])
        if not jointed.any():
            jointed[0] = True
        self.jointed = jointed
        cnt = np.cumsum(jointed)
        pid = np.where(cnt > 0, cnt, cnt[-1])          # facets before the first jointed corner close the last panel
        self.pid = pid % (cnt[-1] + 1)
        cum = self.fp.cum
        L = self.fp.L
        jcs = cum[:-1][jointed]
        self.pstart = np.zeros(nc)
        self.plen = np.zeros(nc)
        for f in range(nc):
            s0 = cum[f]
            prev = jcs[jcs <= s0 + 1e-9]
            st = prev.max() if len(prev) else jcs.max() - L
            nxt = jcs[jcs > s0 + 1e-9]
            en = nxt.min() if len(nxt) else jcs.min() + L
            self.pstart[f], self.plen[f] = st, en - st
        self.knots = spec.get("scale", [(self.z0, 1.0), (self.top, 1.0)])
        self.make_features()

    # -------- scale profile with steps (repeated z = step: first value below, last above)
    def S(self, z, side='hi'):
        K = self.knots
        if z <= K[0][0]:
            return K[0][1]
        if z >= K[-1][0]:
            return K[-1][1]
        eq = [v for (zz, v) in K if abs(zz - z) < 1e-6]
        if eq:
            return eq[0] if side == 'lo' else eq[-1]
        for (za, va), (zb, vb) in zip(K, K[1:]):
            if za <= z <= zb and zb > za:
                return va + (vb - va) * (z - za) / (zb - za)
        return K[-1][1]

    def inset(self, z):
        """Slope formations flare OUTWARD below their top (m, negative = outward), weighted to the soft bands, so
        the cliff above keeps its designed footprint and the base becomes a stepped rock slope."""
        tot = 0.0
        for (za, zb, typ, a0, a1, rate) in self.zones:
            if rate > 0 and z < zb:
                tot -= rate * (soft_integral(zb) - soft_integral(min(max(z, za), zb)))
        return tot

    # -------- features
    def make_features(self):
        sp, rng, L = self.sp, self.rng, self.fp.L
        H = self.top - self.z0
        tal = sp.get("talus")
        self.talus_h = tal["h"] if tal else 0.0
        zbase = self.z0 + self.talus_h
        self.joints = []
        for _ in range(sp.get("joints", 8)):
            z_a = self.z0 if rng.random() < 0.6 else rng.uniform(zbase, self.top - 8)
            z_b = self.top + 1 if rng.random() < 0.55 else rng.uniform(z_a + 12, self.top + 1)
            self.joints.append(dict(s=rng.uniform(0, L), w=rng.uniform(1.6, 3.6), d=rng.uniform(1.8, 4.5) * sp.get("joint_scale", 1.0),
                                    za=z_a, zb=z_b))
        self.channels = []
        for _ in range(sp.get("channels", 3)):
            self.channels.append(dict(s=rng.uniform(0, L), w=rng.uniform(4.5, 8.0) * sp.get("channel_w", 1.0),
                                      d=rng.uniform(3.0, 7.0) * sp.get("channel_scale", 1.0),
                                      zend=zbase + rng.uniform(-2, 10)))
        # bays: wide amphitheatre scallops (break the plan outline + notch the caprock in silhouette)
        for _ in range(sp.get("bays", 0)):
            bw = sp.get("bay_w", (12.0, 22.0))
            bd = sp.get("bay_d", (6.0, 12.0))
            self.channels.append(dict(s=rng.uniform(0, L), w=rng.uniform(*bw), d=rng.uniform(*bd),
                                      zend=zbase + rng.uniform(-4, 6), bay=True))
        self.alcoves = []
        for _ in range(sp.get("alcoves", 2)):
            # floor on a 12 m period base (rust) or 4 m (cream), roof just under the ochre lip at +8 / +7
            k = rng.randint(int((zbase + 4) // 12), max(int((zbase + 4) // 12), int((self.top - 14) // 12)))
            if rng.random() < 0.5:
                zf, zr = 12 * k + 4.0, 12 * k + 7.0      # cream band alcove under the ochre lip
            else:
                zf, zr = 12 * k + 0.0, 12 * k + 7.0
            if zf < zbase:
                continue
            self.alcoves.append(dict(s=rng.uniform(0, L), w=rng.uniform(5, 11), zf_raw=zf, zr_raw=zr,
                                     d=rng.uniform(2.5, 5.5), lean=random.Random(self.seed * 7 + len(self.alcoves)).uniform(-0.35, 0.35)))
        self.scar = sp.get("scar")
        if self.scar:
            self.scar = dict(self.scar)
            self.scar["s"] = self.scar["frac"] * L
        # formations (zones) per 12 m period: profile type + amplitude + slope rate
        self.zones = sp.get("zones", [(self.z0, self.top, "ledgy", 0.6, 1.6, 0.0)])
        self.A, self.ztype = {}, {}
        for k in range(int(self.z0 // 12) - 1, int(self.top // 12) + 2):
            zm = 12 * k + 6.0
            zn = next((zz for zz in self.zones if zz[0] <= zm < zz[1]),
                      self.zones[0] if zm < self.zones[0][0] else self.zones[-1])
            a = rng.uniform(zn[3], zn[4])
            if zn[2] == "ledgy" and rng.random() < sp.get("major_p", 0.25):
                a *= 1.6
            self.A[k] = a
            self.ztype[k] = zn[2]
        for k, v in sp.get("amp_override", {}).items():
            self.A[k] = v
        self.lite = sp.get("lite", lambda k, z: False)
        self.ret_lambda = sp.get("ret_lambda", 30.0)
        self.ret_scale = sp.get("retreat", 1.0)

    # -------- ring list
    def rings(self, zlow):
        z0, zt = self.z0, self.top
        R = [dict(z=z0 - self.sp.get("sink", 0.0), d=BURY, side='hi', kind='base', Sz=zlow, zone='base')]
        for k in range(int(z0 // 12) - 1, int(zt // 12) + 1):
            zt_ = self.ztype[k]
            if zt_ == "ledgy" and self.lite(k, 12 * k):
                zt_ = "lite"
            prof = PROFILES[zt_]
            for zl, d, side in prof:
                z = 12 * k + zl
                if z <= zlow + 0.3 or z >= zt - 4 - 1e-6:
                    continue
                # breaks the layer-cake rhythm: every ring gets its own depth factor (lip depth varies band to
                # band), and some 4 m / 8 m ledges are skipped (lip ring pulled back to its tread: only a 0.18 m
                # step stays on the boundary)
                rr = random.Random(int(self.seed * 92821 + k * 4421 + int(round(zl * 100)) * 17 + (side == 'hi')) & 0x7FFFFFFF)
                fac = rr.uniform(*self.sp.get("ring_var", (0.45, 1.6))) if d > 0 else 1.0
                rs = random.Random(int(self.seed * 92821 + k * 4421 + int(round(zl * 100)) * 17 + 5) & 0x7FFFFFFF)
                if zl in (4.0, 8.0) and side == 'lo' and rs.random() < self.sp.get("ledge_skip", 0.35):
                    hi = [dd for (zz, dd, sd) in prof if zz == zl and sd == 'hi']
                    if hi:
                        d, fac = hi[0], 1.0
                R.append(dict(z=z, d=d * fac * self.A[k], side=side, kind='prof', zone=zt_))
        ca = self.sp.get("cap_amp", 1.0)
        for dz, d, side in CAP:
            R.append(dict(z=zt + dz, d=d * ca, side=side, kind='cap', zone='cap'))
        # guarantee step knots have their lo/hi ring pair
        zs = [r["z"] for r in R]
        kz = [k[0] for k in self.knots]
        for zz in set(z for z in kz if kz.count(z) > 1):
            if zlow < zz < zt - 4 and not any(abs(zz - q) < 1e-6 for q in zs):
                raise ValueError(f"scale knot z={zz} has no ring (put steps on 12 m boundaries)")
        R.sort(key=lambda r: (r["z"], 0 if r["side"] == 'lo' else 1))
        return R

    # -------- recess function (everything but the ledge profile)
    def feat_d(self, s, z, x, y, side='hi'):
        L = self.fp.L
        d = 0.0
        sp = self.sp
        zt = self.top
        # undercut above the talus top
        uc = sp.get("undercut")
        if uc:
            za, zb, ud = uc
            if za - 1.5 < z < zb + 0.5:
                d += ud * smoothstep(za - 1.5, za + 0.8, z) * (1 - smoothstep(zb - 0.6, zb + 0.5, z))
        # recess under the caprock
        d += sp.get("cap_under", 1.2) * smoothstep(zt - 11.0, zt - 4.2, z) * (1 - smoothstep(zt - 4.05, zt - 3.95, z))
        soft = 1.0
        zm = z % 12.0
        if 8.2 < zm < 11.0:
            soft = 1.5
        elif zm < 3.0:
            soft = 1.2
        for j in self.joints:
            ds = abs(wrap(s - j["s"], L))
            if ds < j["w"] * 0.5 and j["za"] - 2 < z < j["zb"]:
                f = 1 - ds / (j["w"] * 0.5)
                zf = smoothstep(j["za"] - 2, j["za"] + 3, z) * (1 - smoothstep(j["zb"] - 3, j["zb"], z)) if j["zb"] < zt else smoothstep(j["za"] - 2, j["za"] + 3, z)
                d += j["d"] * f * soft * zf * (0.55 + 0.45 * n3(j["s"], 0.0, z, 1 / 14.0, self.seed + 21))
        for c in self.channels:
            ds = abs(wrap(s - c["s"], L))
            if ds < c["w"]:
                f = math.cos(0.5 * math.pi * ds / c["w"]) ** 2
                zf = smoothstep(c["zend"] - 2, c["zend"] + 14, z)
                d += c["d"] * f * zf * (0.85 + 0.3 * soft)
        for a in self.alcoves:
            # shelter alcove: floor tread and roof soffit ON band-boundary ring pairs (crisp horizontals), back wall
            # deepening toward the roof, sides as two irregular fracture planes (ragged per ring), >= 2 interior rings
            if "zf" not in a:
                continue
            zf, zr = a["zf"], a["zr"]
            inside = (zf + 1e-6 < z < zr - 1e-6) or (abs(z - zf) < 1e-6 and side == 'hi') or \
                     (abs(z - zr) < 1e-6 and side == 'lo')
            if not inside:
                continue
            # one side is the facet-corner joint (crisp vertical joint pair), the other a ragged fracture that
            # runs diagonally across the bands (spalled slab): wider under the roof, narrow at the floor
            v = min(max((z - zf) / (zr - zf), 0.0), 1.0)
            u = wrap(s - a["s_edge"], L) * a["dir"]
            if u < (0.0 if a["dir"] > 0 else 0.1):
                continue
            rag = n3(a["s_edge"], z, 0.0, 1 / 2.3, self.seed + 61)
            W = a["w"] * (0.7 + 1.1 * v ** 0.9) * (1.0 + 0.18 * rag)
            f = 1.0 - smoothstep(W - 0.45 * a["w"], W, u)
            d += a["d"] * f * (0.3 + 0.7 * v ** 1.2)
        if self.scar:
            sc = self.scar
            ds = abs(wrap(s - sc["s"], L))
            if ds < sc["w"]:
                f = math.cos(0.5 * math.pi * ds / sc["w"]) ** 2
                d += sc["d"] * f * smoothstep(sc["z"], sc["z"] + 14, z)
        return d

    def flute(self, x, y, z):
        """Vertical runnels and columns that run through every bed: sharp clefts between rounded buttresses. Constant
        down the fall line apart from a slow wander, so the eye follows them up the wall."""
        lam = self.sp.get("flute_len", 11.0)
        wz = z * 0.035
        a = abs(n3(x, y, wz * lam / 6.0, 1 / lam, self.seed + 101))
        b = abs(n3(x, y, wz * lam / 9.0, 1 / (lam * 0.42), self.seed + 107))
        patch = 0.55 + 0.45 * smoothstep(-0.25, 0.3, n3(x, y, z * 0.4, 1 / 40.0, self.seed + 111))
        top = 1.0 - 0.25 * smoothstep(self.top - 9.0, self.top - 3.0, z)
        amp = self.sp.get("flute", 1.0)
        return amp * patch * top * (4.4 * max(0.0, 1.0 - a / 0.17) ** 1.3 + 2.1 * max(0.0, 1.0 - b / 0.18) ** 1.2 - 1.2)

    def resolve_alcoves(self, R, zbase):
        """Snap each alcove to a floor / roof pair of equal-z ring pairs (band boundaries) with >= 2 rings between them
        (a single interior ring made a diamond-shaped 'gem' recess). Alcoves with no such slot are dropped."""
        pz = sorted({round(R[i]["z"], 4) for i in range(1, len(R)) if abs(R[i]["z"] - R[i - 1]["z"]) < 1e-6
                     and R[i]["kind"] == 'prof' and R[i - 1]["kind"] == 'prof'})
        zs = [r["z"] for r in R]
        cand = []
        for i, a in enumerate(pz):
            for b in pz[i + 1:]:
                if 3.0 <= b - a <= 8.5 and a >= zbase and b <= self.top - 6.0:
                    nin = sum(1 for z in zs if a + 1e-6 < z < b - 1e-6)
                    if nin >= 2:
                        cand.append((a, b))
        keep = []
        cs = self.fp.corner_s()[self.jointed]
        L = self.fp.L
        for al in self.alcoves:
            if not cand:
                break
            want = al["zf_raw"]
            a, b = min(cand, key=lambda c: (abs(c[0] - want), -(c[1] - c[0])))
            al["zf"], al["zr"] = a, b
            # anchor one side on the nearest facet-corner joint
            al["s_edge"] = float(cs[int(np.argmin(np.abs((cs - al["s"] + 0.5 * L) % L - 0.5 * L)))])
            al["dir"] = 1 if al["lean"] >= 0 else -1
            keep.append(al)
        self.alcoves = keep

    def scar_w(self, s):
        if not self.scar:
            return 0.0
        ds = abs(wrap(s - self.scar["s"], self.fp.L))
        return math.cos(0.5 * math.pi * min(ds / self.scar["w"], 1.0)) ** 2

    def hardness(self, x, y, z=0.0):
        """Lateral ledge strength: varies along the wall AND per 4 m band, so ledges break off and reappear."""
        b = math.floor(z / 4.0) * 2.3
        return min(max(0.9 + 1.0 * n3(x, y, 0, 1 / 26.0, self.seed * 1.7)
                       + 0.9 * n3(x, y, b, 1 / 11.0, self.seed + 40), 0.0), 2.2)

    def blocky(self, seg, band, z, u=0.0):
        """Joint-bounded panels: a deep recess per facet x 24 m (vertical pillars) + a small one per 4 m band.
        Each panel is a tilted fracture PLANE (random strike across the facet, u in -0.5..0.5, and dip with z), so
        neighbouring panels meet in irregular steps at the facet-corner joints instead of parallel offsets."""
        big = int(math.floor((z + 7.0 * (seg % 3)) / 24.0))
        r = random.Random(int(self.seed * 1000003 + int(seg) * 7919 + big * 15485863) & 0x7FFFFFFF)
        d = 0.0
        if r.random() < 0.6:
            pm = self.sp.get("panel_max", 3.6)
            d0 = r.uniform(0.0, pm)
            zc = 24.0 * big - 7.0 * (seg % 3) + 12.0
            d = max(0.0, d0 + r.uniform(-0.8, 0.8) * pm * u * 2.0 + r.uniform(-0.06, 0.06) * (z - zc))
        r = random.Random(int(self.seed * 1000003 + int(seg) * 7919 + band * 104729) & 0x7FFFFFFF)
        if r.random() < self.sp.get("blocky_p", 0.22):
            bm = self.sp.get("blocky_max", 0.8)
            d += max(0.0, r.uniform(0.15, bm) + r.uniform(-0.5, 0.5) * bm * u * 2.0)
        return d

    def ledge_var(self, seg, z, side):
        """Per facet x 12 m period ledge strength: some facets lose the ledge set (flush wall), some get a heavier
        one, so not every band boundary reads as the same continuous outset ring (breaks the layer-cake look)."""
        k = int(math.floor((z - 1e-4 if side == 'lo' else z + 1e-4) / 12.0))
        r = random.Random(int(self.seed * 2654435761 + int(seg) * 40503 + k * 9973 + 17) & 0x7FFFFFFF)
        u = r.random()
        if u < self.sp.get("ledge_drop", 0.25):
            return 0.2
        if u > 0.82:
            return 1.55
        return 1.0

    def samples(self, spacing):
        fp, L = self.fp, self.fp.L
        ss = list(fp.corner_s())
        n = max(int(L / spacing), 12)
        ss += list(np.linspace(0, L, n, endpoint=False))
        for j in self.joints:
            ss += [j["s"], j["s"] - j["w"] * 0.5, j["s"] + j["w"] * 0.5]
        for c in self.channels:
            ss += [c["s"], c["s"] - c["w"] * 0.5, c["s"] + c["w"] * 0.5]
        for a in self.alcoves:
            ss += [a["s_edge"] + a["dir"] * k * a["w"] for k in (0.5, 0.9, 1.2, 1.5, 1.8, 2.1)]
        ss = sorted(x % L for x in ss)
        out = []
        for x in ss:
            if not out or x - out[-1] > spacing * 0.3:
                out.append(x)
        if L - out[-1] + out[0] < spacing * 0.3:
            out.pop()
        # facet corners as JOINT PAIRS (corner - eps belongs to the previous facet): per-facet panels and ledge
        # strengths then change across a near-vertical 0.35 m joint face, not across a sloped one-sample-wide
        # bevel (that bevel, on 1-2 sample facets, rendered as hexagon / diamond 'gem' facets)
        eps = self.sp.get("joint_eps", 0.35)
        cs_all = np.array(fp.corner_s())
        cs = cs_all[self.jointed]
        keep = []
        for x in out:
            dd = np.abs((x - cs + 0.5 * L) % L - 0.5 * L)
            dd2 = np.abs((x - (cs - eps) + 0.5 * L) % L - 0.5 * L)
            dd3 = np.abs((x - cs_all + 0.5 * L) % L - 0.5 * L)
            if min(dd.min(), dd2.min()) > max(spacing * 0.3, eps) and dd3.min() > spacing * 0.3:
                keep.append(x)
        out = sorted(set([float(x) for x in keep] + [float(c) for c in cs_all] + [float((c - eps) % L) for c in cs]))
        return np.array(out)

    # -------- build
    def build(self, spacing, zlow):
        fp = self.fp
        R = self.rings(zlow)
        self.ring_list = R
        self.resolve_alcoves(R, self.z0 + self.talus_h)
        self.s = self.samples(spacing)
        Ns = len(self.s)
        P = np.zeros((Ns, 2))
        Nn = np.zeros((Ns, 2))
        seg = np.zeros(Ns, int)
        Nt = np.zeros((Ns, 2))   # smooth normals for the talus
        for i, s in enumerate(self.s):
            P[i], seg[i] = fp.at(s)
            Nn[i] = fp.normal(s, 1.2)
            Nt[i] = fp.normal(s, self.sp.get("talus_win", 12.0))
        self.P, self.Nn, self.Nt, self.seg = P, Nn, Nt, seg
        # position across the facet (-0.5 .. 0.5) for the tilted panel planes
        U = np.array([((self.s[i] - self.pstart[seg[i]]) % fp.L) / max(self.plen[seg[i]], 1e-6) - 0.5 for i in range(Ns)])
        pseg = self.pid[seg]
        U = np.clip(U, -0.5, 0.5)
        # angular weight of the slope-formation flare (asymmetric stepped base, optional collapsed sector)
        self.inset_w = self.inset_weights(P)
        c = np.zeros(2)
        V = np.zeros((len(R), Ns, 3))
        D = np.zeros((len(R), Ns))
        for ri, r in enumerate(R):
            z = r["z"]
            Sz = self.S(r.get("Sz", z), r["side"])
            bb = BLOCK_BAND.get(r.get("zone", "ledgy"), 4.0)
            band = int(math.floor((z - 1e-4 if r["side"] == 'lo' else z + 1e-4) / bb)) * (3 if bb > 4 else 1)
            for i in range(Ns):
                x, y = P[i]
                sw = self.scar_w(self.s[i])
                hd = self.hardness(x, y, z)
                d = r["d"] * hd * (1 - 0.65 * sw) if r["kind"] != 'base' else r["d"]
                if r["kind"] == 'prof' and r.get("zone") in ("ledgy", "lite", "slope"):
                    d *= self.ledge_var(pseg[i], z, r["side"])
                if r["kind"] != 'base':
                    d += self.feat_d(self.s[i], z, x, y, r["side"])
                    d += self.blocky(pseg[i], band, z, U[i]) * (1 - 0.8 * sw)
                    d += self.flute(x, y, z) * (1 - 0.7 * sw)
                    d += 1.0 * n3(x, y, z, 1 / 12.0, self.seed) + 0.9 * n3(x, y, z * 0.12, 1 / 5.0, self.seed + 3.3) \
                        + 0.45 * n3(x, y, z, 1 / 4.5, self.seed + 5.2) + 0.22 * n3(x, y, z, 1 / 2.0, self.seed + 7.1)
                D[ri, i] = d
        # equal-z pairs: treads (d grows) / soffits (d shrinks) keep a minimum width so they never flip
        for ri in range(1, len(R)):
            if abs(R[ri]["z"] - R[ri - 1]["z"]) < 1e-6:
                tread = R[ri]["kind"] == 'prof'
                if self.S(R[ri]["z"], 'hi') > self.S(R[ri]["z"], 'lo') + 1e-6:
                    raise ValueError("outward scale steps are not supported (use a sloped knot pair)")
                if tread:
                    D[ri] = np.maximum(D[ri], D[ri - 1] + 0.18)
                else:
                    D[ri] = np.minimum(D[ri], D[ri - 1] - 0.18)
        # cumulative retreat per 4 m band (stair-stepped spurs and bays that change with height)
        b_lo = int(math.floor(min(r["z"] for r in R) / 4.0)) - 1
        b_hi = int(math.floor(self.top / 4.0)) + 1
        RET = {}
        acc = np.zeros(Ns)
        lam = self.ret_lambda
        for b in range(b_lo, b_hi + 1):
            zmid = 4 * b + 2.0
            k = int(math.floor(zmid / 12.0))
            typ = self.ztype.get(k, "ledgy")
            mean, amp = RETREAT.get(typ, (0.4, 1.0))
            if 4 * b + 2 < zlow or 4 * b >= self.top - 4 - 1e-6:
                inc = np.zeros(Ns)
            else:
                inc = np.array([max(0.0, mean + amp * n3(P[i, 0], P[i, 1], b * 1.9, 1 / lam, self.seed + 31)
                                    * 1.6) for i in range(Ns)]) * self.ret_scale
            acc = acc + inc
            RET[b] = acc.copy()
        rad = np.linalg.norm(P - c, axis=1)
        # normalise so the caprock keeps the designed outline on average (the base gets wider instead)
        bref = min(max(int(math.floor((self.top - 4.0) / 4.0)) - 1, b_lo), b_hi)
        ref = float(np.mean(RET[bref])) * self.sp.get("ret_norm", 1.0)
        for b in RET:
            RET[b] = RET[b] - ref
        self.RET = RET
        for ri, r in enumerate(R):
            Sz = self.S(r.get("Sz", r["z"]), r["side"])
            zr = r.get("Sz", r["z"])
            if r["kind"] == 'base':
                zr = zlow
            b = int(math.floor((zr - 1e-4 if r["side"] == 'lo' else zr + 1e-4) / 4.0))
            b = min(max(b, b_lo), b_hi)
            # every offset moves the vertex along its own ray from the column centre: the footprint is star-shaped,
            # so rings can never fold or self-intersect however deep the joints / bays / retreats get
            big = np.clip(RET[b] + self.inset(zr) * self.inset_w, -2.5 * rad * Sz, 0.55 * rad * Sz)
            tot = big + D[ri]
            lim = 0.6 * rad * Sz      # soft limit: stays monotone, so rings never collapse onto each other
            tot = np.where(tot > lim, lim + (tot - lim) * 0.35, tot)
            tot = np.clip(tot, -2.6 * rad * Sz, 0.9 * rad * Sz)
            XY = c + (Sz - tot / np.maximum(rad, 1e-3))[:, None] * (P - c)
            zz = np.full(Ns, r["z"])
            if r["kind"] == 'prof' and abs(r["z"] - round(r["z"])) > 1e-6:
                zz = zz + np.array([0.12 * n3(P[i, 0], P[i, 1], r["z"], 1 / 7.0, 5.5) for i in range(Ns)])
            V[ri, :, 0] = XY[:, 0] + self.cx
            V[ri, :, 1] = XY[:, 1] + self.cy
            V[ri, :, 2] = zz
        self.V, self.D = V, D
        return V

    def inset_weights(self, P):
        """Per-sample multiplier of the slope flare: 1 + harmonics of the azimuth, times a collapsed sector (spec
        'inset_var' = dict(amp, ph1, ph2, collapse=(az_deg, half_width_deg, factor))). Default: uniform 1."""
        iv = self.sp.get("inset_var")
        if not iv:
            return np.ones(len(P))
        th = np.arctan2(P[:, 1], P[:, 0])
        w = 1.0 + iv.get("amp", 0.3) * (0.65 * np.cos(th - math.radians(iv.get("ph1", 0.0)))
                                        + 0.35 * np.cos(2 * th - math.radians(iv.get("ph2", 0.0))))
        col = iv.get("collapse")
        if col:
            az, hw, fac = col
            dth = np.abs((th - math.radians(az) + math.pi) % (2 * math.pi) - math.pi)
            g = np.clip(1.0 - dth / math.radians(hw), 0.0, 1.0)
            g = g * g * (3 - 2 * g)
            w = w * (1.0 - (1.0 - fac) * g)
        return np.clip(w, 0.1, 2.0)

    def wall_xy(self, i, z):
        """Interpolated column wall (xy) for sample i at height z (rings below the cap, z monotone)."""
        V = self.V
        zs = V[:, i, 2]
        n = len(self.ring_list)
        # only use rings up to the first cap ring
        last = max(k for k, r in enumerate(self.ring_list) if r["kind"] != 'cap')
        if z <= zs[0]:
            return V[0, i, :2].copy()
        for k in range(last):
            za, zb = zs[k], zs[k + 1]
            if za <= z <= zb:
                if zb - za < 1e-6:
                    return V[k + 1, i, :2].copy()
                t = (z - za) / (zb - za)
                return V[k, i, :2] * (1 - t) + V[k + 1, i, :2] * t
        return V[last, i, :2].copy()

    # -------- cap top rings + closed-shell faces
    def cap_rings(self):
        V = self.V
        lip = V[-1].copy()
        Ns = lip.shape[0]
        zt = self.top
        xy = lip[:, :2].copy()
        # smoothed lip for the inner rings
        sm = xy.copy()
        for _ in range(20):
            sm = 0.5 * sm + 0.25 * (np.roll(sm, 1, 0) + np.roll(sm, -1, 0))
        ctr = np.array([self.cx, self.cy])
        rad = np.linalg.norm(sm - ctr, axis=1)
        dmax = max([0] + [c["d"] for c in self.channels] + [j["d"] * 1.5 for j in self.joints]) + 3.0
        fb = float(np.clip(1 - dmax / max(rad.min(), 1e-3), 0.15, 0.85))
        bump = self.sp.get("cap_bump", 0.7)
        rings = []
        r1 = np.zeros((Ns, 3))
        cl = np.array([self.cx, self.cy])
        rr = np.linalg.norm(xy - cl, axis=1)[:, None]
        r1[:, :2] = cl + (xy - cl) * (1 - 1.1 / np.maximum(rr, 2.0))
        r1[:, 2] = zt
        rings.append(r1)
        for f in (fb, fb * 0.6, fb * 0.25):
            r = np.zeros((Ns, 3))
            r[:, :2] = ctr + (sm - ctr) * f
            r[:, 2] = zt + np.array([bump * (0.5 + 0.5 * n3(p[0], p[1], 0, 1 / 30.0, self.seed + 9)) * (1 - f)
                                     for p in r[:, :2]])
            rings.append(r)
        return rings, np.array([ctr[0], ctr[1], zt + bump * 0.6])

    def mesh(self):
        """verts, faces (closed shell): bottom centre fan, rings, cap rings, top centre fan."""
        caps, top_c = self.cap_rings()
        rings = [self.V[k] for k in range(len(self.V))] + caps
        Ns = rings[0].shape[0]
        verts = [tuple(p) for r in rings for p in r]
        faces = []
        for k in range(len(rings) - 1):
            a, b = k * Ns, (k + 1) * Ns
            for i in range(Ns):
                j = (i + 1) % Ns
                faces.append((a + i, a + j, b + j, b + i))
        bc = len(verts)
        bpt = self.V[0].mean(0)
        verts.append((bpt[0], bpt[1], self.V[0, 0, 2]))
        for i in range(Ns):
            faces.append((bc, (i + 1) % Ns, i))
        tc = len(verts)
        verts.append(tuple(top_c))
        last = (len(rings) - 1) * Ns
        for i in range(Ns):
            faces.append((tc, last + i, last + (i + 1) % Ns))
        return verts, faces

    # -------- talus
    def build_talus(self, pedestal_top=None, support=None, inset=1.0):
        """support: the Column this one stands on (elevated tiers). The tread sand is then clipped so every vertex
        stays >= inset m inside the support's top lip (no sand canopy over the cliff below)."""
        tal = self.sp.get("talus")
        if not tal:
            return None
        rng = self.rng
        Ns = len(self.s)
        L = self.fp.L
        h0 = tal["h"]
        Ht = np.zeros(Ns)
        for i, s in enumerate(self.s):
            x, y = self.P[i]
            h = h0 * (1 + tal.get("var", 0.3) * n3(x, y, 0, 1 / 45.0, self.seed + 2))
            for c in self.channels:
                ds = wrap(s - c["s"], L)
                h += tal.get("cone", 0.5) * h0 * (1.3 if c.get("bay") else 1.0) * math.exp(-(ds / (c["w"] * 2.2)) ** 2)
            for j in self.joints[: len(self.joints) // 2]:
                ds = wrap(s - j["s"], L)
                h += 0.25 * tal.get("cone", 0.5) * h0 * math.exp(-(ds / 7.0) ** 2)
            # cap stacked channel / bay cones (overlapping cones made 27 m razor crests on the Anvil apron)
            h = min(h, tal.get("hmax", 1.7) * h0)
            if self.scar:
                h += self.scar.get("talus_extra", 0.0) * self.scar_w(s)
            Ht[i] = h
        for _ in range(6):
            Ht = 0.5 * Ht + 0.25 * (np.roll(Ht, 1) + np.roll(Ht, -1))
        Ht = np.maximum(Ht, tal.get("hmin", h0 * 0.55))
        self.Ht = Ht
        T = tal.get("t", [0.0, 0.035, 0.1, 0.2, 0.33, 0.48, 0.65, 0.82, 1.0])
        p = tal.get("p", 1.7)
        reach = tal.get("reach", 2.0)
        z0 = self.z0
        G = np.zeros((len(T), Ns, 3))
        BEST = np.zeros((Ns, 2))
        NT = np.zeros((Ns, 2))
        for i in range(Ns):
            h = Ht[i]
            x, y = self.P[i]
            rd = self.P[i] / (np.linalg.norm(self.P[i]) + 1e-9)
            nt = self.Nt[i] + self.sp.get("talus_radial", 0.6) * rd
            nt = nt / (np.linalg.norm(nt) + 1e-9)
            # reference = outermost wall point over the buried range so the column never pokes through much
            best, bproj = None, -1e9
            for zq in np.linspace(max(z0, z0 + h - 6), z0 + h, 5):
                w = self.wall_xy(i, zq)
                pr = float(np.dot(w - np.array([self.cx, self.cy]), nt))
                if pr > bproj:
                    best, bproj = w, pr
            # buried top ring: straight behind ring 1 along the talus ray (no zig-zag from facet normals), and at
            # least 1 m inside the wall at its own height
            ctr = np.array([self.cx, self.cy])
            wtop = best - nt * 2.5
            wz = self.wall_xy(i, z0 + h + 0.7)
            over = float(np.dot(wtop - ctr, nt) - np.dot(wz - ctr, nt)) + 1.0
            if over > 0:
                wtop = wtop - nt * over
            BEST[i], NT[i] = best, nt
            rch = reach * h * (1 + 0.18 * n3(x, y, 0, 1 / 20.0, self.seed + 4))
            if self.scar:
                rch *= 1 + self.scar.get("reach", 0.35) * self.scar_w(self.s[i])
            for k, t in enumerate(T):
                if k == 0:
                    G[k, i, :2] = wtop
                    G[k, i, 2] = z0 + h + 0.7
                    continue
                xy = best + nt * (rch * t)
                zz = z0 + h * (1 - t) ** p
                if 0 < t < 1:
                    lump = tal.get("lump", 0.9) * 1.4 * math.sin(math.pi * t) ** 0.7
                    zz += lump * n3(xy[0], xy[1], 0, 1 / 7.0, self.seed + 6) + 0.35 * lump * n3(xy[0], xy[1], 0, 1 / 2.5, self.seed + 8)
                    # radial debris ribs / gullies (constant along the fall line)
                    zz += tal.get("ribs", 1.0) * min(1.0, h / 10.0) * math.sin(math.pi * min(t * 1.3, 1.0)) * \
                        (n3(x, y, 0, 1 / 8.0, self.seed + 12) + 0.5 * n3(x, y, 0, 1 / 3.5, self.seed + 13))
                    zz = max(zz, z0 + 0.05)
                else:
                    zz = z0 if pedestal_top is None else z0 - 0.3
                G[k, i, :2] = xy
                G[k, i, 2] = zz
        # relax the outer rings along s (toe smoothness, removes kinks from facet corners)
        for k in range(2, len(T)):
            it = k
            for _ in range(it):
                G[k, :, :2] = 0.6 * G[k, :, :2] + 0.2 * (np.roll(G[k, :, :2], 1, 0) + np.roll(G[k, :, :2], -1, 0))
            extra = 0
            while ring_self_intersections(G[k, :, :2]) and extra < 60:
                G[k, :, :2] = 0.6 * G[k, :, :2] + 0.2 * (np.roll(G[k, :, :2], 1, 0) + np.roll(G[k, :, :2], -1, 0))
                extra += 1
        untangle(G)
        if support is not None:
            self.talus_clip = clip_to_support(G, BEST, support.V[-1][:, :2], z0, h_ring0=0.7, inset=inset)
            self.Ht = self.Ht * self.talus_clip
            untangle(G)
        self.G, self.T = G, T
        return G

    def talus_mesh(self, fcut=0.12):
        """Sheet faces; on elevated tiers, sectors clipped to almost nothing (factor < fcut) are left out."""
        G = self.G
        Nr, Ns = G.shape[0], G.shape[1]
        keep = np.ones(Ns, bool)
        clip = getattr(self, "talus_clip", None)
        if clip is not None:
            keep = (clip >= fcut) & (np.roll(clip, -1) >= fcut)
        verts, faces = [], []
        # order rings toe -> inner so the column winding formula gives outward/up normals
        order = list(range(Nr - 1, -1, -1))
        for k in order:
            verts += [tuple(p) for p in G[k]]
        for a in range(Nr - 1):
            for i in range(Ns):
                if not keep[i]:
                    continue
                j = (i + 1) % Ns
                faces.append((a * Ns + i, a * Ns + j, (a + 1) * Ns + j, (a + 1) * Ns + i))
        used = sorted({v for f in faces for v in f})
        if len(used) < len(verts):
            remap = {o: n for n, o in enumerate(used)}
            verts = [verts[o] for o in used]
            faces = [tuple(remap[v] for v in f) for f in faces]
        return verts, faces

    def talus_point(self, i_f, t):
        """Point on the talus at fractional sample index i_f and radial parameter t (t > 1 = beyond the toe)."""
        Ns = len(self.s)
        i0 = int(math.floor(i_f)) % Ns
        i1 = (i0 + 1) % Ns
        u = i_f - math.floor(i_f)
        T = self.T
        if t >= 1.0:
            p0 = self.G[-1, i0] * (1 - u) + self.G[-1, i1] * u
            p1 = self.G[-2, i0] * (1 - u) + self.G[-2, i1] * u
            d = p0[:2] - p1[:2]
            d /= np.linalg.norm(d) + 1e-9
            xy = p0[:2] + d * (t - 1.0) * self.Ht[i0] * self.sp["talus"].get("reach", 2.0)
            return np.array([xy[0], xy[1], p0[2]])
        k = max(1, int(np.searchsorted(T, t, side='right') - 1))
        k = min(k, len(T) - 2)
        v = (t - T[k]) / (T[k + 1] - T[k])
        a = self.G[k, i0] * (1 - u) + self.G[k, i1] * u
        b = self.G[k + 1, i0] * (1 - u) + self.G[k + 1, i1] * u
        return a * (1 - v) + b * v


def signed_dist_poly(pts, poly):
    """Signed distance (+ inside) of pts (n, 2) to the closed polygon poly (m, 2)."""
    a = poly
    b = np.roll(poly, -1, 0)
    ab = b - a
    ap = pts[:, None, :] - a[None]
    t = np.clip((ap * ab[None]).sum(-1) / np.maximum((ab * ab).sum(-1), 1e-12)[None], 0, 1)
    d = np.linalg.norm(ap - t[..., None] * ab[None], axis=-1).min(1)
    y = pts[:, 1][:, None]
    x = pts[:, 0][:, None]
    with np.errstate(divide='ignore', invalid='ignore'):
        xc = (b[None, :, 0] - a[None, :, 0]) * (y - a[None, :, 1]) / (b[None, :, 1] - a[None, :, 1]) + a[None, :, 0]
    c = ((a[None, :, 1] > y) != (b[None, :, 1] > y)) & (x < xc)
    return np.where(c.sum(1) % 2 == 1, d, -d)


def quad_flips(G):
    """(Nr-1, Ns) bool: talus quads whose plan orientation is reversed (sheet folded over itself)."""
    A = G[:-1, :, :2]
    B = np.roll(G[:-1, :, :2], -1, 1)
    Cc = np.roll(G[1:, :, :2], -1, 1)
    D = G[1:, :, :2]

    def cr(p, q, r):
        return (q[..., 0] - p[..., 0]) * (r[..., 1] - p[..., 1]) - (q[..., 1] - p[..., 1]) * (r[..., 0] - p[..., 0])
    ar = cr(A, B, Cc) + cr(A, Cc, D)
    sgn = np.sign(np.median(ar[1:]))
    return ar * sgn < 0


def untangle(G, iters=80):
    """Relax (in plan) ring vertices next to folded quads until the sheet has no fold (rings 1..)."""
    for _ in range(iters):
        fl = quad_flips(G)
        fl[0] = False
        if not fl.any():
            return 0
        for k in range(1, G.shape[0]):
            bad = np.zeros(G.shape[1], bool)
            if k - 1 < fl.shape[0]:
                bad |= fl[k - 1] | np.roll(fl[k - 1], 1)
            if k < fl.shape[0]:
                bad |= fl[k] | np.roll(fl[k], 1)
            if not bad.any():
                continue
            bad = bad | np.roll(bad, 1) | np.roll(bad, -1)
            sm = 0.5 * G[k, :, :2] + 0.25 * (np.roll(G[k, :, :2], 1, 0) + np.roll(G[k, :, :2], -1, 0))
            G[k, bad, :2] = sm[bad]
    return int(quad_flips(G)[1:].sum())


def clip_to_support(G, best, lip, z0, h_ring0=0.7, inset=1.0, fmin=0.06):
    """Shrink each talus ray (about its wall point) so all rings >= 1 stay `inset` m inside the support lip polygon.
    Heights above z0 shrink with the reach, so the sand keeps its slope. Returns the per-sample factor."""
    Nr, Ns = G.shape[0], G.shape[1]
    off = G[1:, :, :2] - best[None]
    grid = np.linspace(1.0, 0.0, 41)
    allowed = np.zeros(Ns)
    done = np.zeros(Ns, bool)
    for f in grid:
        pts = (best[None] + f * off).reshape(-1, 2)
        ok = (signed_dist_poly(pts, lip).reshape(Nr - 1, Ns) >= inset).all(0)
        new = ok & ~done
        allowed[new] = f
        done |= ok
    # erode (window +-3) then blur 3x: smooth AND never above the allowed value
    er = np.min(np.stack([np.roll(allowed, k) for k in range(-3, 4)]), 0)
    f = er
    for _ in range(3):
        f = 0.5 * f + 0.25 * (np.roll(f, 1) + np.roll(f, -1))
    f = np.maximum(np.minimum(f, allowed), fmin)
    G[1:, :, :2] = best[None] + f[None, :, None] * off
    zt = G[:, :, 2]
    zt[1:-1] = z0 + (zt[1:-1] - z0) * f[None]
    zt[0] = z0 + (zt[0] - h_ring0 - z0) * f + h_ring0
    return f


def ring_self_intersections(xy):
    """Number of crossing (non-adjacent) segment pairs of a closed 2D polyline (n, 2)."""
    a = xy
    b = np.roll(xy, -1, 0)
    n = len(a)
    cnt = 0
    for i in range(n):
        p, r = a[i], b[i] - a[i]
        q = a
        sv = b - a
        rxs = r[0] * sv[:, 1] - r[1] * sv[:, 0]
        qp = q - p
        with np.errstate(divide='ignore', invalid='ignore'):
            t = (qp[:, 0] * sv[:, 1] - qp[:, 1] * sv[:, 0]) / rxs
            u = (qp[:, 0] * r[1] - qp[:, 1] * r[0]) / rxs
        ok = (np.abs(rxs) > 1e-12) & (t > 1e-6) & (t < 1 - 1e-6) & (u > 1e-6) & (u < 1 - 1e-6)
        ok[i] = False
        ok[(i + 1) % n] = False
        ok[(i - 1) % n] = False
        cnt += int(ok[i + 1:].sum())
    return cnt


# ----------------------------------------------------------------------------- blocks
def block_shape(rng, size, chips=True, nchip=None):
    """Convex sandstone block (local, centred points). chips=False: plain jittered cuboid (small scree).
    chips=True: every corner likely chipped (3 points pulled along the edges by independent amounts) and, on
    bigger blocks, 1-3 fracture planes that shear off an edge or corner, so 5-10 m blocks stop reading as boxes."""
    a = size * 0.5
    b = a * rng.uniform(0.6, 1.0)
    c = a * rng.uniform(0.5, 0.9)
    ext = np.array([a, b, c])
    pts = []
    # scree (nchip given): only nchip random corners chipped (cheap: ~20-26 tris instead of 12 for a plain cuboid)
    chipset = set(rng.sample(range(8), nchip)) if nchip else None
    ci = -1
    for sx in (-1, 1):
        for sy in (-1, 1):
            for sz in (-1, 1):
                ci += 1
                p = np.array([sx * a, sy * b, sz * c]) * np.array([rng.uniform(0.8, 1.05) for _ in range(3)])
                if chipset is not None and ci in chipset:
                    for ax in range(3):
                        q = p.copy()
                        q[ax] *= 1 - rng.uniform(0.15, 0.45)
                        pts.append(q)
                elif chips and rng.random() < 0.8:
                    for ax in range(3):
                        q = p.copy()
                        q[ax] *= 1 - rng.uniform(0.12, 0.42)
                        pts.append(q)
                else:
                    pts.append(p)
    P = np.array(pts)
    if chips and size > 2.2:
        nf = rng.choice([1, 2, 2, 3]) if size > 4.5 else rng.choice([0, 1, 1, 2])
        for _ in range(nf):
            # plane normal towards a random edge / corner direction, tilted
            n = np.array([rng.choice([-1, 1]) * rng.uniform(0.3, 1.0), rng.choice([-1, 1]) * rng.uniform(0.3, 1.0),
                          rng.choice([-1, 1, 0.3]) * rng.uniform(0.0, 0.9)]) / ext
            n /= np.linalg.norm(n)
            pr = P @ n
            o = pr.max() - rng.uniform(0.18, 0.4) * (pr.max() - pr.min())
            cut = pr > o
            if cut.sum() >= len(P) - 4:
                continue
            P[cut] -= (pr[cut] - o)[:, None] * n[None]
    return P


def rot_matrix(yaw, tx, ty):
    cz, sz = math.cos(yaw), math.sin(yaw)
    cx, sx = math.cos(tx), math.sin(tx)
    cy, sy = math.cos(ty), math.sin(ty)
    Rz = np.array([[cz, -sz, 0], [sz, cz, 0], [0, 0, 1]])
    Rx = np.array([[1, 0, 0], [0, cx, -sx], [0, sx, cx]])
    Ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
    return Rz @ Rx @ Ry
