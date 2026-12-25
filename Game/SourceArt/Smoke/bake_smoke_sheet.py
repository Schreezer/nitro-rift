"""Bake the billow texture of the tyre-smoke sheet (numpy only; any Python with numpy, for example the one inside Blender):

    /Applications/Blender.app/Contents/Resources/*/python/bin/python3* Game/SourceArt/Smoke/bake_smoke_sheet.py

  T_FX_SmokeSheet.png  tiles in both directions, linear:  RG = slope of the billows (0.5 = flat; right, up), B = billow height
                       (round tops, sharp creases), A = the broad thick and thin of the cloud.

Smoke cards have no picture of a puff on them any more: M_Apex_SmokeCard cuts this endless field out with a soft round mask, so
neighbouring cards melt into one sheet and no card can be recognised. Imported by apex_vfx_materials.py.
"""
import os
import struct
import sys
import zlib

import numpy as np

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
N = 512


def write_png(path, arr):
    h, w, _ = arr.shape
    raw = b"".join(b"\0" + arr[y].tobytes() for y in range(h))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def gradient_noise(rng, x, y, freq):
    """Perlin noise with period `freq` cells; x, y in 0..1 (any range, it wraps)."""
    ang = rng.random((freq, freq)) * 2.0 * np.pi
    gx, gy = np.cos(ang), np.sin(ang)
    px, py = x * freq, y * freq
    ix, iy = np.floor(px).astype(int), np.floor(py).astype(int)
    fx, fy = px - ix, py - iy

    def corner(ox, oy):
        a, b = (ix + ox) % freq, (iy + oy) % freq
        return gx[a, b] * (fx - ox) + gy[a, b] * (fy - oy)
    u, v = fx ** 3 * (fx * (fx * 6 - 15) + 10), fy ** 3 * (fy * (fy * 6 - 15) + 10)
    return (corner(0, 0) * (1 - u) + corner(1, 0) * u) * (1 - v) + (corner(0, 1) * (1 - u) + corner(1, 1) * u) * v


def main():
    rng = np.random.default_rng(5)
    a = (np.arange(N) + 0.5) / N
    y, x = np.meshgrid(a, a, indexing="ij")
    # Folded by a slow swirl, so the billows roll.
    for f, amp in ((2, 0.07), (5, 0.03)):
        x, y = x + amp * gradient_noise(rng, x, y, f) * 2, y + amp * gradient_noise(rng, x, y, f) * 2
    h, total, amp = np.zeros((N, N)), 0.0, 1.0
    for f in (4, 8, 17, 35):
        n = gradient_noise(rng, x, y, f) * 1.9
        h += amp * np.minimum(np.sqrt(n * n + 0.004), 1.0)          # round tops, creases between them: cauliflower
        total += amp
        amp *= 0.42
    h /= total
    h = (h - h.min()) / (h.max() - h.min())
    broad = gradient_noise(rng, x, y, 2) + 0.7 * gradient_noise(rng, x, y, 5) + 0.35 * gradient_noise(rng, x, y, 11)
    broad = np.argsort(np.argsort(broad.ravel())).reshape(N, N) / float(N * N)       # flat histogram: a threshold cuts a known share
    # Slope of a slightly blurred height: the light should model the billows, not their grain.
    s = h
    for _ in range(5):
        s = (s + np.roll(s, 1, 0) + np.roll(s, -1, 0) + np.roll(s, 1, 1) + np.roll(s, -1, 1)) / 5.0
    dx, dy = (np.roll(s, -1, 1) - np.roll(s, 1, 1)) * N * 0.5, (np.roll(s, 1, 0) - np.roll(s, -1, 0)) * N * 0.5
    k = 0.075
    nx, ny = -dx * k, -dy * k
    ln = np.sqrt(nx * nx + ny * ny + 1.0)
    img = np.stack([nx / ln * 0.5 + 0.5, ny / ln * 0.5 + 0.5, h, broad], axis=-1)
    write_png(os.path.join(OUT, "T_FX_SmokeSheet.png"), (np.clip(img, 0, 1) * 255.0 + 0.5).astype(np.uint8))
    print("slope rms", float(np.sqrt((nx ** 2).mean())), "height mean", float(h.mean()))


main()
