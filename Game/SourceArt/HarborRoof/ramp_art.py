"""Decks of the rooftop jump: T_City_RampDeck_* (16.25 m up the ramp x 14 m) and T_City_LandDeck_* (24.1 x 16 m), and of the canyon's
billboard kicker: T_City_KickDeck_* (16.3 x 10 m).

  /opt/homebrew/opt/python@3.14/bin/python3.14 Game/SourceArt/HarborRoof/ramp_art.py

Welded chequer-plate panels with an anti-slip coat: seams with weld beads, countersunk bolts, worn hazard borders, stencilled arrows, a
polished racing line, rubber laid by the take-offs. _BC = colour; _NRM = normal xy, roughness, metal. The grip itself is
T_City_RampGrip (tiles every 0.4 m: normal xy, height, unused).
u runs up the ramp (0 = foot), v across.
"""
import math, os
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter
HERE = os.path.dirname(os.path.abspath(__file__))
FONT = os.path.join(HERE, "..", "..", "..", "assets-src", "third_party", "fonts", "chakrapetch", "ChakraPetch-Bold.ttf")


def noise(r, h, w, ch, cw, oct=3):
    out = np.zeros((h, w), np.float32)
    a = 1.0
    for o in range(oct):
        g = r.random((max(2, ch << o), max(2, cw << o)))
        out += a * (np.asarray(Image.fromarray((g * 255).astype(np.uint8)).resize((w, h), Image.BICUBIC), np.float32) / 255 - .5)
        a *= .55
    return out


def mix(a, b, k):
    return a * (1 - k[..., None]) + np.asarray(b, np.float32) * k[..., None]


