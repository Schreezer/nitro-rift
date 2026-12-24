"""Paints the corner chevron board (300 x 115 cm): two retro-reflective arrow panels in an aluminium frame, bolted, dusty, a little bent.
   python3.14 paint_board.py   ->  textures/T_CornerBoard_C.png (colour, alpha = how strongly the sheet throws light back), T_CornerBoard_N.png"""
import os
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
W, H, Q = 1024, 512, 3
CM = (300.0 / W, 115.0 / H)
rng = np.random.default_rng(11)


def noise(cx, cy):
    a = rng.random((cy, cx)).astype(np.float32)
    return np.asarray(Image.fromarray((a * 255).astype(np.uint8)).resize((W, H), Image.BICUBIC), np.float32) / 255.0


def draw(fn):
    im = Image.new("L", (W * Q, H * Q), 0)
    fn(ImageDraw.Draw(im))
    return np.asarray(im.resize((W, H), Image.LANCZOS), np.float32) / 255.0


px = lambda x, y: (x / CM[0] * Q, y / CM[1] * Q)
rect = lambda d, x0, y0, x1, y1, r=0.0: d.rounded_rectangle([*px(x0, y0), *px(x1, y1)], radius=r / CM[0] * Q, fill=255)
X, Y = np.meshgrid((np.arange(W) + 0.5) * CM[0], (np.arange(H) + 0.5) * CM[1])

frame = draw(lambda d: rect(d, 0, 0, 300, 115))
panels = draw(lambda d: [rect(d, 5 + k * 146, 5, 149 + k * 146, 110, 4) for k in (0, 1)])
border = draw(lambda d: [rect(d, 7.5 + k * 146, 7.5, 146.5 + k * 146, 107.5, 3) for k in (0, 1)])
inner = draw(lambda d: [rect(d, 11 + k * 146, 11, 143 + k * 146, 104, 2) for k in (0, 1)])


def arrows(d):
    for k in (0, 1):
        x = 36 + k * 146
        d.polygon([px(x, 14), px(x + 34, 14), px(x + 78, 57.5), px(x + 34, 101), px(x, 101), px(x + 44, 57.5)], fill=255)


arrow = draw(arrows)
yellow = np.array((0.78, 0.40, 0.012), np.float32)
black = np.array((0.012, 0.012, 0.013), np.float32)
alu = np.array((0.42, 0.42, 0.43), np.float32) * (0.8 + 0.4 * noise(500, 4))[..., None]
col = alu.copy()
for m, c in ((panels, yellow), (border, black), (inner, yellow), (arrow, black)):
    col = col * (1 - m[..., None]) + c * m[..., None]
is_yellow = np.clip(panels - border + inner - arrow, 0, 1)
# honeycomb of the reflective film, a repair patch, bolts
hx = np.cos(X * 2 * np.pi / 1.6) * np.cos((Y + X * 0.577) * 2 * np.pi / 1.6)
col *= (1 + 0.05 * hx * is_yellow)[..., None]
glow = is_yellow * (0.9 + 0.1 * hx)
h = 0.25 * panels
for bx in (14, 75, 140, 160, 225, 286):
    for by in (9.5, 105.5):
        r = np.hypot(X - bx, Y - by)
        b = np.clip((1.9 - r) / 0.3, 0, 1)
        col = col * (1 - b[..., None]) + np.array((0.30, 0.30, 0.31), np.float32) * b[..., None]
        glow *= 1 - b
        h += 0.35 * b
        col *= (1 - 0.35 * np.exp(-((r - 2.2) / 0.5) ** 2))[..., None]
# dust from the foot, rain streaks, scratches, a dent where something hit it
n = noise(30, 14) * 0.6 + noise(120, 50) * 0.4
dust = np.clip(0.10 + 0.55 * np.clip((Y - 62) / 53, 0, 1) ** 1.5 * (0.5 + n) + 0.25 * np.clip(noise(260, 3) - 0.62, 0, 1) * 2.0, 0, 0.75)
col = col * (1 - 0.55 * dust[..., None]) + np.array((0.24, 0.17, 0.11), np.float32) * (0.55 * dust)[..., None]
glow *= 1 - 0.7 * dust
sc = Image.new("L", (W * 2, H * 2), 0)
d = ImageDraw.Draw(sc)
for _ in range(26):
    x, y, l = rng.uniform(0, W * 2), rng.uniform(0, H * 2), rng.uniform(20, 160)
    d.line([x, y, x + l, y + rng.uniform(-14, 14)], fill=int(rng.uniform(60, 170)), width=1)
s = np.asarray(sc.resize((W, H), Image.LANCZOS), np.float32) / 255.0
col = col * (1 - s[..., None]) + 0.34 * s[..., None]
glow *= 1 - s
h += 1.6 * (noise(7, 4) - 0.5) - 2.4 * np.exp(-((X - 243) / 16) ** 2 - ((Y - 88) / 10) ** 2)
gx, gy = np.gradient(h, axis=1) / CM[0], np.gradient(h, axis=0) / CM[1]
z = 1 / np.sqrt(1 + gx * gx + gy * gy)
srgb = np.where(col <= 0.0031308, col * 12.92, 1.055 * np.power(np.maximum(col, 1e-6), 1 / 2.4) - 0.055)
to8 = lambda a: np.clip(np.round(a * 255), 0, 255).astype(np.uint8)
Image.fromarray(to8(np.dstack([srgb, glow]))).save(os.path.join(HERE, "textures", "T_CornerBoard_C.png"))
Image.fromarray(to8(np.dstack([-gx * z * .5 + .5, -gy * z * .5 + .5, z * .5 + .5]))).save(os.path.join(HERE, "textures", "T_CornerBoard_N.png"))
print("corner board done")
