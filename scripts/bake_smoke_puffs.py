"""Bake the tyre-smoke puffs (numpy only; any Python with numpy, for example the one inside Blender):

    /Applications/Blender.app/Contents/Resources/*/python/bin/python3* scripts/bake_smoke_puffs.py

Four different puffs (rows) at four ages (columns): a torn 3D density field that thins out and opens up as it gets older.
Each cell is ray-marched once from the camera and lit from three sides, so the game can light a flat card from any
direction without a lit translucent pass:

  T_FX_SmokePuff.png   R = light from the right, G = light from above, B = light from the left (each 0..1, already
                       shadowed by the smoke in front of it), A = coverage. Linear, not sRGB.

Output: Game/SourceArt/Smoke. Imported by apex_vfx_materials.py; drawn by M_Apex_SmokeCard.
"""
import os
import struct
import sys
import zlib

import numpy as np

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(REPO, "Game", "SourceArt", "Smoke")
CELL = int(os.environ.get("CELL", 256))
DEPTH, ROWS, COLS = CELL * 3 // 8, 4, 4


def write_png(path, arr):
    h, w, _ = arr.shape
    raw = b"".join(b"\0" + arr[y].tobytes() for y in range(h))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def lattice_noise(rng, coords, freq):
    """Value noise with a quintic fade on a random periodic lattice; coords are three arrays in 0..1."""
    n = 32
    grid = rng.random((n, n, n), dtype=np.float32) * 2.0 - 1.0
    i0, f = [], []
    for c in coords:
        p = c * freq + 100.0
        i = np.floor(p).astype(np.int32)
        t = (p - i).astype(np.float32)
        i0.append(i % n)
        f.append(t * t * t * (t * (t * 6.0 - 15.0) + 10.0))
    x0, y0, z0 = i0
    x1, y1, z1 = (x0 + 1) % n, (y0 + 1) % n, (z0 + 1) % n
    fx, fy, fz = f

    def mix(a, b, t):
        return a + (b - a) * t
    return mix(mix(mix(grid[x0, y0, z0], grid[x1, y0, z0], fx), mix(grid[x0, y1, z0], grid[x1, y1, z0], fx), fy),
               mix(mix(grid[x0, y0, z1], grid[x1, y0, z1], fx), mix(grid[x0, y1, z1], grid[x1, y1, z1], fx), fy), fz)


def turned(rng, p):
    """The coordinates under a random rotation: octaves that share the lattice axes print a grid into the smoke."""
    q, _ = np.linalg.qr(rng.normal(size=(3, 3)))
    q = q.astype(np.float32)
    return tuple(q[i, 0] * p[0] + q[i, 1] * p[1] + q[i, 2] * p[2] for i in range(3))


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def puff(seed, age):
    """RGBA cell. x = right, y = down the picture, z = away from the camera."""
    rng = np.random.default_rng(seed)
    ax = (np.arange(CELL, dtype=np.float32) + 0.5) / CELL
    az = (np.arange(DEPTH, dtype=np.float32) + 0.5) / DEPTH
    x, y, z = np.meshgrid(ax, ax, az, indexing="ij")
    # The field is folded by a slow swirl first: smoke rolls, it is not a cloud of even dots.
    warp = 0.07 + 0.06 * age
    w = [lattice_noise(rng, turned(rng, (x, y, z)), 3.0) + 0.5 * lattice_noise(rng, turned(rng, (x, y, z)), 6.3) for _ in range(3)]
    p = (x + warp * w[0], y + warp * w[1], z + warp * w[2])
    billow = np.zeros_like(x)
    amp, total, freq = 1.0, 0.0, 4.3
    for _ in range(5):
        n = lattice_noise(rng, turned(rng, p), freq)
        billow += amp * (1.0 - np.abs(n) * 1.9)          # ridged: filaments with soft gaps
        total += amp
        amp *= 0.55
        freq *= 2.07
    billow /= total
    # A few lobes that drift apart with age.
    env = np.zeros_like(x)
    spread = 0.13 + 0.05 * age
    for k in range(5):
        c = 0.5 + (rng.random(3) - 0.5) * 2.0 * spread
        r = (0.23 + 0.10 * rng.random()) * (0.92 + 0.12 * age)
        d = np.sqrt((x - c[0]) ** 2 + ((y - c[1]) * 1.12) ** 2 + ((z - c[2]) * 0.9) ** 2) / r
        env = np.maximum(env, 1.0 - smooth(-0.35, 1.35, d))
    edge = np.maximum(np.maximum(np.abs(x - 0.5), np.abs(y - 0.5)), np.abs(z - 0.5)) * 2.0
    env *= 1.0 - smooth(0.72, 0.97, edge)                # never touches the border of the cell
    tear = 0.30 + 0.34 * age
    dens = np.clip(env * 1.15 + (billow - 0.60) * 1.6 - tear * 0.66, 0.0, 1.0) * smooth(0.0, 0.18, env)
    dens = dens ** 1.25 * (1.0 - 0.45 * age)
    step = 1.0 / DEPTH
    tau_v = np.cumsum(dens, axis=2) * step * 8.5
    alpha = 1.0 - np.exp(-tau_v[:, :, -1])
    seen = dens * np.exp(-(tau_v - dens * step * 8.5))
    norm = np.maximum(seen.sum(axis=2), 1e-5)
    k = 9.0 / CELL
    right = np.exp(-(np.cumsum(dens[::-1], axis=0)[::-1]) * k)
    left = np.exp(-np.cumsum(dens, axis=0) * k)
    above = np.exp(-np.cumsum(dens, axis=1) * k)
    cell = np.stack([(seen * right).sum(axis=2) / norm, (seen * above).sum(axis=2) / norm,
                     (seen * left).sum(axis=2) / norm, alpha], axis=-1)
    return cell.transpose(1, 0, 2)                        # rows = y


def main():
    os.makedirs(OUT, exist_ok=True)
    sheet = np.zeros((ROWS * CELL, COLS * CELL, 4), np.float32)
    for r in range(ROWS):
        for c in range(COLS):
            cell = puff(11 + 37 * r, c / (COLS - 1.0))
            cover = cell[..., 3]
            # Colour under empty pixels = the cell's average, so filtering never drags in black.
            avg = (cell[..., :3] * cover[..., None]).sum(axis=(0, 1)) / max(cover.sum(), 1e-4)
            t = np.clip(cover * 20.0, 0.0, 1.0)[..., None]
            cell[..., :3] = cell[..., :3] * t + avg * (1.0 - t)
            sheet[r * CELL:(r + 1) * CELL, c * CELL:(c + 1) * CELL] = cell
            print("puff", r, "age", c, "peak", round(float(cover.max()), 3), "mean", round(float(cover.mean()), 3), flush=True)
    write_png(os.path.join(OUT, "T_FX_SmokePuff.png"), (np.clip(sheet, 0, 1) * 255.0 + 0.5).astype(np.uint8))


main()
