"""gaps.json (find_gaps.py) -> T_CarGaps.png: for every car, how far each point of its skin is from the nearest shut line.

R = distance / 6 cm, G B = cos and sin of twice the angle of the direction across the line (so a direction and its opposite are one).
A = signed coachwork coverage, centred on 128 (see coachwork.py).
One cell of 592 x 256 texels per car, 1 texel = 1 cm: top view (x, |y|), side view (x, z), rear and front view (|y|, z).
CELLS and the rectangles are read by apex_car_materials.py (GAP_HLSL has the same numbers).   python3 bake_gaps.py
"""
import json, os
import numpy as np
from PIL import Image
from coachwork import coverage
HERE = os.path.dirname(os.path.abspath(__file__))
W, H, CW, CH, REACH = 2048, 1024, 592, 256, 6.0
#         origin in cell, size, plane axes, first coordinate, which normals
RECTS = {"top": ((0, 0), (480, 110), (0, 1), (-240.0, 0.0), 2, 0), "side": ((0, 110), (480, 144), (0, 2), (-240.0, 0.0), 1, 0),
         "rear": ((480, 0), (110, 110), (1, 2), (0.0, 35.0), 0, -1), "front": ((480, 110), (110, 110), (1, 2), (0.0, 35.0), 0, 1)}


def field(a, b, w, h):
    """Distance and doubled direction to the nearest segment (texel units = cm)."""
    yy, xx = np.mgrid[0:h, 0:w]
    p = np.stack([xx + 0.5, yy + 0.5], -1).astype(np.float32)
    best = np.full((h, w), 1e9, np.float32)
    dirs = np.zeros((h, w, 2), np.float32)
    dirs[..., 0] = 1
    for s, e in zip(a, b):
        x0, x1 = int(max(min(s[0], e[0]) - REACH - 2, 0)), int(min(max(s[0], e[0]) + REACH + 3, w))
        y0, y1 = int(max(min(s[1], e[1]) - REACH - 2, 0)), int(min(max(s[1], e[1]) + REACH + 3, h))
        if x0 >= x1 or y0 >= y1:
            continue
        q = p[y0:y1, x0:x1]
        d = e - s
        L2 = max(float(d @ d), 1e-6)
        t = np.clip(((q - s) @ d) / L2, 0, 1)
        r = q - (s + t[..., None] * d)
        dist = np.sqrt((r * r).sum(-1))
        k = dist < best[y0:y1, x0:x1] - 1e-4
        best[y0:y1, x0:x1][k] = dist[k]
        n = np.array([-d[1], d[0]]) / np.sqrt(L2)
        dirs[y0:y1, x0:x1][k] = (n[0] ** 2 - n[1] ** 2, 2 * n[0] * n[1])
    return best, dirs


def main():
    cars = json.load(open(os.path.join(HERE, "gaps.json")))
    img = np.zeros((H, W, 3), np.float32)
    img[..., 0], img[..., 1], img[..., 2] = 1.0, 1.0, 0.5
    for i, car in enumerate(sorted(cars)):
        cx, cy = (i % 3) * CW, (i // 3) * CH
        a = np.array([s[0] for s in cars[car]], np.float32); b = np.array([s[1] for s in cars[car]], np.float32); n = np.array([s[2] for s in cars[car]], np.float32)
        a[:, 1], b[:, 1] = np.abs(a[:, 1]), np.abs(b[:, 1])
        for name, (o, size, ax, org, axis, sign) in RECTS.items():
            k = (np.abs(n[:, axis]) if not sign else n[:, axis] * sign) > 0.33
            if name == "top":
                k &= n[:, 2] > 0
            # a segment seen end-on in this view is a dot that would smear its neighbours
            d2 = np.sqrt(((b - a)[:, list(ax)] ** 2).sum(-1))
            k &= d2 > 0.35 * np.sqrt(((b - a) ** 2).sum(-1))
            f, g = field(a[k][:, list(ax)] - np.array(org), b[k][:, list(ax)] - np.array(org), *size)
            r = (slice(cy + o[1], cy + o[1] + size[1]), slice(cx + o[0], cx + o[0] + size[0]))
            img[r] = np.stack([np.clip(f / REACH, 0, 1), g[..., 0] * 0.5 + 0.5, g[..., 1] * 0.5 + 0.5], -1)
            print(car, i, name, int(k.sum()))
    cells = {c: i for i, c in enumerate(sorted(cars))}
    texture = Image.fromarray((img * 255 + 0.5).astype(np.uint8))
    texture.putalpha(coverage(texture.size, cells))
    texture.save(os.path.join(HERE, "T_CarGaps.png"))
    json.dump(cells, open(os.path.join(HERE, "cells.json"), "w"))


main()
