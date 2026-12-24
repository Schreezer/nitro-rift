"""Solar Canyon sky, baked for the angles a driver sees (the horizon to about 30 degrees up).

  Blender -b --factory-startup --python bake_canyon_sky.py -- [width=8192] [--preview <folder>]

Writes next to this file (imported by apex_sky_materials.py):
  T_Canyon_SkyClear.exr   512 x 256, half float: the clear sky at playing strength. U = azimuth (0 .. 1 = the dome's UV0),
                          V = elevation, 90 deg at row 0, ROW_POW packs rows toward the horizon.
  T_Canyon_SkyClouds.png  width x width/4, same mapping. R = sunlit part, G = thickness (shade), B = warm / far part (haze),
                          A = opacity. Colour is mixed in the material, so the light can be tuned without a new bake.

Three decks, composed by hand instead of one noise threshold over the whole dome:
  streaks      a few very large combed sheets that converge on one point of the horizon
  altocumulus  separate patches, soft at the rim, whose cells grow from ripples at the edge to rolls in the middle
  bars         thin long banks low over the horizon
"""
import math
import os
import sys
import time

import numpy as np
import OpenImageIO as oiio

HERE = os.path.dirname(os.path.abspath(__file__))
ARGS = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
W = int(ARGS[0]) if ARGS and ARGS[0].isdigit() else 8192
H = W // 4
PREVIEW = ARGS[ARGS.index("--preview") + 1] if "--preview" in ARGS else None
SUN_U = 0.394444          # the dome's azimuth convention (sky.json); AApexEnvironment yaws the dome by it
SUN_EL = 12.0             # the theme's SunElevationDeg
ROW_POW = 1.35            # elevation = 90 * t ^ ROW_POW, t = 1 - v
D2R = math.pi / 180.0
F = np.float32
T0 = time.time()


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


# ------------------------------------------------------------------ periodic noise
NT = 1024


def band(seed, f0, f1):
    """Gaussian noise with energy around f0..f1 cycles per tile, mean 0, std 1."""
    rng = np.random.default_rng(seed)
    f = np.fft.fftfreq(NT) * NT
    fr = np.hypot(f[None, :], f[:, None])
    filt = np.exp(-(fr / f1) ** 2) * (1 - np.exp(-(fr / f0) ** 2))
    n = np.real(np.fft.ifft2(np.fft.fft2(rng.standard_normal((NT, NT))) * filt))
    return ((n - n.mean()) / n.std()).astype(F)


NOISE = [band(100 + i, 5, 11) for i in range(4)]     # about 8 features a tile


def samp(tex, x, y):
    x = x * (NT / 8.0)
    y = y * (NT / 8.0)
    x0 = np.floor(x)
    y0 = np.floor(y)
    fx = (x - x0).astype(F)
    fy = (y - y0).astype(F)
    x0 = x0.astype(np.int64) & (NT - 1)
    y0 = y0.astype(np.int64) & (NT - 1)
    x1 = (x0 + 1) & (NT - 1)
    y1 = (y0 + 1) & (NT - 1)
    t = tex.ravel()
    a = t[y0 * NT + x0]
    c = t[y1 * NT + x0]
    a = a + (t[y0 * NT + x1] - a) * fx
    c = c + (t[y1 * NT + x1] - c) * fx
    return a + (c - a) * fy


def fbm(x, y, octaves, gain=0.5, lac=2.07, seed=0):
    tot, amp, norm = 0.0, 1.0, 0.0
    for i in range(octaves):
        r = 0.7 + 1.9 * i + seed
        c, s = math.cos(r), math.sin(r)
        k = lac ** i
        tot = tot + amp * samp(NOISE[(i + seed) & 3], (x * c - y * s) * k + 3.7 * i + seed * 1.31, (x * s + y * c) * k + 9.2 * i)
        norm += amp * amp
        amp *= gain
    return tot / math.sqrt(norm)      # std about 1