def blur(a, s):
    return np.asarray(Image.fromarray((np.clip(a, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(s)), np.float32) / 255


def deck(name, LX, LY, W, H, px, py, arrows, border, seed, text, lip):
    r = np.random.default_rng(seed)
    X, Y = np.meshgrid((np.arange(W) + .5) / W * LX, ((np.arange(H) + .5) / H - .5) * LY)
    ppm = W / LX
    n1, n2 = noise(r, H, W, 8, 9), noise(r, H, W, 40, 46, 4)
    runs = noise(r, H, W, 60, 3, 3)                             # long along the ramp
    # plates
    ix, iy = np.floor(X / px), np.floor((Y + LY / 2) / py)
    tone = np.random.default_rng(seed + 1).random((64, 64)).astype(np.float32)[ix.astype(int) % 64, iy.astype(int) % 64]
    dx, dy = np.minimum(X % px, px - X % px), np.minimum((Y + LY / 2) % py, py - (Y + LY / 2) % py)
    seam = np.minimum(dx, dy)
    col = np.zeros((H, W, 3), np.float32) + np.array([62, 64, 68], np.float32)
    col *= (1 + .22 * (tone - .5) + .35 * n1 + .22 * n2)[..., None]
    rough = .62 + .10 * n2 + .08 * (tone - .5)
    metal = np.zeros((H, W), np.float32)
    height = np.zeros((H, W), np.float32)
    # paint layer (hazard border, arrows, stencil)
    S = 2
    L = Image.new("L", (W * S, H * S), 0)
    Kb = Image.new("L", (W * S, H * S), 0)
    d, kb = ImageDraw.Draw(L), ImageDraw.Draw(Kb)
    q = lambda x, y: (x * ppm * S, (y + LY / 2) * ppm * S)
    for x0 in arrows:                                           # chevrons
        for s in (-1, 1):
            d.polygon([q(x0 + 1.5, 0), q(x0 + 2.25, 0), q(x0 + .75, s * 2.6), q(x0, s * 2.6)], fill=255)
    f = ImageFont.truetype(FONT, int(1.05 * ppm * S))
    for t, tx, ty in text:                                      # read from the car: up = +u
        im = Image.new("L", (int(6 * ppm * S), int(1.4 * ppm * S)), 0)
        ImageDraw.Draw(im).text((im.size[0] // 2, im.size[1] // 2), t, font=f, fill=255, anchor="mm")
        im = im.resize((im.size[0] * 2 // 3, im.size[1] * 2)).rotate(-90, expand=True)
        p = q(tx, ty)
        L.paste(255, (int(p[0] - im.size[0] / 2), int(p[1] - im.size[1] / 2)), im)
    white = np.asarray(L.resize((W, H), Image.LANCZOS), np.float32) / 255
    inb = np.zeros((H, W), np.float32)
    if border:
        inb = np.maximum(inb, (np.abs(Y) > LY / 2 - border).astype(np.float32))
    if lip:
        inb = np.maximum(inb, ((X > LX - lip) if lip > 0 else (X < -lip)).astype(np.float32))
    diag = ((X + Y) % 1.1) < .55
    wear = np.clip((n2 * 1.1 + n1 * .5 + .62) * 1.5, 0, 1)
    line = np.exp(-((np.abs(Y) - .85) / .62) ** 2) * .8 + np.exp(-(Y / 3.2) ** 2) * .35       # where the tyres run
    keep = np.clip(1.25 - line * 1.15 + n2 * 1.3, 0, 1) * np.clip(wear + .25, 0, 1)
    k = white * keep
    col = mix(col, (196, 194, 184), k * .92)
    rough = rough * (1 - k * .2)
    kb_ = inb * np.clip(keep * 1.2, 0, 1)
    col = np.where(diag[..., None], mix(col, (206, 150, 22), kb_ * .92), mix(col, (24, 24, 26), kb_ * .92))
    # bare, polished steel on the line and at the plate edges
    bare = np.clip(line * .75 + n2 * 1.5 - .34, 0, 1) * np.clip(1.2 + 1.5 * runs, 0, 1)
    edge = np.clip(1 - seam / .05, 0, 1) * np.clip(.5 + n2 * 2.2, 0, 1) * .8
    bare = np.maximum(bare, edge)
    col = mix(col, (134, 136, 140), bare * .7)
    rough = rough * (1 - bare) + .36 * bare
    metal = bare * .8
    # rubber: streaks along the ramp, denser toward the lip
    rub = np.zeros((H, W), np.float32)
    for _ in range(46):
        y0 = r.normal(0, 1.9)
        y0 = y0 + (.8 if r.random() < .5 else -.8)
        w = r.uniform(.09, .17)
        a, b = sorted((r.uniform(-.2, 1) * LX, r.uniform(.3, 1.2) * LX))
        drift = r.uniform(-.03, .03)
        rub = np.maximum(rub, np.exp(-((Y - y0 - drift * (X - a)) / w) ** 4) * np.clip((X - a) / 1.5, 0, 1) * np.clip((b - X) / 1.2, 0, 1) * r.uniform(.35, .85))
    rub *= np.clip(.75 + n2 * 1.4, 0, 1)
    col = mix(col, (17, 17, 18), rub * .82)
    rough = rough * (1 - rub * .25)
    metal *= 1 - rub
    # seams: groove with a weld bead either side
    g = np.clip(1 - seam / .012, 0, 1)
    bead = np.exp(-((seam - .030) / .012) ** 2) * (.65 + .35 * np.sin((X + Y) * 2 * math.pi / .035))
    col = mix(col, (12, 12, 13), g * .95)
    col = mix(col, (92, 88, 84), np.clip(bead, 0, 1) * .5)
    height += -g * 1.0 + bead * .5
    # bolts every 0.36 m, 9 cm inside the plate edges
    bx, by = X % px, (Y + LY / 2) % py
    bolt = np.zeros((H, W), np.float32)
    nb = max(2, int(round((px - .18) / .36)))
    nc = max(2, int(round((py - .18) / .36)))
    for i in range(nb + 1):
        for e in (.09, py - .09):
            bolt = np.maximum(bolt, np.clip((.030 - np.hypot(bx - .09 - i * (px - .18) / nb, by - e)) / .010 + .5, 0, 1))
    for i in range(1, nc):
        for e in (.09, px - .09):
            bolt = np.maximum(bolt, np.clip((.030 - np.hypot(bx - e, by - .09 - i * (py - .18) / nc)) / .010 + .5, 0, 1))
    ring = np.clip(blur(bolt, .022 * ppm) * 2.2, 0, 1) * (1 - bolt)
    col = mix(col, (150, 148, 142), bolt * .8)
    col = mix(col, (20, 18, 17), ring * .7)
    metal = metal * (1 - bolt) + bolt * .9
    rough = rough * (1 - bolt) + bolt * .38
    height += bolt * .6 - ring * .25
    # rust from seams and bolts, water stains running down the ramp
    rust = np.clip(blur(np.clip(g + ring * .7, 0, 1), .05 * ppm) * 2.4 * (n1 * 1.6 + n2 * 1.3 + .12), 0, 1)
    col = mix(col, (96, 52, 28), rust * .6)
    rough = rough + rust * .2
    metal *= 1 - rust
    stain = np.clip(runs * 1.6 - .25, 0, 1)
    col *= (1 - .30 * stain)[..., None]
    gy, gx = np.gradient(height)
    s = 2.2
    nx, ny = -gx * s, -gy * s
    ln = np.sqrt(nx * nx + ny * ny + 1)
    Image.fromarray(np.clip(col, 0, 255).astype(np.uint8)).save(os.path.join(HERE, "T_City_%s_BC.png" % name))
    nrm = np.stack([nx / ln * .5 + .5, ny / ln * .5 + .5, np.clip(rough, .2, .95), np.clip(metal, 0, 1)], -1)
    Image.fromarray((nrm * 255).astype(np.uint8), "RGBA").save(os.path.join(HERE, "T_City_%s_NRM.png" % name))


deck("RampDeck", 16.25, 14.0, 2048, 1764, 16.25 / 6, 14.0 / 6, (2.2, 6.4, 10.6), .55, 11, (("42 M", 1.3, -4.6), ("42 M", 1.3, 4.6)), .55)
deck("LandDeck", 24.13, 16.0, 2048, 1358, 24.13 / 8, 16.0 / 6, (5.0, 11.0, 17.0), .55, 23, (("B", 21.5, 0),), -.6)
deck("KickDeck", 16.32, 10.0, 2048, 1255, 16.32 / 6, 10.0 / 4, (2.4, 6.6, 10.8), .45, 31, (), .5)      # the canyon's billboard kicker

# chequer plate tile: raised lozenges, five by five, alternating
N = 512
y, x = np.mgrid[0:N, 0:N].astype(np.float32) / N
h = np.zeros((N, N), np.float32)
C_ = 10
for i in range(C_):
    for j in range(C_):
        if (i + j) & 1:
            continue
        cx, cy = (i + .5) / C_, (j + .5) / C_
        a = math.radians(45 if ((i - j) // 2) & 1 else -45)
        dx, dy = (x - cx + .5) % 1 - .5, (y - cy + .5) % 1 - .5
        u, v = dx * math.cos(a) + dy * math.sin(a), -dx * math.sin(a) + dy * math.cos(a)
        h = np.maximum(h, np.clip(1.15 - ((u / .062) ** 2 + (v / .017) ** 2), 0, 1) ** .6)
r = np.random.default_rng(2)
grit = np.asarray(Image.fromarray((r.random((N, N)) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(1.1)), np.float32) / 255 - .5
hh = h * 1.0 + grit * .5
gy = (np.roll(hh, -1, 0) - np.roll(hh, 1, 0)) / 2
gx = (np.roll(hh, -1, 1) - np.roll(hh, 1, 1)) / 2
s = 7.0
ln = np.sqrt((gx * s) ** 2 + (gy * s) ** 2 + 1)
Image.fromarray((np.stack([-gx * s / ln * .5 + .5, -gy * s / ln * .5 + .5, np.clip(h + grit, 0, 1), np.ones_like(h)], -1) * 255).astype(np.uint8), "RGBA").save(os.path.join(HERE, "T_City_RampGrip.png"))
print("RAMP ART DONE")
