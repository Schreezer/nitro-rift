"""Close-up surface detail shared by the metals, stone and leather of the game (apex_cinematic_materials.py). Original, made of noise.

  T_Surf_Metal.png    R  height of fine scratches and dents (0.5 = the untouched face)      1024 px = 40 cm
                      G  how rubbed or smeared the face is: hand marks, wiping, dried water (0 polished .. 1 dull)
                      B  how deep a scratch went (bright bare metal at its bottom)
  T_Surf_Stone.png    R  height of grit and pits   G  dust and wear, large   B  pits only (dark, hold water)      1024 px = 120 cm
  T_Surf_Leather.png  R  height of the grain: rounded cells between creases   G  shine of the worn tops   B  crease depth   1024 px = 12 cm
All tile in both directions. Run: python3 build_detail.py   (numpy, scipy, pillow)
"""
import os

import numpy as np
from PIL import Image
from scipy import ndimage as nd
from scipy.spatial import cKDTree

N = 1024
HERE = os.path.dirname(os.path.abspath(__file__))


def noise(rng, beta, lo=1.0, hi=None):
    """Tileable noise with a power spectrum f^-beta between lo and hi cycles per tile, mean 0, deviation 1."""
    f = np.fft.fftfreq(N) * N
    r = np.hypot(*np.meshgrid(f, f))
    amp = np.where(r >= lo, np.maximum(r, 1.0) ** (-beta / 2.0), 0.0)
    if hi:
        amp *= np.exp(-(r / hi) ** 2)
    img = np.fft.ifft2(np.fft.fft2(rng.standard_normal((N, N))) * amp).real
    return (img - img.mean()) / img.std()


def unit(a, lo=1.0, hi=99.0):
    p, q = np.percentile(a, (lo, hi))
    return np.clip((a - p) / (q - p), 0.0, 1.0)


def scratches(rng, count, length, width, spread, base_angle=0.0):
    """Hairlines: slightly bent, thin at both ends. Returns their depth, 0..1."""
    out = np.zeros((N, N))
    for _ in range(count):
        a = base_angle + rng.normal(0.0, spread)
        L = length * rng.lognormal(0.0, 0.6)
        n = max(int(L * 2.0), 8)
        t = np.linspace(-0.5, 0.5, n)
        bend = rng.normal(0.0, 0.10)
        x = rng.uniform(0, N) + L * (t * np.cos(a) - bend * t * t * np.sin(a))
        y = rng.uniform(0, N) + L * (t * np.sin(a) + bend * t * t * np.cos(a))
        depth = rng.uniform(0.25, 1.0) * np.clip((0.5 - np.abs(t)) * 5.0, 0.0, 1.0)
        fx, fy = x - np.floor(x), y - np.floor(y)
        ix, iy = np.floor(x).astype(int), np.floor(y).astype(int)
        for dx, wx in ((0, 1.0 - fx), (1, fx)):
            for dy, wy in ((0, 1.0 - fy), (1, fy)):
                np.maximum.at(out, ((iy + dy) % N, (ix + dx) % N), depth * wx * wy)
    out = nd.gaussian_filter(out, width, mode="wrap")
    return np.clip(out / np.percentile(out[out > 1e-4], 99.0), 0.0, 1.0)


def save(name, *channels):
    img = np.stack([np.clip(c * 255.0 + 0.5, 0, 255).astype(np.uint8) for c in channels], axis=-1)
    Image.fromarray(img).save(os.path.join(HERE, name + ".png"), optimize=True)


def metal():
    rng = np.random.default_rng(71)
    wipe = scratches(rng, 900, 260.0, 0.55, 0.22, 0.35)          # polishing cloth: long, faint, one way
    use = scratches(rng, 260, 120.0, 0.75, 3.0)                  # keys, straps, stones: any way
    deep = scratches(rng, 34, 170.0, 1.0, 3.0)
    dents = unit(noise(rng, 2.6, 5.0, 40.0)) - 0.5
    height = 0.5 - 0.13 * wipe - 0.26 * use - 0.36 * deep + 0.10 * dents
    smear = 0.55 * unit(noise(rng, 2.4, 2.0)) + 0.30 * unit(nd.gaussian_filter(noise(rng, 1.0, 6.0), (2.0, 26.0), mode="wrap")) + 0.15 * wipe
    save("T_Surf_Metal", height, unit(smear), np.clip(deep + 0.45 * use, 0.0, 1.0))


def stone():
    rng = np.random.default_rng(72)
    grit = noise(rng, 0.7, 30.0, 330.0)
    lumps = noise(rng, 2.0, 8.0, 90.0)
    p = noise(rng, 1.4, 22.0, 150.0)
    pits = np.clip((p - 1.35) / 0.9, 0.0, 1.0)
    height = unit(0.50 * grit + 0.55 * lumps) * 0.75 + 0.25 - 0.55 * pits
    save("T_Surf_Stone", np.clip(height, 0.0, 1.0), unit(noise(rng, 2.8, 1.0)), pits)


def leather():
    rng = np.random.default_rng(73)
    cells = 62                                                   # pebbles about 2 mm across
    g = (np.stack(np.meshgrid(np.arange(cells), np.arange(cells)), -1).reshape(-1, 2) + 0.5 + rng.uniform(-0.46, 0.46, (cells * cells, 2))) / cells * N
    tile = np.concatenate([g + np.array((i, j)) * N for i in (-1, 0, 1) for j in (-1, 0, 1)])
    yy, xx = np.mgrid[0:N, 0:N]
    warp = 5.0
    px = xx + warp * noise(rng, 2.0, 6.0, 60.0)
    py = yy + warp * noise(rng, 2.0, 6.0, 60.0)
    d, _ = cKDTree(tile).query(np.stack([px.ravel(), py.ravel()], -1), k=2)
    edge = (d[:, 1] - d[:, 0]).reshape(N, N)
    dome = 1.0 - np.exp(-edge / 4.2)                             # rounded top, narrow crease
    folds = np.exp(-np.abs(noise(rng, 2.6, 2.0, 14.0)) * 9.0)     # the long soft wrinkles of a seat
    pores = np.clip(noise(rng, 0.6, 120.0, 400.0) - 1.6, 0.0, 1.0)
    height = np.clip(0.92 * dome - 0.24 * folds - 0.25 * pores + 0.06, 0.0, 1.0)
    save("T_Surf_Leather", nd.gaussian_filter(height, 0.7, mode="wrap"), unit(noise(rng, 2.6, 1.0)) * (0.35 + 0.65 * dome), 1.0 - dome)


if __name__ == "__main__":
    metal()
    stone()
    leather()