# ------------------------------------------------------------------ directions (one block of rows at a time)
def grid(rows, h, w):
    t = 1.0 - (rows + 0.5) / h
    el = 90.0 * t ** ROW_POW
    u = (np.arange(w) + 0.5) / w
    az = ((u - SUN_U + 0.5) % 1.0 - 0.5) * 360.0      # degrees from the sun, -180..180
    return np.repeat(el[:, None], w, 1).astype(F), np.repeat(az[None, :], len(rows), 0).astype(F)


def plane(el, az, k):
    """Cloud deck coordinates. k > 0 flattens the perspective: a real flat deck turns every far cloud into a dash."""
    r = 1.0 / (np.sin(el * D2R) + k)
    c = np.cos(el * D2R)
    return c * np.cos(az * D2R) * r, c * np.sin(az * D2R) * r


def sun_angle(el, az):
    c = np.sin(el * D2R) * math.sin(SUN_EL * D2R) + np.cos(el * D2R) * math.cos(SUN_EL * D2R) * np.cos(az * D2R)
    return np.arccos(np.clip(c, -1, 1)) / D2R


# ------------------------------------------------------------------ clear sky
def clear_sky(el, az):
    g = sun_angle(el, az)
    aw = 0.5 - 0.5 * np.cos(az * D2R)                 # 0 toward the sun, 1 opposite
    aw = aw[..., None]
    C = lambda *c: np.array(c, F)                      # noqa: E731
    hor = C(8.6, 5.0, 2.55) * (1 - aw) ** 2 + C(4.35, 3.45, 2.75) * (1 - (1 - aw) ** 2)
    low = C(4.3, 3.0, 2.15) * (1 - aw) ** 2 + C(2.15, 2.50, 3.05) * (1 - (1 - aw) ** 2)
    mid = C(1.75, 1.9, 2.35) * (1 - aw) ** 2 + C(0.88, 1.55, 2.95) * (1 - (1 - aw) ** 2)
    top = C(0.62, 0.98, 2.15) * (1 - aw) + C(0.40, 0.92, 2.30) * aw
    zen = C(0.30, 0.55, 1.55)
    e = el
    out = hor
    for a, b, c in ((0.0, 9.0, low), (6.0, 24.0, mid), (18.0, 48.0, top), (45.0, 90.0, zen)):
        w = smooth(a, b, e)[..., None]
        out = out * (1 - w) + c * w
    # The earth's shadow and the rose belt over it, low and opposite the sun.
    belt = np.exp(-((e - 7.0) / 4.5) ** 2)[..., None] * smooth(0.55, 1.0, aw)
    out = out * (1 + belt * C(0.06, -0.02, 0.0))
    glow = C(16.0, 7.6, 2.1) * np.exp(-g / 7.0)[..., None] + C(4.2, 2.3, 0.7) * np.exp(-(g / 26.0) ** 1.5)[..., None]
    return (out + glow).astype(F)


# ------------------------------------------------------------------ clouds
# Patches of altocumulus: azimuth from the sun, elevation, half width, half height (deg), strength, cell scale, ripple angle.
PATCHES = [
    (-34, 23, 24, 8, 1.00, 1.00, 0.5), (30, 30, 20, 8, 0.80, 0.75, 0.9), (72, 19, 21, 6, 0.95, 1.25, 0.2),
    (118, 32, 26, 9, 0.75, 0.85, 1.3), (158, 20, 24, 7, 1.05, 1.1, 0.4), (-158, 36, 22, 9, 0.7, 0.8, 0.9),
    (-116, 21, 25, 7, 1.0, 1.3, 1.1), (-78, 37, 20, 9, 0.75, 0.9, 0.3), (0, 58, 40, 12, 0.6, 0.9, 0.7), (150, 62, 60, 12, 0.5, 1.0, 0.2),
]
# Low banks: azimuth, elevation, half length, half thickness (deg), tilt (deg per deg), strength.
BARS = [
    (-52, 6.6, 30, 0.75, 0.012, 1.0), (-30, 4.4, 22, 0.42, -0.010, 0.8), (22, 7.4, 17, 0.55, 0.02, 0.75), (38, 5.0, 28, 0.6, -0.008, 0.95),
    (84, 8.6, 26, 0.9, 0.014, 0.9), (104, 5.4, 22, 0.45, 0.0, 0.7), (142, 7.2, 30, 0.85, -0.012, 1.0), (176, 4.6, 24, 0.5, 0.01, 0.8),
    (-150, 9.4, 28, 0.95, 0.012, 0.85), (-122, 5.8, 24, 0.55, -0.01, 0.8), (-92, 8.0, 20, 0.6, 0.02, 0.7),
]


