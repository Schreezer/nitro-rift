"""Desert floor textures for the Solar Canyon terrain (M_Canyon_TerrainMaster, apex_canyon_materials.py).

  Blender -b --factory-startup --python bake_canyon_ground.py -- [--preview <folder>]

Writes next to this file:
  T_CanyonG_Gravel_BC / _N   3.2 m tile: pebbles and chips packed in silt, straw between them
  T_CanyonG_Soil_BC / _N     4.0 m tile: dry crust with hairline cracks, grit, a few stones, straw
     _BC = colour (sRGB) + height in alpha; _N = normal XY (UE green down), cavity in B, roughness in A
  T_CanyonG_Scrub_M          64 m tile, world aligned: R = plant and stone footprints, G = their contact and sun shadows
     (the sun never moves, so the long shadow is baked the way the light travels), both scaled by each spot's rank so a
     density threshold thins them out one by one; BA = slope of the ground's small swells
and Source/NeonApex/Private/ApexCanyonKitScatter.inl: the same spots, so the kit stands real plants and stones on them.
"""
import math
import os
import sys

import numpy as np
import OpenImageIO as oiio

HERE = os.path.dirname(os.path.abspath(__file__))
INL = os.path.normpath(os.path.join(HERE, "..", "..", "Source", "NeonApex", "Private", "ApexCanyonKitScatter.inl"))
ARGS = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
PREVIEW = ARGS[ARGS.index("--preview") + 1] if "--preview" in ARGS else None
SUN_TRAVEL_DEG = 28.0       # theme SunAzimuthDeg: the way the light travels, UE yaw
SUN_EL_DEG = 12.0
N = 2048
F = np.float32


def lin(h):
    c = np.array([int(h[i:i + 2], 16) / 255 for i in (1, 3, 5)], F)
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4).astype(F)


def srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - 0.055)


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def band(seed, f0, f1, n=N, power=0.0):
    rng = np.random.default_rng(seed)
    f = np.fft.fftfreq(n) * n
    r = np.hypot(f[None, :], f[:, None])
    filt = np.exp(-(r / f1) ** 2) * (1 - np.exp(-(r / f0) ** 2)) * np.maximum(r, 1) ** power
    x = np.real(np.fft.ifft2(np.fft.fft2(rng.standard_normal((n, n))) * filt))
    return ((x - x.mean()) / x.std()).astype(F)


def blur(img, s):
    n = img.shape[0]
    f = np.fft.fftfreq(n)
    g = np.exp(-2 * (math.pi * s) ** 2 * (f[None, :] ** 2 + f[:, None] ** 2))
    if img.ndim == 3:
        return np.stack([blur(img[..., k], s) for k in range(img.shape[2])], -1)
    return np.real(np.fft.ifft2(np.fft.fft2(img) * g)).astype(F)


def warp(img, dx, dy):
    n = img.shape[0]
    y, x = np.mgrid[0:n, 0:n]
    return img[(y + np.rint(dy).astype(int)) % n, (x + np.rint(dx).astype(int)) % n]


