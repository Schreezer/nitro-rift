"""Solar Canyon rock faces as height fields (numpy only): one function gives the depth of the face at every (u, z).

A face is built the way the plateau country is, from the ground up:
  talus   broken rock at about 35 degrees, cones under every chute, blocks up to the size of a van;
  beds    thin ledges and slopes, bed thickness log-normal (about ten to one), hard beds standing proud of soft ones;
  cap     one sheer unit that takes most of the height: panels, pillars and flutes between fractures that run through the
          whole face, columns broken off half way up, spalls with an arched top, alcoves at the foot;
  rim     thin beds again, stepping back to a broken skyline.
Lengths are metres. u runs along the wall, z up, y into the rock (smaller = nearer to the road).
The same field makes the mesh (decimated) and the baked maps (object-space normal, occlusion, cracks, varnish, tone), so the
two always agree. See build_rock.py.
"""
import numpy as np

F = np.float32


# ------------------------------------------------------------------------------------------------ noise
def _h(ix, iy, seed):
    x = (ix.astype(np.int64) * 374761393 + iy.astype(np.int64) * 668265263 + int(seed) * 2147483647 + 1013) & 0xFFFFFFFF
    x = ((x ^ (x >> 13)) * 1274126177) & 0xFFFFFFFF
    x = ((x ^ (x >> 16)) * 2246822519) & 0xFFFFFFFF
    x = x ^ (x >> 15)
    return (x & 0xFFFFFF).astype(F) / F(16777215.0)


def noise(x, y, seed, per=0):
    """Gradient noise, about -1..1. per: period of x in cells (0 = none)."""
    x, y = np.broadcast_arrays(np.asarray(x, F), np.asarray(y, F))
    ix, iy = np.floor(x), np.floor(y)
    fx, fy = x - ix, y - iy
    wx = fx * fx * fx * (fx * (fx * 6 - 15) + 10)
    wy = fy * fy * fy * (fy * (fy * 6 - 15) + 10)
    out = np.zeros_like(x)
    for ox in (0, 1):
        for oy in (0, 1):
            cx = ix + ox
            if per:
                cx = np.mod(cx, per)
            a = _h(cx, iy + oy, seed) * F(6.2831853)
            g = np.cos(a) * (fx - ox) + np.sin(a) * (fy - oy)
            out += g * (wx if ox else 1 - wx) * (wy if oy else 1 - wy)
    return out * F(1.5)


def fbm(x, y, seed, octaves=4, gain=0.5, per=0):
    a, s, n = 1.0, 0.0, 0.0
    for k in range(octaves):
        f = 2 ** k
        s = s + a * noise(np.asarray(x) * f, np.asarray(y) * f, seed + 31 * k, per * f if per else 0)
        n += a
        a *= gain
    return s / n


def cells(x, y, seed, per=0):
    """Voronoi: (id hash 0..1, second hash, dx, dy to the cell's seed, F2 - F1)."""
    x, y = np.broadcast_arrays(np.asarray(x, F), np.asarray(y, F))
    ix, iy = np.floor(x), np.floor(y)
    b1 = np.full(x.shape, 1e9, F)
    b2 = b1.copy()
    r = [np.zeros(x.shape, F) for _ in range(4)]
    for ox in (-1, 0, 1):
        for oy in (-1, 0, 1):
            cx, cy = ix + ox, iy + oy
            hx = np.mod(cx, per) if per else cx
            px, py = cx + 0.1 + 0.8 * _h(hx, cy, seed), cy + 0.1 + 0.8 * _h(hx, cy, seed + 7)
            d = (x - px) ** 2 + (y - py) ** 2
            n = d < b1
            b2 = np.where(n, b1, np.minimum(b2, d))
            b1 = np.where(n, d, b1)
            for i, v in enumerate((_h(hx, cy, seed + 13), _h(hx, cy, seed + 19), x - px, y - py)):
                r[i] = np.where(n, v, r[i])
    return r[0], r[1], r[2], r[3], np.sqrt(b2) - np.sqrt(b1)


def facets(x, y, seed, tilt=1.0, per=0):
    """Rock broken along flat faces: every cell a tilted plane, -1..1 or so."""
    a, b, dx, dy, _ = cells(x, y, seed, per)
    return (a - 0.5) * 1.1 + ((b - 0.5) * dx * 2 + (np.mod(a * 17.3 + b * 5.1, 1.0) - 0.5) * dy * 2) * tilt