def adiff(a, b):
    return (a - b + 180.0) % 360.0 - 180.0


def tau_field(el, az):
    """Optical depth per deck, (streaks, altocumulus, bars)."""
    # --- streaks: combed sheets along one wind heading, so perspective fans them out from the horizon
    x, y = plane(el, az, 0.13)
    hd = 0.62                                          # heading, radians from the sun
    u = x * math.cos(hd) + y * math.sin(hd)
    v = -x * math.sin(hd) + y * math.cos(hd)
    v = v + 0.10 * fbm(u * 0.30, v * 0.30, 2, seed=1) + 0.030 * fbm(u * 0.9, v * 1.4, 3, seed=2)
    big = fbm(u * 0.16 + 4.2, v * 0.70 + 1.4, 3, 0.55, seed=0)
    comb = fbm(u * 0.42 + 0.35 * v, v * 3.6, 6, 0.66, seed=2)
    fine = fbm(u * 1.1 - 0.8 * v, v * 15.0, 4, 0.7, seed=3)
    tuft = fbm(u * 2.4, v * 3.2, 5, 0.6, seed=1)
    s = smooth(0.55, 2.8, big + 0.50 * comb + 0.20 * fine + 0.22 * tuft)
    streak = 1.05 * s ** 1.35 * smooth(6.0, 15.0, el) * (1 - 0.55 * smooth(45, 75, el))
    for a0 in (35.5, -160.0):                          # where the sheets run straight at the eye they would stand on end
        streak = streak * (1 - np.exp(-(adiff(az, a0) / 24.0) ** 4) * (1 - smooth(19, 33, el)))

    # --- altocumulus patches
    ac = np.zeros_like(el)
    hazy = np.zeros_like(el)
    ca, sa = np.cos(az * D2R), np.sin(az * D2R)        # noise round the horizon without a seam
    n1 = fbm(ca * 2.6 + el / 11.0, sa * 2.6 - el / 9.0, 5, 0.6, seed=3)
    for i, (a0, e0, wa, he, st, sc, ang) in enumerate(PATCHES):
        da = adiff(az, a0) * np.cos(el * D2R) / math.cos(e0 * D2R)
        if np.min(np.abs(el - e0)) > he * 4.0:
            continue
        d = np.hypot(da / wa, (el - e0) / he)
        m = 1.22 - d + 0.36 * n1
        sel = m > -0.1
        if not sel.any():
            continue
        ms = m[sel]
        xx, yy = plane(el[sel], az[sel], 0.42)
        k = 6.4 / sc
        cu, su = math.cos(ang), math.sin(ang)
        p, q = (xx * cu + yy * su) * k, (-xx * su + yy * cu) * k
        w1 = fbm(p * 0.22, q * 0.22, 2, seed=(i % 4))
        w2 = fbm(p * 0.22 + 7.7, q * 0.22 - 3.1, 2, seed=((i + 1) % 4))
        pw, qw = p + 0.30 * w1, q + 0.30 * w2
        # Rolls (undulatus) broken across into cells of uneven size; both spacings wander.
        roll = np.cos(2 * math.pi * (qw * 0.62 + 0.22 * w1))
        size = np.tanh(fbm(p * 0.16, q * 0.16, 2, seed=((i + 3) % 4)))
        cell = fbm(pw * (0.62), qw * 0.95, 2, 0.45, seed=((i + 2) % 4))
        big2 = fbm(pw * 0.34, qw * 0.5, 2, 0.5, seed=(i % 4))
        fluff = fbm(pw * 2.3, qw * 2.6, 5, 0.66, seed=((i + 1) % 4))
        n = 0.42 * roll * (0.6 + 0.4 * size) + (0.55 + 0.2 * size) * cell + (0.45 - 0.35 * size) * big2 + 0.21 * fluff
        edge = smooth(-0.05, 1.05, ms)                 # small thin cells at the rim, rolls that touch in the middle
        t = np.maximum(n - 0.75 + 1.05 * edge, 0.0)
        t = t / (1 + 0.45 * t)
        dens = st * (1.25 * t ** 1.35 * (0.30 + 0.70 * edge) + 0.10 * smooth(0.2, 1.1, ms))
        cur = ac[sel]
        ac[sel] = np.maximum(cur, dens)

    # --- low banks: long, thin, ragged below, tapering at both ends
    bars = np.zeros_like(el)
    r1 = fbm(ca * 4.0 + el * 0.4, sa * 4.0 - el * 0.35, 4, 0.55, seed=1)
    r2 = fbm(ca * 14.0 + el * 1.9, sa * 14.0 - el * 1.6, 5, 0.6, seed=2)
    for a0, e0, la, th, tilt, st in BARS:
        da = adiff(az, a0)
        l = np.clip(1 - np.abs(da / la) ** 2.2, 0, 1)
        c = e0 + tilt * da + 0.30 * r1
        thick = th * (0.35 + 0.65 * l) * (1 + 0.35 * r1)
        dz = (el - c) / np.maximum(thick, 0.05)
        body = np.exp(-np.abs(dz) ** np.where(dz > 0, 1.7, 2.6)) * l
        bars += st * 1.7 * np.clip(body + 0.16 * r2 * body - 0.12, 0, None) ** 1.25
    streak = streak * np.exp(-1.6 * ac)
    return streak.astype(F), ac.astype(F), bars.astype(F)