class Ground(object):
    def __init__(self, seed, tile_cm):
        self.rng = np.random.default_rng(seed)
        self.px = N / tile_cm             # pixels per cm
        self.h = np.zeros((N, N), F)      # height, cm
        self.c = np.zeros((N, N, 3), F)
        self.r = np.full((N, N), 0.93, F)

    def window(self, x, y, rad):
        k = int(math.ceil(rad)) + 1
        xi, yi = int(math.floor(x)), int(math.floor(y))
        o = np.arange(-k, k + 1)
        yy, xx = np.meshgrid(o - (y - yi), o - (x - xi), indexing="ij")
        return np.ix_((yi + o) % N, (xi + o) % N), xx.astype(F), yy.astype(F)

    def stone(self, x, y, rad_cm, colour, bury=0.35, flat=0.55):
        """A chipped stone: the intersection of a dome with a few random planes, stamped where it stands above the ground."""
        g = self.rng
        rad = rad_cm * self.px
        ix, xx, yy = self.window(x, y, rad * 1.45)
        a = g.uniform(0, math.pi)
        asp = g.uniform(0.62, 1.0)
        u = (xx * math.cos(a) + yy * math.sin(a)) / rad
        v = (-xx * math.sin(a) + yy * math.cos(a)) / (rad * asp)
        z = 1.0 - (u * u + v * v)
        for _ in range(g.integers(4, 8)):         # chipped sides
            t = g.uniform(0, 2 * math.pi)
            z = np.minimum(z, (g.uniform(0.62, 1.0) - (u * math.cos(t) + v * math.sin(t))) * g.uniform(1.6, 3.2))
        t, s = g.uniform(0, 2 * math.pi), g.uniform(0.0, 0.30)
        top = 0.62 + s * (u * math.cos(t) + v * math.sin(t))
        z = np.minimum(z, top)
        base = float(self.h[int(y) % N, int(x) % N])
        zc = base + (z - bury) * rad_cm * flat
        cur = self.h[ix]
        m = (z > bury) & (zc > cur)
        if not m.any():
            return
        shade = 0.86 + 0.22 * np.clip(z / 0.7, 0, 1) + 0.05 * g.standard_normal(z.shape).astype(F)
        self.h[ix] = np.where(m, zc, cur)
        self.c[ix] = np.where(m[..., None], colour * shade[..., None], self.c[ix])
        self.r[ix] = np.where(m, 0.72, self.r[ix])

    def straw(self, x, y, length_cm, a, colour, w_px=1.1, lift=0.25):
        g = self.rng
        n = max(6, int(length_cm * self.px / 1.2))
        t = np.linspace(0, 1, n)
        bend = g.uniform(-0.9, 0.9)
        ang = a + bend * t
        xs = x + np.cumsum(np.cos(ang)) * length_cm * self.px / n
        ys = y + np.cumsum(np.sin(ang)) * length_cm * self.px / n
        wd = max(1, int(round(w_px)))
        for k in range(wd):
            xi = np.rint(xs - np.sin(ang) * k).astype(int) % N
            yi = np.rint(ys + np.cos(ang) * k).astype(int) % N
            f = (0.8 + 0.35 * g.random(n))[:, None]
            self.c[yi, xi] = colour * f
            self.h[yi, xi] = np.maximum(self.h[yi, xi], blur_cache["soil"][yi, xi] + lift)
            self.r[yi, xi] = 0.8


blur_cache = {}
STONES = [lin(c) for c in ("#8E6E55", "#A07C5E", "#7A5B48", "#93806E", "#B59A7C", "#6A4A3C", "#9C6A4C", "#AFA08E", "#5E463C", "#84503A")]
STRAW = [lin(c) for c in ("#C2A773", "#A88C5A", "#D2BB8B", "#8B7148")]


def finish(name, g, contrast=1.0):
    h = g.h
    lo = h - blur(h, 60)                              # nothing larger than about 40 cm may repeat with the tile
    cav = np.clip(1 + 1.05 * (h - blur(h, 3.5)) / 0.9, 0.35, 1.25) * np.clip(1 + 0.75 * (h - blur(h, 12)) / 1.8, 0.5, 1.2)
    c = g.c * np.clip(cav, 0.28, 1.25)[..., None]
    mean = c.mean((0, 1))
    c = c / np.maximum(blur(c, 110) / mean, 0.4)      # flat at tile scale
    s = 0.5 * g.px
    dx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * s
    dy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * s
    k = 1.0 / np.sqrt(1 + dx * dx + dy * dy)
    ha = np.clip(0.42 + lo / 4.4, 0, 1)
    bc = np.dstack([srgb(np.clip(c * contrast, 0, 1)), ha])
    nn = np.dstack([0.5 - 0.5 * dx * k, 0.5 - 0.5 * dy * k, np.clip(cav * 0.72, 0, 1), g.r])
    write(os.path.join(HERE, name + "_BC.png"), bc, True)
    write(os.path.join(HERE, name + "_N.png"), nn, False)
    print(name, "mean albedo", c.mean((0, 1)).round(3), "height", float(h.min()), float(h.max()))
    if PREVIEW:
        L = np.array([-0.80, -0.45, 0.42])
        L /= np.linalg.norm(L)
        nl = np.clip((-dx * L[0] - dy * L[1] + L[2]) * k, 0, 1)
        img = c * (nl[..., None] * np.array([3.0, 2.1, 1.3]) + np.array([0.42, 0.5, 0.62]) * cav[..., None])
        write(os.path.join(PREVIEW, name + "_lit.png"), np.dstack([srgb(img), np.ones((N, N))]), True)