def cells1(x, seed, per=0):
    """Jittered cells along a line: (hash, hash, offset from the middle -0.5..0.5, distance to the nearest edge in cells)."""
    x = np.asarray(x, F)
    i0 = np.floor(x)

    def edge(i):
        k = np.mod(i, per) if per else i
        return i + 0.84 * (_h(k, 0 * k, seed + 3) - 0.5)
    i = np.where(x < edge(i0), i0 - 1, np.where(x >= edge(i0 + 1), i0 + 1, i0))
    e0, e1 = edge(i), edge(i + 1)
    k = np.mod(i, per) if per else i
    return _h(k, 0 * k, seed), _h(k, 0 * k + 5, seed), (x - e0) / (e1 - e0) - 0.5, np.minimum(x - e0, e1 - x), i


def blocks(x, y, seed, prob, per=0):
    """Fallen blocks in Voronoi cells: height (0..1 of the cell) of tilted boxes with broken corners, and a hash each."""
    a, b, dx, dy, ee = cells(x, y, seed, per)
    c = np.mod(a * 91.7 + b * 3.3, 1.0)
    ang = b * 6.283
    rx, ry = dx * np.cos(ang) + dy * np.sin(ang), dy * np.cos(ang) - dx * np.sin(ang)
    sx, sy = 0.26 + 0.24 * c, 0.20 + 0.20 * np.mod(c * 7.1, 1.0)
    d = np.maximum(np.maximum(np.abs(rx) / sx, np.abs(ry) / sy), (np.abs(rx) / sx + np.abs(ry) / sy) * (0.66 + 0.12 * c))
    top = (0.30 + 0.22 * c) + 0.55 * (c - 0.5) * rx + 0.55 * (np.mod(c * 13.7, 1.0) - 0.5) * ry
    h = np.clip((1.0 - d) * 1.9, 0, 1)
    return np.where((a < prob), np.minimum(h * 0.6, top), 0.0) * ss(0.0, 0.1, ee), b


