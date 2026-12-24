#!/usr/bin/env python3
"""Bake T_Road_WaterField.png: where water stands on NITRO RIFT's wet roads. Original, procedural. Needs numpy only.

    python3 scripts/bake_road_water.py [out.png]

One tile = 40 m along the road (X, seamless) by the full road width (Y, left edge first), the wet-mask UV of the road
ribbon (apex_world_materials.py, RIBBON_WETUV). Linear data:
  R  standing-water rank: 0 = the first spot to dry, 1 = the deepest hollow. It is a percentile, so "R > 0.88" is exactly
     the wettest 12 % of the road, and the distance above the threshold is the depth. The shoreline is wherever the
     material puts the threshold, so it moves with the rain and it is a slope, never a cut-out.
  G  shoreline noise, 6 to 60 cm: breaks the edge up at close range.
  B  metre-scale wear and damp mottling.
"""
import os
import struct
import sys
import zlib

import numpy as np

W, H = 2048, 1024          # 40 m x 19 m
LEN_M, WID_M = 40.0, 19.0
rng = np.random.default_rng(20261223)


def band(lo_m, hi_m, aspect=1.0):
    """Gaussian noise with feature sizes between lo and hi metres (stretched along the road by aspect)."""
    h2 = H * 2                                # twice the width, cropped: no wrap from the left edge to the right one
    n = np.fft.rfft2(rng.standard_normal((h2, W)))
    fx = np.fft.rfftfreq(W, LEN_M / W)[None, :] * aspect
    fy = np.fft.fftfreq(h2, WID_M / H)[:, None]
    f = np.sqrt(fx * fx + fy * fy) + 1e-9
    k = np.exp(-(f * lo_m * 0.9) ** 2) * (1.0 - np.exp(-(f * hi_m) ** 2)) / f ** 1.1
    out = np.fft.irfft2(n * k, s=(h2, W))[:H]
    return (out - out.mean()) / out.std()


def rank(a):
    order = np.argsort(a, axis=None, kind="stable")
    r = np.empty(a.size)
    r[order] = np.linspace(0.0, 1.0, a.size)
    return r.reshape(a.shape)


y = (np.arange(H) + 0.5) / H * WID_M          # metres from the left edge
edge = np.minimum(y, WID_M - y)
ruts = np.zeros(H)
for c in (3.5, 7.5, 11.5, 15.5):              # lane centres; the wheels run 0.88 m either side of them
    for o in (-0.88, 0.88):
        ruts += np.exp(-((y - c - o) / 0.42) ** 2)
gutter = np.exp(-((edge - 0.95) / 0.75) ** 2)  # the crown sheds water to the kerbs
kerb = edge < 0.45

big = band(1.7, 8.0, 1.9)
mid = band(0.5, 2.2, 1.6)
small = band(0.16, 0.6, 1.2)
rutgate = 0.5 + 0.5 * np.tanh(band(2.0, 14.0, 2.2))   # only some stretches are rutted deep enough to hold water
field = 1.05 * big + 0.42 * mid + 0.10 * small + (0.85 * ruts[:, None] * rutgate) + 1.25 * gutter[:, None]
field[kerb] = field.min()
R = rank(field)
G = rank(band(0.06, 0.45, 1.1))
B = rank(1.0 * band(1.2, 7.0, 1.8) + 0.5 * band(0.4, 1.2, 1.4))

img = np.stack([R, G, B], axis=-1)
data = (np.clip(img, 0, 1) * 255.0 + 0.5).astype(np.uint8)


def write_png(path, a):
    raw = b"".join(b"\0" + a[i].tobytes() for i in range(a.shape[0]))

    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", a.shape[1], a.shape[0], 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                                         "..", "Game", "SourceArt", "RoadWater", "T_Road_WaterField.png")
write_png(out, data)
print("wrote", os.path.normpath(out), data.shape)