def write(path, img, colour):
    spec = oiio.ImageSpec(img.shape[1], img.shape[0], img.shape[2], oiio.UINT8)
    spec.attribute("oiio:UnassociatedAlpha", 1)
    spec.attribute("oiio:ColorSpace", "sRGB" if colour else "linear")
    o = oiio.ImageOutput.create(path)
    o.open(path, spec)
    o.write_image(np.ascontiguousarray(np.clip(img, 0, 1).astype(F)))
    o.close()


def soil_base(g, seed, col_a, col_b):
    fine = band(seed, 60, 420, power=-0.4)
    grain = band(seed + 1, 300, 900)
    broad = band(seed + 2, 4, 26, power=-0.5)
    g.h = (0.10 * fine + 0.05 * grain + 0.34 * broad).astype(F)
    m = np.clip(0.5 + 0.22 * broad + 0.10 * fine, 0, 1)[..., None]
    g.c = (col_a * (1 - m) + col_b * m) * (1 + 0.10 * grain + 0.06 * fine)[..., None]


def scatter(g, count, r0, r1, power, bury, flat, clump=None):
    xs, ys = g.rng.random(count) * N, g.rng.random(count) * N
    rad = r0 * (1 - g.rng.random(count) * (1 - (r1 / r0) ** (-power))) ** (-1.0 / power)
    order = np.argsort(rad) if bury > 0.5 else np.argsort(-rad)
    for i in order:
        if clump is not None and clump[int(ys[i]), int(xs[i])] < g.rng.random():
            continue
        col = STONES[g.rng.integers(len(STONES))] * g.rng.uniform(0.75, 1.2)
        g.stone(xs[i], ys[i], rad[i], col, bury + g.rng.uniform(-0.08, 0.10), flat * g.rng.uniform(0.75, 1.2))


def straws(g, count, lo, hi):
    blur_cache["soil"] = blur(g.h, 5)
    mask = np.clip(0.45 + 0.5 * band(int(g.rng.integers(1 << 30)), 3, 14), 0, 1)
    for _ in range(count):
        x, y = g.rng.random(2) * N
        if mask[int(y), int(x)] < g.rng.random():
            continue
        g.straw(x, y, g.rng.uniform(lo, hi), g.rng.uniform(0, 2 * math.pi), STRAW[g.rng.integers(4)] * g.rng.uniform(0.7, 1.05), g.rng.uniform(1.0, 2.6))


def cracks(seed, cells):
    """Distance to the borders of a jittered cell pattern (periodic): 0 on a crack."""
    rng = np.random.default_rng(seed)
    pts = rng.random((cells, cells, 2)).astype(F)
    yy, xx = np.mgrid[0:N, 0:N].astype(F) * (cells / N)
    wx, wy = 0.16 * band(seed + 5, 5, 60, power=-0.3), 0.16 * band(seed + 6, 5, 60, power=-0.3)
    xx, yy = xx + wx, yy + wy
    cx, cy = np.floor(xx).astype(int), np.floor(yy).astype(int)
    d1 = np.full((N, N), 9.0, F)
    d2 = np.full((N, N), 9.0, F)
    for oy in (-1, 0, 1):
        for ox in (-1, 0, 1):
            p = pts[(cy + oy) % cells, (cx + ox) % cells]
            d = np.hypot(cx + ox + p[..., 0] - xx, cy + oy + p[..., 1] - yy)
            near = d < d1
            d2 = np.where(near, d1, np.minimum(d2, d))
            d1 = np.where(near, d, d1)
    return d2 - d1