def ss(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def mix(a, b, t):
    return a + (b - a) * t


# ------------------------------------------------------------------------------------------------ classes
CLASS_H = [15.0, 30.0, 60.0]
TAB = dict(                       # values at H = 15 / 30 / 60 m
    zc0=[3.2, 7.0, 13.5],         # foot of the sheer unit
    zr=[12.4, 25.6, 52.5],        # its top
    y0=[0.6, 0.6, 0.6],           # face at the ground
    yc0=[2.3, 4.6, 8.4],          # at the foot of the sheer unit
    yc1=[2.8, 5.4, 9.8],          # at its top
    ylip=[4.6, 8.4, 13.4],        # skyline
    amp=[0.55, 0.95, 1.55],       # how far panels stand apart
    wide=[3.6, 5.2, 7.6],         # median panel width
    toe=[-0.6, -1.3, -2.2])       # mean toe of the talus away from the joints
BACK = 18.0
TOE_END = -3.0


class Face:
    """One stretch of wall. h0 / h1: class heights at the ends. lam scales every feature (mesas use 2 and more)."""

    def __init__(self, length, h0, h1, seed, lam=1.0, periodic=False, tab=None, alcove=1.0, talus=1.0, sky=1.0, ends=True,
                 pillar=0.18, skyline=None, plan=None):
        self.L, self.h0, self.h1, self.seed, self.lam, self.per = length, h0, h1, seed, lam, periodic
        self.tab = tab or TAB
        self.ends = ends and not periodic
        self.plan = plan                           # (u, y) -> plan position: an apron spreads out as it runs down, so its blocks live there
        self.sky, self.talus_k, self.skyline = sky, talus, skyline
        r = self.r = np.random.RandomState(seed)
        hm = max(h0, h1)
        w = self.T("wide", hm)
        # fractures through the whole face
        m = [0.0]
        while m[-1] < length:
            m.append(m[-1] + float(np.clip(np.exp(r.normal(np.log(w), 0.62)), 0.22 * w, 2.4 * w)))
        m = np.array(m) * length / m[-1]
        self.m = m
        n = len(m) - 1
        self.nc = n
        self.off = r.uniform(-1, 1, n) * r.choice([0.5, 1.0, 1.3], n)
        for i in range(1, n):                      # neighbours stand clearly apart
            if abs(self.off[i] - self.off[i - 1]) < 0.35:
                self.off[i] = self.off[i - 1] + (0.6 if self.off[i - 1] < 0 else -0.6)
        self.tilt = r.uniform(0.02, 0.30, n) * r.choice([-1, 1], n)
        self.pow = np.where(r.uniform(0, 1, n) < pillar, r.uniform(2.1, 3.0, n), r.uniform(7, 18, n))
        self.jw = r.uniform(0.10, 0.42, n + 1) * lam
        self.jd = r.uniform(0.5, 2.4, n + 1) * lam
        self.jd[r.uniform(0, 1, n + 1) < 0.18] *= 1.8
        if periodic:
            self.jw[-1], self.jd[-1] = self.jw[0], self.jd[0]
        brk = r.uniform(0, 1, n) < 0.42
        self.brk = np.where(brk, r.uniform(0.35, 0.93, n), 9.0)          # share of the sheer unit where a column broke off
        self.brkd = r.uniform(0.7, 1.5, n)
        self.ctone = r.uniform(-1, 1, n)
        self.csky = -np.abs(r.normal(0, 0.05, n)) + 0.015
        self.csky[r.uniform(0, 1, n) < 0.16] -= 0.09
        # spalls: slabs that came away under an arch
        self.sp = []
        for _ in range(int(length / (9.0 * lam)) + 1):
            a = r.uniform(1.4, 4.2) * lam
            self.sp.append((r.uniform(0, length), r.uniform(-0.05, 0.6), a, a * r.uniform(1.3, 3.2), r.uniform(0.35, 0.95) * lam))
        self.al = []
        for _ in range(int(alcove * length / (34.0 * lam) + r.uniform(0, 1))):
            a = r.uniform(3.5, 6.5) * lam
            self.al.append((r.uniform(0.2, 0.8) * length, a, a * r.uniform(0.7, 1.15), r.uniform(1.8, 3.2) * lam))
        self.part = sorted(r.uniform(0.12, 0.95, 3))
        self.beds_lo = self._beds(0.0, 1.0, self.T("zc0", hm), r)
        self.beds_hi = self._beds(0.0, 1.0, hm - self.T("zr", hm), r)

    def T(self, k, h):
        v = np.interp(h, CLASS_H if self.tab is TAB else self.tab["H"], self.tab[k])
        return v

    def _beds(self, a, b, height, r):
        lam = self.lam
        t, z, hard = [0.0], 0.0, []
        hd = bool(r.randint(0, 2))
        while z < height:
            th = float(np.clip(np.exp(r.normal(np.log((0.42 if hd else 0.34) * lam), 0.95)), 0.10 * lam, 3.0 * lam))
            z += th
            t.append(z)
            hard.append(hd)
            hd = (not hd) if r.uniform(0, 1) < 0.86 else hd
        t = np.array(t) / t[-1]
        n = len(hard)
        hard = np.array(hard)
        tread = np.where(hard, r.uniform(0.2, 1.8, n) ** 2, r.uniform(0.1, 0.5, n))
        cum = np.concatenate([[0], np.cumsum(tread)]) / tread.sum()
        return dict(t=t, hard=hard, cum=cum, rec=r.uniform(0.15, 0.75, n) * lam, wave=np.where(r.uniform(0, 1, n) < 0.45, 2.2, 7.0), joint=r.uniform(0, 1, n), edge=r.uniform(0.3, 1.2, n), tone=r.uniform(-1, 1, n),
                    thick=np.diff(t) * height)

    # -------------------------------------------------------------------------------------------- helpers
    def _p(self, wave):
        """Noise period in cells for a wavelength when the face closes on itself (the wavelength is nudged to fit)."""
        return max(1, int(round(self.L / wave))) if self.per else 0

    def _x(self, u, wave):
        return u * (self._p(wave) / self.L) if self.per else u / wave

    def n(self, u, z, wu, wz, seed, octaves=1):
        p = self._p(wu)
        return (noise if octaves == 1 else lambda a, b, s, pp: fbm(a, b, s, octaves, 0.5, pp))(self._x(u, wu), z / wz, self.seed * 101 + seed, p)

    def _stack(self, B, q, u, y0, y1, seed):
        """Depth, crack and tone of a stack of beds; q = 0..1 up the unit."""
        lam = self.lam
        k = np.clip(np.searchsorted(B["t"], q, side="right") - 1, 0, len(B["hard"]) - 1)
        f = (q - B["t"][k]) / (B["t"][k + 1] - B["t"][k])
        hard = B["hard"][k]
        kk = k.astype(F) * 13.7
        c0, c1 = B["cum"][k], B["cum"][k + 1]
        th = np.clip(B["thick"][k], 0.2 * lam, 1.6 * lam)
        edge = (0.55 * self.n(u, kk, 7.0 * lam, 1.0, seed) + 0.25 * self.n(u, kk + 5, 1.9 * lam, 1.0, seed + 1)) * lam * B["edge"][k]
        # a hard bed breaks back in long bites, some of them into blocks
        jn = B["joint"][k]
        wv = np.where(jn < 0.28, 1.9, 5.5) * lam
        px = self._p(5.5 * lam) if self.per else 0
        a, b, dx, ee, _ = cells1(self._x(u, 5.5 * lam) * np.where(jn < 0.28, 3, 1) + 7.31 * np.floor(kk), self.seed * 101 + seed + 3)
        e = ee * wv
        blk = (a - 0.5) * 0.5 * th + np.where(b > 0.88, 0.8 * th, 0.0) + dx * (b - 0.5) * 0.9 * th
        blk = blk + 0.18 * th * facets(self._x(u, 0.9 * lam), kk, self.seed * 101 + seed + 9, 1.0, self._p(0.9 * lam))
        gap = np.exp(-(e / (0.07 * lam)) ** 2) * hard * (a > 0.6)
        yh = mix(y0, y1, c0) + edge + blk + 0.14 * th * (np.abs(f - 0.5) * 2) ** 5 + gap * 0.25 * lam
        ys = mix(y0, y1, mix(c0, c1, f)) + edge * 0.6 + B["rec"][k] * (1 - 0.6 * f)
        return np.where(hard, yh, ys), gap * 0.8, np.where(hard, 0.25, -0.35) + 0.5 * B["tone"][k], hard

    # -------------------------------------------------------------------------------------------- the face
    def lip(self, u):
        """(class height, skyline height) at u."""
        h = self.h0 + (self.h1 - self.h0) * ss(0.12, 0.88, u / self.L)
        i = np.clip(np.searchsorted(self.m, u, side="right") - 1, 0, self.nc - 1)
        if self.skyline is not None:
            return h, h * self.skyline(u) * (1 + 0.5 * self.csky[i]) + 0.012 * h * self.n(u, 0.0, 1.7 * self.lam, 1.0, 71)
        c = 0.5 * (self.m[i] + self.m[i + 1])
        hc = self.h0 + (self.h1 - self.h0) * ss(0.12, 0.88, c / self.L)
        e = self.endw(u)
        s = hc - h + h * self.sky * self.csky[i] + 0.012 * h * self.n(u, 0.0, 1.7 * self.lam, 1.0, 71)
        return h, h + s * e

    def endw(self, u):
        if not self.ends:
            return np.ones_like(np.asarray(u, F))
        d = np.minimum(u, self.L - u)
        return ss(0.15, 1.5, d)

    def eval(self, u, z):
        """All fields at (u, z): dict of y, crack, varnish, tone (-1..1), kind weights."""
        u, z = np.broadcast_arrays(np.asarray(u, F), np.asarray(z, F))
        lam = self.lam
        h, hl = self.lip(u)
        T = {k: self.T(k, h) for k in ("zc0", "zr", "y0", "yc0", "yc1", "ylip", "amp", "toe")}
        amp = T["amp"]
        # fractures wander a little and lean
        warp = 0.62 * self.n(u, z, 16 * lam, 19 * lam, 1) + 0.05 * self.n(u, z, 3.2 * lam, 2.3 * lam, 2)
        warp = warp + 0.16 * (np.mod(np.floor(z / (6.7 * lam) + 0.4 * self.n(u, 0.0, 11 * lam, 1.0, 3)) * 0.618, 1.0) - 0.5)
        uw = u + warp * lam
        if self.per:
            uw = np.mod(uw, self.L)
        else:
            uw = np.clip(uw, 0, self.L - 1e-3)
        i = np.clip(np.searchsorted(self.m, uw, side="right") - 1, 0, self.nc - 1)
        m0, m1 = self.m[i], self.m[i + 1]
        w = m1 - m0
        t = (uw - 0.5 * (m0 + m1)) / (0.5 * w)
        bulge = np.minimum(0.30 * w ** 0.9, 2.3 * lam)
        shape = 1 - np.abs(t) ** self.pow[i]
        ccap = np.clip((z - T["zc0"]) / (T["zr"] - T["zc0"]), 0, 1)
        col = -self.off[i] * amp - bulge * (shape - 0.62) - self.tilt[i] * (uw - 0.5 * (m0 + m1))
        # a column that broke off: above the break the face stands back
        zb = self.brk[i] + 0.03 * self.n(u, z, 1.6 * lam, 40, 5)
        back = ss(0, 0.012, ccap - zb) * self.brkd[i] * amp
        col = col + back
        d0, d1 = uw - m0, m1 - uw
        j = np.where(d0 < d1, i, i + 1)
        d = np.minimum(d0, d1)
        openk = 0.55 + 0.75 * self.n(self.m[j], z, 2.7, 9 * lam, 6)
        jw = self.jw[j] * np.clip(openk, 0.35, 1.3)
        groove = np.exp(-(d / jw) ** 2)
        gd = self.jd[j] * np.clip(openk, 0.25, 1.2)
        crack = np.exp(-(d / (0.55 * jw)) ** 2) * np.clip(openk, 0.2, 1)
        # lesser fractures: straight, they start and stop, and the slab beside each sits a little in or out
        for wv, k, dep, sd in ((3.1, 0.30, 0.5, 11), (1.15, 0.10, 0.2, 17)):
            wv = wv * lam
            a, b, dx, ee, ci = cells1(self._x(uw + 0.05 * wv * self.n(u, z, 5 * lam, 9 * lam, sd + 5), wv), self.seed * 101 + sd, self._p(wv))
            zc = z / (7.0 * lam) + a * 9.0
            on = ss(-0.05, 0.12, noise(ci * 3.7 + 0.5, zc, self.seed * 101 + sd + 2))
            step = _h(ci, np.floor(zc * 0.8 + b), self.seed * 101 + sd + 4)          # slabs of different length
            col = col + k * lam * ((step - 0.5) * 1.5 + dx * (b - 0.5) * 1.8)
            cg = np.exp(-(ee * wv / (0.055 * lam)) ** 2) * on
            col = col + cg * dep * lam * 0.6
            crack = np.maximum(crack, 0.8 * cg)
        # spalls and alcoves
        fresh = np.zeros_like(u)
        for (su, sz, a, b, dep) in self.sp:
            du = np.abs(u - su)
            if self.per:
                du = np.minimum(du, self.L - du)
            z0 = mix(T["zc0"], T["zr"], sz)
            rr = np.sqrt((du / a) ** 2 + (np.maximum(z - z0, 0) / b) ** 2)
            f = (1 - ss(0.94, 1.0, rr)) * ss(-1.6 * lam, 0.6 * lam, z - z0)
            col = col + f * dep * (0.75 + 0.25 * rr)
            fresh = np.maximum(fresh, f)
        shade = np.zeros_like(u)
        for (su, a, b, dep) in self.al:
            du = np.abs(u - su)
            if self.per:
                du = np.minimum(du, self.L - du)
            z0 = T["zc0"] - 0.3 * lam
            rr = np.sqrt((du / a) ** 2 + (np.maximum(z - z0, 0) / b) ** 2 * (1 + 0.15 * self.n(u, z, 3 * lam, 3 * lam, 23)))
            f = (1 - ss(0.80, 1.0, rr)) * ss(-1.2 * lam, 0.2 * lam, z - z0)
            col = col + f * dep
            shade = np.maximum(shade, f)
        # partings: a hairline shelf now and then, never right across
        pt = np.zeros_like(u)
        for k, p in enumerate(self.part):
            on = ss(-0.1, 0.2, self.n(u, k * 7.0, 9 * lam, 1.0, 29))
            dz = (ccap - p) * (T["zr"] - T["zc0"]) - 0.35 * lam * self.n(u, k, 6 * lam, 1, 31)
            pt = np.maximum(pt, np.exp(-(dz / (0.10 * lam)) ** 2) * on)
            col = col + on * 0.16 * lam * ss(-0.05, 0.05, dz / lam) * (0.4 + self.n(u, k + 3, 5 * lam, 1, 33))
        col = col + pt * 0.22 * lam
        ycap = mix(T["yc0"], T["yc1"], ccap) + col
        # thin beds under and over the sheer unit; the fractures and the panels carry on through them
        qlo = np.clip(z / T["zc0"], 0, 1)
        ylo, g0, tn0, hd0 = self._stack(self.beds_lo, qlo, u, T["y0"], T["yc0"], 41)
        ylo = ylo + 0.45 * col * ss(0.0, 1.0, qlo)
        qhi = np.clip((z - T["zr"]) / np.maximum(h - T["zr"], 0.5), 0, 1)
        yhi, g1, tn1, hd1 = self._stack(self.beds_hi, qhi, u, T["yc1"] - 0.25 * lam, T["ylip"], 51)
        yhi = yhi + col * (0.8 - 0.35 * qhi)
        lo, hi = z < T["zc0"], z > T["zr"]
        y = np.where(lo, ylo, np.where(hi, yhi, ycap)) + groove * gd * np.where(lo, 0.55, np.where(hi, 0.9, 1.0))
        crack = np.maximum(crack * np.where(lo, 0.6, 1.0), np.where(lo, g0, np.where(hi, g1, 0.55 * pt)))
        # broken faces, then grain
        rough = 1.0 - 0.5 * fresh
        y = y + rough * lam * (0.34 * facets(self._x(uw, 4.2 * lam), z / (8.5 * lam), self.seed * 101 + 60, 1.0, self._p(4.2 * lam)) * np.where(lo | hi, 0.4, 1.0)
                               + 0.12 * facets(self._x(uw, 1.5 * lam), z / (2.6 * lam), self.seed * 101 + 61, 1.0, self._p(1.5 * lam))
                               + 0.045 * facets(self._x(uw, 0.5 * lam), z / (0.62 * lam), self.seed * 101 + 62, 1.0, self._p(0.5 * lam)))
        y = y + lam * (0.05 * self.n(uw, z, 0.5 * lam, 3.5 * lam, 63, 3) + 0.022 * self.n(u, z, 0.32 * lam, 0.26 * lam, 64, 3))
        # broken lip
        y = y + 0.5 * lam * ss(0.8 * lam, 0.0, hl - z) ** 2
        bw = np.where(lo, tn0, np.where(hi, tn1 + 0.35, 0.0))
        # varnish: curtains that start at the rim, at a break or at a parting and run down
        cu = self.n(uw, z, 0.75 * lam, 34 * lam, 81, 3) + 0.55 * self.n(uw, z, 3.1 * lam, 26 * lam, 82)
        ln = 0.55 + 0.75 * self.n(uw, 0.0, 1.9 * lam, 1.0, 83, 2)
        zt = np.where(ccap < zb, np.minimum(zb, 1.0), 1.08)
        fall = 1 - ss(0.25, 1.0, (zt - ccap) / np.maximum(ln, 0.12))
        var = ss(-0.05, 0.42, cu) * fall * (1 - fresh) * np.where(lo, 0.25, np.where(hi, 0.35, 1.0)) * (1 - shade * 0.7)
        var = np.clip(var + 0.35 * ss(0.15, 0.5, self.n(uw, z, 5 * lam, 30 * lam, 84)) * (~lo) * (1 - fresh), 0, 1)
        tone = np.where(lo | hi, bw, 0.55 * self.ctone[i] + 0.7 * fresh - 0.3 * shade) + 0.25 * self.n(u, z, 5 * lam, 9 * lam, 91)
        # joint ends: every piece ends in the same open chimney, so the seam between two pieces is a shadow like any other
        e = self.endw(u)
        yn = np.where(lo, mix(T["y0"], T["yc0"], qlo), np.where(hi, mix(T["yc1"], T["ylip"], qhi), mix(T["yc0"], T["yc1"], ccap)))
        yend = yn + (1.0 + 0.5 * h / 60.0) + 0.25 * np.sin(z * 0.9) + 0.15 * np.sin(z * 2.3 + 1.0)
        over = np.maximum(0, np.maximum(-u, u - self.L)) if self.ends else 0.0
        y = mix(yend, y, e) + over * 0.8
        crack = mix(0.55, crack, e)
        # talus
        toe = T["toe"] + 1.7 * lam * self.n(u, 0.0, 13 * lam, 1.0, 95) + 0.6 * lam * self.n(u, 0.0, 4 * lam, 1.0, 96)
        cone = groove * 0
        for jx in range(self.nc + 1):
            if self.jd[jx] > 1.5 * lam:
                du = np.abs(u - self.m[jx])
                if self.per:
                    du = np.minimum(du, self.L - du)
                cone = np.maximum(cone, (1 - np.clip(du / (5.5 * lam), 0, 1)) * 2.6 * lam)
        toe = np.maximum(toe - cone * self.talus_k, TOE_END * lam) if self.ends else toe - cone * self.talus_k
        toe = mix(TOE_END, toe, ss(0.2, 6.0, np.minimum(u, self.L - u))) if self.ends else toe
        yt = toe + z / 0.70 + 0.012 / lam * z * z
        bl = np.zeros_like(u)
        bt = np.zeros_like(u)
        lam_b = min(lam, 1.4)
        pl = self.plan(u, yt) if self.plan else None
        for wv, prob, sd in ((4.2, 0.16, 101), (1.9, 0.34, 102), (0.85, 0.66, 103), (0.40, 0.85, 104)):
            wv = wv * lam_b
            if pl is not None:
                hh, bh = blocks(pl[0] / wv, pl[1] / wv, self.seed * 101 + sd, prob)
            else:
                hh, bh = blocks(self._x(u, wv), (z * 1.6) / wv, self.seed * 101 + sd, prob, self._p(wv))
            hh = hh * wv
            bt = np.where(hh > bl, (bh - 0.5) * 1.5, bt)
            bl = np.maximum(bl, hh)
        fine = fbm(pl[0] / 1.1, pl[1] / 1.1, self.seed * 101 + 110, 3) if pl is not None else fbm(self._x(u, 0.6 * lam), z / (0.4 * lam), self.seed * 101 + 110, 3)
        yt = yt - bl * 1.25 * ee_fade(e) - 0.14 * lam * fine
        ta = yt < y
        y = np.minimum(y, yt)
        dt = np.abs(yt - y)
        crack = np.where(ta, 0.0, crack)
        var = np.where(ta, 0.0, var)
        tone = np.where(ta, bt * (bl > 0.02) - 0.15, tone)
        return dict(y=y, crack=np.clip(crack, 0, 1), var=var, tone=np.clip(tone, -1, 1), talus=ta.astype(F), fresh=fresh, hl=hl, h=h)


def ee_fade(e):
    return 0.35 + 0.65 * e


# ------------------------------------------------------------------------------------------------ bake helpers
def occlusion(y, du, zrow):
    """Sky seen from each texel of the height field y[row, col] (rows upward, zrow = height of each row (2D))."""
    H, W = y.shape
    dz = np.maximum(np.gradient(zrow, axis=0), 1e-3)
    out = np.zeros_like(y)
    tot = 0.0
    for k in range(12):
        a = 2 * np.pi * (k + 0.5) / 12
        cx, cz = np.cos(a), np.sin(a)
        wt = 1.0 + 0.55 * cz
        hor = np.zeros_like(y)
        for r in (0.10, 0.22, 0.45, 0.9, 1.8, 3.6, 7.0):
            sx = int(round(cx * r / du))
            sz = int(round(cz * r / float(np.median(dz))))
            if sx == 0 and sz == 0:
                continue
            q = np.empty_like(y)
            yy = np.clip(np.arange(H) + sz, 0, H - 1)
            xx = np.clip(np.arange(W) + sx, 0, W - 1)
            q = y[yy][:, xx]
            zz = zrow[yy][:, xx]
            dist = np.sqrt((sx * du) ** 2 + (zz - zrow) ** 2) + 1e-3
            hor = np.maximum(hor, (y - q) / dist)
        out += wt * (1 - hor / np.sqrt(1 + hor * hor))
        tot += wt
    return out / tot


def pool(a, k):
    H, W = a.shape[:2]
    return a[:H // k * k, :W // k * k].reshape(H // k, k, W // k, k, *a.shape[2:]).mean((1, 3))
