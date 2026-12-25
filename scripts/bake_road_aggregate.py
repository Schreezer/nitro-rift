#!/usr/bin/env python3
"""Bake T_Road_Aggregate.png: the stones of NITRO RIFT's asphalt, one square metre. Original, procedural. Needs numpy only.

    python3 scripts/bake_road_aggregate.py [out.png]

1024 px = 1 m, seamless both ways. Dense-graded asphalt: crushed stone of 6 to 14 mm bedded in dark mortar with 2 mm grit between.
Linear data, read by M_Apex_Road (apex_world_materials.py, RIBBON_BASE / RIBBON_NORMAL):
  R, G  surface normal x (along the road), y (across), 0.5 = flat
  B     brightness of the stone or mortar, 0.5 = the average of the sheet
  A     height, 0 = bottom of the pores, 1 = the top of the proudest stone. Rain fills the sheet from the bottom.
"""
import os
import struct
import sys
import zlib

import numpy as np

N = 1024
rng = np.random.default_rng(20261224)


def voronoi(cells, jitter):
    """Tileable Worley noise: distance to the nearest and second nearest seed (in cells) and the nearest seed's id."""
    pts = rng.uniform(-0.5 * jitter, 0.5 * jitter, (cells, cells, 2)) + 0.5
    size = rng.uniform(0.0, 0.34, (cells, cells))            # bigger stones push their neighbours' edges away
    y, x = np.mgrid[0:N, 0:N].astype(np.float32) / N * cells
    cx, cy = np.floor(x).astype(int), np.floor(y).astype(int)
    f1 = np.full((N, N), 9.0, np.float32)
    f2 = np.full((N, N), 9.0, np.float32)
    idx = np.zeros((N, N), int)
    ox = np.zeros((N, N), np.float32)
    oy = np.zeros((N, N), np.float32)
    for j in range(-2, 3):
        for i in range(-2, 3):
            gx, gy = (cx + i) % cells, (cy + j) % cells
            dx = x - (cx + i + pts[gy, gx, 0])
            dy = y - (cy + j + pts[gy, gx, 1])
            d = np.maximum(np.abs(dx * 0.92 + dy * 0.39), np.abs(dy * 0.92 - dx * 0.39)) * 0.45 + np.hypot(dx, dy) * 0.6 - size[gy, gx]
            near = d < f1
            f2 = np.where(near, f1, np.minimum(f2, d))
            f1 = np.where(near, d, f1)
            idx = np.where(near, gy * cells + gx, idx)
            ox = np.where(near, dx, ox)
            oy = np.where(near, dy, oy)
    return f1, f2, idx, ox, oy


def blur(a, px):
    f = np.fft.fft2(a)
    k = np.fft.fftfreq(N)
    g = np.exp(-2.0 * (np.pi * px) ** 2 * (k[None, :] ** 2 + k[:, None] ** 2))
    return np.real(np.fft.ifft2(f * g))


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


C = 92                                                       # 92 stones to the metre: 11 mm on average
f1, f2, sid, ox, oy = voronoi(C, 0.85)
edge = f2 - f1
n = C * C
proud = rng.beta(2.2, 2.0, n)[sid]                           # how far each stone stands out; the lowest drown in mortar
tone = np.exp(rng.normal(0.0, 0.42, n))[sid]
pale = (rng.uniform(size=n) < 0.05)[sid]                     # a few quartz-white ones catch the lamps
tiltx, tilty = rng.normal(0.0, 0.16, n)[sid], rng.normal(0.0, 0.16, n)[sid]
face = smooth(0.02, 0.30, edge)                              # rounded shoulder, worn flat on top
stone = face * (0.35 + 0.65 * proud) + (tiltx * ox + tilty * oy) * face
gf1, gf2, gid, _, _ = voronoi(330, 0.9)                      # 3 mm grit in the mortar
grit = smooth(0.0, 0.5, gf2 - gf1) * 0.16 * (0.4 + 0.6 * rng.uniform(size=330 * 330)[gid])
bed = 0.30 + 0.05 * np.clip(blur(rng.standard_normal((N, N)), 22.0) * 60.0, -1.5, 1.5)
h = np.maximum(stone, bed + grit)
is_stone = smooth(-0.02, 0.05, stone - bed - grit)
h = blur(h, 0.8)
h = (h - h.min()) / (h.max() - h.min())

s = 0.0062 * N                                               # relief: a proud stone stands some 3 mm over the mortar
gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * 0.5 * s
gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * 0.5 * s
inv = 1.0 / np.sqrt(gx * gx + gy * gy + 1.0)
nx, ny = -gx * inv, -gy * inv

lum = is_stone * np.where(pale, 2.4, tone) + (1.0 - is_stone) * (0.62 + 0.5 * grit)
lum = blur(lum, 0.6)
lum = lum / lum.mean()
out = np.stack([nx * 0.5 + 0.5, ny * 0.5 + 0.5, np.clip(lum * 0.5, 0.0, 1.0), h], -1)
img = np.clip(out * 255.0 + 0.5, 0, 255).astype(np.uint8)


def png(path, a):
    raw = np.concatenate([np.zeros((a.shape[0], 1), np.uint8), a.reshape(a.shape[0], -1)], 1).tobytes()

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", a.shape[1], a.shape[0], 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                                                          "Game", "SourceArt", "RoadWater", "T_Road_Aggregate.png")
png(path, img)
print(path, "normal rms", float(np.sqrt((nx * nx + ny * ny).mean())), "height quantiles", np.quantile(h, [0.1, 0.3, 0.5, 0.7, 0.9]).round(2),
      "stone share", float(is_stone.mean()))
