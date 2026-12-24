"""T_City_SetFacade_BC / _E: the window sheet of the bay's two set piece buildings (M_SP_Facade, 8 x 8 cells of one window each).
The kit's sheet lit three windows in four in pink, teal and blue; this one is a building at night: most windows dark, one office
floor and a half working late, a few homes, each room drawn with depth (floor, walls, ceiling lamps, curtains, furniture).

  <Blender's python> Game/SourceArt/HarborSigns/build_setfacade.py     (needs numpy and magick; same cells as T_SP_Facade_N/ORM)
"""
import os, subprocess
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__))
KIT = os.path.abspath(os.path.join(HERE, "..", "..", "..", "assets-src", "environment", "setpieces", "textures"))
N, C = 2048, 256
rng = np.random.default_rng(11)


def load(name):
    raw = subprocess.run(["magick", os.path.join(KIT, name), "-resize", "%dx%d!" % (N, N), "-depth", "8", "rgb:-"], check=True, capture_output=True).stdout
    return (np.frombuffer(raw, np.uint8).reshape(N, N, 3) / 255.0) ** 2.2


def save(name, a):
    d = (np.clip(a, 0, 1) ** (1 / 2.2) * 255 + 0.5).astype(np.uint8).tobytes()
    subprocess.run(["magick", "-size", "%dx%d" % (N, N), "-depth", "8", "rgb:-", os.path.join(HERE, name)], input=d, check=True)


X0, X1, Y0, Y1 = 21, 236, 26, 200          # glass of one cell, px (measured on the kit's sheet)
W, H = X1 - X0, Y1 - Y0
u, v = np.meshgrid((np.arange(W) + 0.5) / W, (np.arange(H) + 0.5) / H)      # v down


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def room(kind):
    """One room in single point perspective, linear colour."""
    vx, vy, k = rng.uniform(0.38, 0.62), 0.56, 0.52                         # vanishing point (eye below), back wall scale
    a, b = (u - vx), (v - vy)
    ex, ey = np.where(a > 0, 1 - vx, vx), np.where(b > 0, 1 - vy, vy)
    ra, rb = np.abs(a) / ex, np.abs(b) / ey
    r = np.maximum(np.maximum(ra, rb), k)                                   # 1 at the glass, k at the back wall
    depth = (1 / r - 1) / (1 / k - 1)                                       # 0 front .. 1 back
    back, ceil, floor_ = r <= k + 1e-6, (rb > ra) & (b < 0), (rb > ra) & (b > 0)
    if kind == "office":
        tint, wall, fl = np.array([1.0, 0.93, 0.80]), 0.42, 0.16
    elif kind == "home":
        tint, wall, fl = np.array([1.0, 0.70, 0.40]), 0.34, 0.12
    else:
        tint, wall, fl = np.array([0.62, 0.78, 1.0]), 0.07, 0.03            # television in a dark room
    lum = np.full((H, W), wall)
    side = ~back & ~ceil & ~floor_
    lum = np.where(side, wall * (0.62 + 0.25 * depth), lum)
    lum = np.where(floor_ & ~back, fl, lum)
    lum = np.where(ceil & ~back, wall * 0.75, lum)
    if kind == "office":
        across = a / np.maximum(r, 1e-3)
        lamp = (np.abs(np.mod(across * 2.6 + 0.25, 1.0) - 0.5) < 0.16) & (np.mod(depth * 2.0, 1.0) > 0.35) & (np.mod(depth * 2.0, 1.0) < 0.8)
        lum = np.where(ceil & ~back & lamp, 1.0, lum)
        lum *= 1.12 - 0.35 * v
        for _ in range(rng.integers(2, 4)):                                 # desks with screens, against the light
            x = rng.uniform(0.08, 0.8); w = rng.uniform(0.14, 0.24)
            lum = np.where((u > x) & (u < x + w) & (v > 0.80), 0.02, lum)
            lum = np.where((u > x + 0.03) & (u < x + w * 0.62) & (v > 0.69) & (v < 0.785), 0.035, lum)
    else:
        x, y = rng.uniform(0.25, 0.75), rng.uniform(0.40, 0.55) if kind == "home" else 0.70
        d2 = ((u - x) * W / H) ** 2 + (v - y) ** 2
        lum = lum * (0.35 + 1.5 * np.exp(-d2 / 0.07)) + 0.8 * np.exp(-d2 / 0.0022)
        x = rng.uniform(0.05, 0.5)                                          # shelf or sofa
        lum = np.where((u > x) & (u < x + 0.36) & (v > 0.80), lum * 0.16, lum)
        if rng.random() < 0.6:
            x = rng.uniform(0.1, 0.8)
            lum = np.where((u > x) & (u < x + 0.15) & (v > 0.40) & (v < 0.55), lum * 0.4, lum)
    img = lum[..., None] * tint
    if kind != "tv":
        cover = rng.uniform(0.10, 0.30) if kind == "home" else rng.choice([0.0, 0.0, 0.07])
        fold = 0.55 + 0.45 * np.sin(u * W / 5.2 + 1.3 * np.sin(u * 40.0))
        cur = (u < cover) | (u > 1 - cover * rng.uniform(0.5, 1.0))
        img = np.where(cur[..., None], (0.10 + 0.13 * fold)[..., None] * tint * (np.array([1.0, 0.85, 0.7]) if kind == "home" else 1.0), img)
        drop = rng.choice([0.0, 0.0, 0.28, 0.5])                             # blind part way down
        slat = 0.10 + 0.13 * (np.mod(v * H, 9.0) > 2.5)
        img = np.where((v < drop)[..., None], slat[..., None] * tint, img)
    return img * rng.uniform(0.65, 1.0)


GRID = ["........",
        ".ooooo..",
        "......h.",
        ".h..t...",
        "...oooo.",
        "h.......",
        "....h..h",
        ".t......"]
bc, em = load("T_SP_Facade_BC.png"), np.zeros((N, N, 3))
grey = bc.mean(axis=2, keepdims=True)
bc = grey * np.array([1.0, 0.98, 0.95]) * 1.25                              # the wall: plain concrete, not violet
mull = (np.abs(u - 0.5) > 0.014) & (np.abs(v - 0.18) > 0.014)               # centre post and transom
for j in range(8):
    for i in range(8):
        sl = (slice(j * C + Y0, j * C + Y1), slice(i * C + X0, i * C + X1))
        k = GRID[j][i]
        bc[sl] = np.where(mull[..., None], np.array([0.006, 0.008, 0.011]), np.array([0.03, 0.031, 0.034]))
        if k != ".":
            em[sl] = room({"o": "office", "h": "home", "t": "tv"}[k]) * mull[..., None]
        else:                                                                # a corridor lamp somewhere behind dark glass
            if rng.random() < 0.25:
                em[sl] = (0.012 * (1 - v) * mull)[..., None] * np.array([1.0, 0.75, 0.5])
save("T_City_SetFacade_BC.png", bc)
save("T_City_SetFacade_E.png", em)
print("SETFACADE", (em.max(axis=2) > 0.05).mean())