def gravel():
    g = Ground(11, 320.0)
    soil_base(g, 31, lin("#8F6A4C"), lin("#A88460"))
    cl = np.clip(0.62 + 0.30 * band(77, 3, 16), 0.12, 1)
    scatter(g, 15000, 0.35, 1.1, 2.2, 0.30, 0.75, cl)
    scatter(g, 15000, 0.9, 2.6, 1.7, 0.30, 0.62, cl)
    scatter(g, 1300, 2.2, 6.0, 1.9, 0.34, 0.55, cl)
    dust = smooth(-0.2, 1.6, band(91, 6, 40)) * 0.5                 # silt washed over part of it
    g.c = g.c * (1 - dust[..., None]) + dust[..., None] * lin("#A07D5B")
    straws(g, 2600, 6, 20)
    finish("T_CanyonG_Gravel", g)


def soil():
    g = Ground(23, 400.0)
    soil_base(g, 51, lin("#96704E"), lin("#B08A62"))
    for cells, amp, seed in ((26, 0.75, 5), (61, 0.35, 9)):
        d = cracks(seed, cells)
        patch = smooth(-0.1, 1.0, band(seed + 40, 2, 9))
        k = np.exp(-(d / 0.055) ** 2) * patch
        g.h -= amp * k * 1.1
        g.h += 0.10 * smooth(0.0, 0.3, d) * patch                   # plates curl up a little
        g.c *= (1 - 0.62 * k)[..., None]
    cl = np.clip(0.35 + 0.33 * band(78, 3, 14), 0.02, 1)
    scatter(g, 9000, 0.25, 0.9, 2.4, 0.34, 0.7, cl)
    scatter(g, 900, 0.8, 2.6, 2.2, 0.36, 0.6, cl)
    straws(g, 3200, 7, 24)
    finish("T_CanyonG_Soil", g)


# ------------------------------------------------------------------ the 64 m scatter tile
TILE_M = 64.0