def bilinear(img, r, c):
    h, w = img.shape
    r = np.clip(r, 0, h - 1.001)
    r0 = np.floor(r).astype(np.int64)
    c0 = np.floor(c).astype(np.int64)
    fr = (r - r0).astype(F)
    fc = (c - c0).astype(F)
    t = img.ravel()
    a = t[r0 * w + c0 % w]
    a = a + (t[r0 * w + (c0 + 1) % w] - a) * fc
    b = t[(r0 + 1) * w + c0 % w]
    b = b + (t[(r0 + 1) * w + (c0 + 1) % w] - b) * fc
    return a + (b - a) * fr


def el_to_row(el, h):
    return (1.0 - np.clip(el, 0, 90) / 90.0 ** 1.0) * 0 + (1.0 - (np.clip(el, 1e-4, 90) / 90.0) ** (1 / ROW_POW)) * h - 0.5


def main():
    blk = max(64, (1 << 22) // W)
    st, ac, ba = [np.zeros((H, W), F) for _ in range(3)]
    for r in range(0, H, blk):
        rows = np.arange(r, min(H, r + blk), dtype=F)
        el, az = grid(rows, H, W)
        st[r:r + len(rows)], ac[r:r + len(rows)], ba[r:r + len(rows)] = tau_field(el, az)
    print("tau %.0f s" % (time.time() - T0))
    solid = ac + ba
    tau = solid + 0.5 * st
    lit = np.zeros((H, W), F)
    # Light reaches a cloud through its neighbours on the sun's side: march the optical depth toward the sun's azimuth and a
    # little down, in steps that widen.
    for r in range(0, H, blk):
        rows = np.arange(r, min(H, r + blk), dtype=F)
        el, az = grid(rows, H, W)
        rr = np.repeat(rows[:, None], W, 1)
        cc = np.repeat(np.arange(W, dtype=F)[None, :], len(rows), 0)
        ga = -az * np.cos(el * D2R)
        ge = SUN_EL - el
        gl = np.sqrt(ga * ga + ge * ge) + 1e-3
        ga, ge = ga / gl, ge / gl
        sh = np.zeros_like(el)
        for d, w in ((0.22, 0.5), (0.5, 0.55), (0.95, 0.5), (1.7, 0.4)):
            a2 = ga * d / np.maximum(np.cos(el * D2R), 0.2)
            sh += w * bilinear(solid, el_to_row(el + ge * d, H), cc + a2 / 360.0 * W)
        lit[r:r + len(rows)] = np.exp(-0.95 * sh)
    op = 1 - np.exp(-1.7 * tau)
    thick = 1 - np.exp(-1.1 * solid)
    warm = np.clip(st / np.maximum(tau * 2, 1e-3), 0, 1) * (op > 0.002)
    out = np.stack([lit, thick, warm, op], -1)
    print("light %.0f s" % (time.time() - T0))

    cel, caz = grid(np.arange(256, dtype=F), 256, 512)
    clear = clear_sky(cel, caz)
    if PREVIEW:
        preview(out, clear)
        return
    write(os.path.join(HERE, "T_Canyon_SkyClouds.png"), out, oiio.UINT8)
    write(os.path.join(HERE, "T_Canyon_SkyClear.exr"), clear, oiio.HALF)
    print("written %.0f s" % (time.time() - T0))


def write(path, img, fmt):
    h, w, c = img.shape
    spec = oiio.ImageSpec(w, h, c, fmt)
    if fmt == oiio.UINT8:
        spec.attribute("oiio:ColorSpace", "linear")
        spec.attribute("oiio:UnassociatedAlpha", 1)
        img = np.clip(img, 0, 1) + (np.random.default_rng(1).random((h, w, 1), F) - 0.5) / 255.0
    o = oiio.ImageOutput.create(path)
    o.open(path, spec)
    o.write_image(np.ascontiguousarray(np.clip(img, 0, None if fmt == oiio.HALF else 1).astype(F)))
    o.close()


# The material's cloud colours (keep in step with SKY_HLSL in apex_sky_materials.py).
SUN_COL = np.array([10.8, 6.3, 3.1], F)
SHADE_COL = np.array([1.48, 1.52, 1.95], F)


def compose(cl, sky, el, az):
    g = sun_angle(el, az)[..., None]
    lit, thick, warm, a = [cl[..., i:i + 1] for i in range(4)]
    fwd = np.exp(-g / 16.0)
    aw = (0.5 - 0.5 * np.cos(az * D2R))[..., None]
    sun = SUN_COL * (0.62 + 0.38 * aw) * np.array([1, 1, 1], F)
    body = SHADE_COL * (1.0 - 0.45 * thick) + sky * 0.28
    c = body + sun * lit * (0.62 - 0.25 * thick) + SUN_COL * fwd * 2.6 * lit * (1 - 0.75 * thick)
    haze = np.exp(-np.maximum(el, 0) / 5.0)[..., None] * 0.62
    c = c * (1 - haze) + sky * haze
    a = a * (1 - 0.35 * np.exp(-el / 2.5)[..., None])
    return sky * (1 - a) + c * a


def aces(x):
    x = x * 0.147 * 0.62
    m = np.clip((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0, 1)
    return np.where(m <= 0.0031308, m * 12.92, 1.055 * m ** (1 / 2.4) - 0.055)


def preview(cl, clear):
    pw, ph = 1200, 480
    hf = math.tan(48 * D2R)
    rows = []
    for a0 in (0, 45, 110, 180, -110, -50):
        x = (np.arange(pw) + 0.5) / pw * 2 - 1
        y = 1 - (np.arange(ph) + 0.5) / ph
        X, Y = np.meshgrid(x * hf, y * hf * 2 * ph / pw)
        n = np.sqrt(1 + X * X + Y * Y)
        el = np.arcsin(Y / n) / D2R
        az = np.arctan2(X, 1) / D2R + a0
        u = (az / 360.0 + SUN_U) % 1.0
        samp4 = lambda im: np.stack([bilinear(im[..., k], el_to_row(el, im.shape[0]), u * im.shape[1] - 0.5) for k in range(im.shape[2])], -1)  # noqa: E731
        rows.append(aces(compose(samp4(cl), samp4(clear), el.astype(F), ((az + 180) % 360 - 180).astype(F))))
    left = np.concatenate(rows[:3], 0)
    right = np.concatenate(rows[3:], 0)
    write(os.path.join(PREVIEW, "sky_prev.png"), np.concatenate([left, right], 1).astype(F), oiio.UINT8)


main()