def scrub():
    rng = np.random.default_rng(404)
    px = N / TILE_M
    spots = []      # x, y (m), radius (m), height (m), kind, rank

    # Plants keep their distance from their own kind (roots), so jittered best-candidate, not white noise.
    def add(kind, count, r0, r1, h0, h1, gap, near=None):
        got = 0
        for _ in range(count * 30):
            if got >= count:
                break
            if near is not None and rng.random() < near[1]:
                b = spots[rng.integers(len(spots))]
                a, d = rng.uniform(0, 2 * math.pi), b[2] + rng.uniform(0.1, 1.3)
                x, y = (b[0] + math.cos(a) * d) % TILE_M, (b[1] + math.sin(a) * d) % TILE_M
            else:
                x, y = rng.random(2) * TILE_M
            r = r0 + (r1 - r0) * rng.random() ** 1.6
            ok = True
            for s in spots:
                dx = abs(s[0] - x)
                dy = abs(s[1] - y)
                dx, dy = min(dx, TILE_M - dx), min(dy, TILE_M - dy)
                if dx * dx + dy * dy < ((s[2] + r) * gap) ** 2:
                    ok = False
                    break
            if ok:
                spots.append((x, y, r, h0 + (h1 - h0) * rng.random(), kind, 0.0))
                got += 1

    add(1, 95, 0.40, 0.75, 0.55, 0.95, 1.5)                 # sage and creosote
    add(2, 260, 0.10, 0.36, 0.0, 0.0, 1.05, (True, 0.30))   # stones
    add(0, 1150, 0.15, 0.34, 0.26, 0.52, 0.85, (True, 0.34))  # dry grass
    order = rng.permutation(len(spots))
    ranks = np.empty(len(spots))
    ranks[order] = (np.arange(len(spots)) + 0.5) / len(spots)
    spots = [(s[0], s[1], s[2], s[3] if s[4] != 2 else s[2] * 0.75, s[4], ranks[i]) for i, s in enumerate(spots)]
    print("scrub", len(spots))
    foot = np.zeros((N, N), F)
    shad = np.zeros((N, N), F)
    n1 = band(3, 60, 500)
    ta = math.radians(SUN_TRAVEL_DEG)
    long_ = 1 / math.tan(math.radians(SUN_EL_DEG))

    def stamp(dst, x, y, rad, fn):
        k = int(rad * px) + 3
        xi, yi = int(x * px), int(y * px)
        o = np.arange(-k, k + 1)
        yy, xx = np.meshgrid((o + yi + 0.5) / px - y, (o + xi + 0.5) / px - x, indexing="ij")
        ix = np.ix_((yi + o) % N, (xi + o) % N)
        dst[ix] = np.maximum(dst[ix], fn(xx, yy, n1[ix]))

    for x, y, r, h, kind, rank in spots:
        v = 0.25 + 0.75 * rank
        # A litter skirt under the plant, ragged at the rim.
        stamp(foot, x, y, r * 1.7, lambda a, b, n: v * smooth(1.45, 0.55, np.hypot(a, b) / r + 0.14 * n).astype(F))
        length = h * long_ * (0.80 if kind != 2 else 0.9)

        def sh(a, b, n):
            u = a * math.cos(ta) + b * math.sin(ta)
            w = -a * math.sin(ta) + b * math.cos(ta)
            t = np.clip(u / max(length, 0.05), 0, 1)
            halfw = r * (0.95 - 0.55 * t) + 0.02
            body = smooth(1.25, 0.55, np.abs(w) / halfw + (0.20 if kind != 2 else 0.04) * n * (0.4 + t)) * smooth(-r * 0.5, 0.0, u) * (1 - smooth(0.55, 1.0, t))
            core = smooth(1.55, 0.7, np.hypot(a, b) / r)
            return (v * np.maximum(body * (0.95 - 0.35 * t), core)).astype(F)
        stamp(shad, x, y, max(length, r * 1.7) + r, sh)
    shad = np.clip(shad, 0, 1)
    sw = band(21, 3, 14, power=-1.0) + 0.35 * band(22, 14, 50, power=-1.0)
    sx = (np.roll(sw, -1, 1) - np.roll(sw, 1, 1))
    sy = (np.roll(sw, -1, 0) - np.roll(sw, 1, 0))
    q = 0.5 / (3.2 * max(sx.std(), sy.std()))
    write(os.path.join(HERE, "T_CanyonG_Scrub_M.png"), np.dstack([foot, shad, 0.5 - q * sx, 0.5 - q * sy]), False)
    print("coverage foot %.3f shadow %.3f" % ((foot > 0.2).mean(), (shad > 0.2).mean()))
    with open(INL, "w") as fh:
        fh.write("// Generated by SourceArt/CanyonGround/bake_canyon_ground.py together with T_CanyonG_Scrub_M: do not edit.\n"
                 "// One 64 m world-aligned tile of desert growth: x, y, radius, height (cm), kind (0 grass, 1 bush, 2 stone), rank (0..255).\n"
                 "struct FCanyonSpot { uint16 X; uint16 Y; uint8 R; uint8 H; uint8 Kind; uint8 Rank; };\n"
                 "static const FCanyonSpot GCanyonSpots[] = {\n")
        for i in range(0, len(spots), 8):
            fh.write("\t" + " ".join("{ %d, %d, %d, %d, %d, %d }," % (int(s[0] * 100), int(s[1] * 100), int(s[2] * 100), int(s[3] * 100), s[4], int(s[5] * 255))
                                      for s in spots[i:i + 8]) + "\n")
        fh.write("};\n")
    if PREVIEW:
        write(os.path.join(PREVIEW, "scrub.png"), np.dstack([foot, shad, 0.5 - q * sx, np.ones((N, N))]), False)


if "--only" not in ARGS or "gravel" in ARGS:
    gravel()
if "--only" not in ARGS or "soil" in ARGS:
    soil()
if "--only" not in ARGS or "scrub" in ARGS:
    scrub()
