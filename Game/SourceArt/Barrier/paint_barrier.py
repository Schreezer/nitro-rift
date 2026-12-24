"""Cast concrete barrier: four different 4 x 4 m wall panels side by side, the wear that runs along them and the painted names.

  python3.14 paint_barrier.py

  T_Barrier_BC.png    4096 x 1024, colour; alpha = where coping paint still holds (rows 0-10 are the coping, laid flat)
  T_Barrier_N.png     normal, green down
  T_Barrier_ORM.png   R occlusion, G roughness, B wall-washer light on the panel (lamp under a 2.3 m high hood)
  T_Barrier_Wear.png  2048 x 512, 32 m x 4 m: R tyre rubber, G fresh scrapes, B run-off
  T_Barrier_Paint.png 2048 x 1024, 2 x 8 stencilled names (invented), 4 x 0.7 m each, one channel; cell 0 is empty
Heights: v = 0 is the road, 256 px/m. Below 1.12 m is the crash barrier, above it a second and third cast.
"""
import math, os, random, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont
sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "textures")
os.makedirs(OUT, exist_ok=True)
FONTS = os.path.abspath(os.path.join(HERE, "..", "..", "..", "assets-src", "third_party", "fonts"))
W, H, PPC = 4096, 1024, 2.56
rng = np.random.default_rng(11)
rnd = random.Random(11)


def fnoise(h, w, cells_y, cells_x, octaves=4, gain=0.5):
    """Tileable value noise with cubic easing, 0..1."""
    out, amp, tot = np.zeros((h, w), np.float32), 1.0, 0.0
    for o in range(octaves):
        cy, cx = max(1, int(cells_y * 2 ** o)), max(1, int(cells_x * 2 ** o))
        if cy > h or cx > w:
            break
        g = rng.random((cy, cx)).astype(np.float32)
        y, x = np.arange(h) * cy / h, np.arange(w) * cx / w
        yi, xi = y.astype(int), x.astype(int)
        fy, fx = y - yi, x - xi
        fy, fx = fy * fy * (3 - 2 * fy), fx * fx * (3 - 2 * fx)
        a = g[yi % cy][:, xi % cx] * (1 - fx) + g[yi % cy][:, (xi + 1) % cx] * fx
        b = g[(yi + 1) % cy][:, xi % cx] * (1 - fx) + g[(yi + 1) % cy][:, (xi + 1) % cx] * fx
        out += (a * (1 - fy)[:, None] + b * fy[:, None]) * amp
        tot += amp
        amp *= gain
    return out / tot


def blur(a, sy, sx):
    f = np.fft.rfft2(a)
    ky, kx = np.fft.fftfreq(a.shape[0])[:, None], np.fft.rfftfreq(a.shape[1])[None]
    return np.fft.irfft2(f * np.exp(-2 * (math.pi ** 2) * ((ky * sy) ** 2 + (kx * sx) ** 2)), a.shape).astype(np.float32)


def st(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


Z = (H - 0.5 - np.arange(H))[:, None] / PPC * np.ones((1, W), np.float32)      # cm above the road
X = np.arange(W)[None] / PPC * np.ones((H, 1), np.float32)
XP = np.mod(X, 400.0)                                                            # cm within the panel
VAR = (X // 400).astype(int)


def line_mask(pts, w, ss=2):
    im = Image.new("L", (W * ss, H * ss), 0)
    d = ImageDraw.Draw(im)
    p = [(x * PPC * ss, (H / PPC - z) * PPC * ss) for x, z in pts]
    d.line(p, fill=255, width=max(1, int(w * PPC * ss)), joint="curve")
    return np.asarray(im.resize((W, H), Image.BOX), np.float32) / 255


# ---- base colour and relief
base = np.array((0.315, 0.305, 0.290), np.float32)
big = fnoise(H, W, 4, 16, 5)
mid = fnoise(H, W, 32, 128, 4)
fine = fnoise(H, W, 256, 1024, 3, 0.7)
tone = 1.0 + 0.34 * (big - 0.5) + 0.20 * (mid - 0.5) + 0.16 * (fine - 0.5)
tone *= np.array((1.0, 0.93, 1.05, 0.97), np.float32)[VAR]                      # every cast comes out a little different
# formwork: sheets 1.2 m wide leave faint ridges and a change of tone
for v in range(4):
    for x in (133, 266):
        d = np.abs(X - (v * 400 + x))
        tone *= 1 - 0.10 * np.exp(-(d / 0.7) ** 2)
tone *= 1 + 0.05 * np.sin(X * 2 * math.pi / 133.3 + VAR) * (Z > 112)
col = base[None, None] * tone[..., None]
h = 0.05 * (mid - 0.5) + 0.06 * (fine - 0.5) + 0.25 * (big - 0.5)
ao = np.ones((H, W), np.float32)
rough = 0.86 + 0.10 * (fine - 0.5)
# blow holes: small sharp pits, in drifts
pit = np.zeros((H, W), np.float32)
drift = fnoise(H, W, 8, 32, 3)
n = 0
while n < 5200:
    y, x = rnd.randrange(3, H - 3), rnd.randrange(3, W - 3)
    if drift[y, x] < 0.42 + 0.2 * rnd.random():
        continue
    r = rnd.choice((0.6, 0.7, 0.8, 1.0, 1.3, 1.9))
    k = int(math.ceil(r)) + 1
    yy, xx = np.mgrid[-k:k + 1, -k:k + 1]
    s = np.s_[max(0, y - k):y + k + 1, max(0, x - k):x + k + 1]
    m = np.clip(r + 0.5 - np.hypot(yy, xx * 0.9), 0, 1)[:pit[s].shape[0], :pit[s].shape[1]]
    pit[s] = np.maximum(pit[s], m)
    n += 1
col *= (1 - 0.62 * pit)[..., None]
h -= 0.45 * pit
ao *= 1 - 0.5 * pit


def groove(d, w, depth, dark=0.8):
    """Joint at distance field d: dark slot with chipped, chamfered shoulders."""
    global h, ao, col
    chip = 1.1 * np.maximum(0, mid - 0.55) * 6
    s = 1 - st(w, w + 0.7, d)
    c = 1 - st(w, w + 2.4 + chip, d)
    h -= depth * (0.55 * c + 0.45 * s)
    ao *= 1 - dark * s
    ao *= 1 - 0.22 * (1 - st(0, 11, d))
    col *= (1 - 0.72 * s)[..., None]
    col *= (1 + 0.16 * (c - s))[..., None]


dj = np.minimum(XP, 400 - XP)
groove(dj, 0.75, 1.5)
for z in (112, 234):
    groove(np.abs(Z - z + 0.6 * (mid - 0.5)), 0.7, 1.2, 0.7)
# tie holes: cones left by the formwork, some plugged, some weeping rust
rust = np.zeros((H, W), np.float32)
for v in range(4):
    for z in (52, 142, 204, 266, 328):
        for x in (66, 200, 334):
            if z == 52 and x == 200:
                continue
            cx, cz = v * 400 + x + rnd.uniform(-1, 1), z + rnd.uniform(-1, 1)
            d = np.hypot(X - cx, Z - cz)
            r = 2.5
            plug = rnd.random() < 0.35
            c = 1 - st(r - 0.5, r + 0.4, d)
            if plug:
                col += (0.055 * c)[..., None]
                h -= 0.18 * c
                ao *= 1 - 0.35 * np.exp(-((d - r) / 0.5) ** 2)
            else:
                h -= 1.6 * c * (0.4 + 0.6 * (1 - d / (r + 0.4)))
                ao *= 1 - 0.8 * c
                col *= (1 - 0.6 * c)[..., None]
                if rnd.random() < 0.45:
                    ln = rnd.uniform(22, 70)
                    rust += np.exp(-((X - cx - 0.8 * np.sin(Z * 0.12)) / (1.1 + 0.02 * np.maximum(cz - Z, 0))) ** 2) * (Z < cz) * np.exp(-np.maximum(cz - Z, 0) / ln)
rust = np.clip(rust, 0, 1) * (0.6 + 0.6 * mid)
col = col * (1 - 0.55 * rust[..., None]) + np.array((0.21, 0.085, 0.030), np.float32) * (0.55 * rust)[..., None]

# ---- what makes the four panels different
# 0: heavy run-off from the coping      1: a repair in newer, smoother concrete with saw-cut edges and one crack
# 2: plain, a cast-in lifting eye       3: chipped along the joints and the foot
x0 = 400
m = st(0, 1.2, np.minimum.reduce([X - (x0 + 96), x0 + 236 - X, Z - 14, 88 - Z]))
sm = blur(tone, 6, 6)
col = col * (1 - m[..., None]) + (np.array((0.375, 0.37, 0.355), np.float32) * (0.93 + 0.14 * (big - 0.5) + 0.08 * (fine - 0.5))[..., None]) * m[..., None]
h = h * (1 - m) + (0.35 + 0.04 * (fine - 0.5)) * m
e = np.abs(np.minimum.reduce([X - (x0 + 96), x0 + 236 - X, Z - 14, 88 - Z]))
ao *= 1 - 0.55 * np.exp(-(e / 0.7) ** 2)
p = [(x0 + 232, 88)]
while p[-1][1] < 226:
    p.append((p[-1][0] + rnd.uniform(-5, 9), p[-1][1] + rnd.uniform(3, 9)))
br = [p[9]]
for _ in range(9):
    br.append((br[-1][0] + rnd.uniform(3, 9), br[-1][1] + rnd.uniform(-2, 7)))
cr = np.maximum(line_mask(p, 0.55), 0.8 * line_mask(br, 0.4))
col *= (1 - 0.7 * cr)[..., None]
h -= 0.5 * cr
ao *= 1 - 0.4 * cr
col *= (1 - 0.18 * np.clip(blur(cr, 6, 6) * 4, 0, 1))[..., None]
x0 = 800
for dx in (90, 310):
    d = np.maximum(np.abs(X - (x0 + dx)) - 9, np.abs(Z - 92) - 5)
    c = 1 - st(-1, 0.6, d)
    h -= 2.2 * c
    ao *= 1 - 0.7 * c
    col *= (1 - 0.5 * c)[..., None]
x0 = 1200
# edge chips where trucks and barriers have knocked: small, shallow, none of them a shape the eye can pick out twice
stones = fnoise(H, W, 170, 680, 2, 0.6)
agg = np.array((0.24, 0.225, 0.205), np.float32) * (0.6 + 0.9 * stones)[..., None]
sp = np.zeros((H, W), np.float32)
for cx, cz, rx, rz in ((3, 61, 7, 11), (397, 24, 6, 9), (148, 3, 15, 6), (301, 2, 9, 5), (398, 106, 5, 6), (262, 113, 8, 3)):
    q = np.hypot((X - (x0 + cx)) / rx, (Z - cz) / rz) + 1.0 * (mid - 0.5) + 0.7 * (big - 0.5)
    sp = np.maximum(sp, 1 - st(0.66, 0.90, q))
col = col * (1 - 0.8 * sp[..., None]) + agg * (0.8 * sp)[..., None]
h = h * (1 - sp) + (-0.5 + 0.5 * stones) * sp
ao *= 1 - 0.18 * sp

# ---- water and dirt every wall has: streaks from the coping and the second joint, soil and splash at the foot
run = fnoise(1, W, 1, 700, 2).repeat(H, 0)
run2 = fnoise(1, W, 1, 260, 3).repeat(H, 0)
wob = fnoise(H, W, 10, 200, 2)
for top, ln, k in ((400, 190, 0.8), (112, 60, 0.75), (234, 90, 0.55)):
    f = (Z < top) * np.exp(-np.maximum(top - Z, 0) / (ln * (0.35 + 1.3 * run2)))
    s = f * st(0.50, 0.86, run * 0.44 + run2 * 0.30 + wob * 0.32) * k * np.array((1.25, 0.8, 0.9, 1.0), np.float32)[VAR]
    col = col * (1 - 0.42 * s[..., None]) + np.array((0.062, 0.055, 0.046), np.float32) * (0.42 * s)[..., None]
    rough = rough * (1 - 0.15 * s)
foot = np.exp(-Z / (9 + 16 * big)) * (0.55 + 0.75 * mid)
foot = np.clip(foot * 1.25, 0, 1)
col = col * (1 - 0.72 * foot[..., None]) + np.array((0.105, 0.088, 0.068), np.float32) * (0.72 * foot)[..., None]
spl = st(0.60, 0.80, fnoise(H, W, 60, 240, 3) + 0.35 * np.exp(-Z / 30) - 0.05) * np.exp(-Z / 38)
col *= (1 - 0.35 * spl)[..., None]
ao *= 0.42 + 0.58 * st(-3, 16, Z)

# ---- coping: rows for z 390-400 cm are laid flat along the top; worn paint in alpha
cop = Z > 384
u = (Z - 384) / 16.0
wear = fnoise(H, W, 40, 320, 4)
paint = np.where(cop, st(0.36, 0.47, wear + 0.22 * np.minimum(u, 1 - u) * 2 + 0.02), 0.0)
paint *= np.where(dj < 2.2, 0, 1)
h = np.where(cop, 0.10 * (mid - 0.5) + 0.10 * (fine - 0.5) + 0.12 * paint, h)
ao = np.where(cop, 1 - 0.6 * (dj < 1.2), ao)
cc = np.array((0.30, 0.29, 0.275), np.float32) * (0.75 + 0.5 * mid)[..., None]
col = np.where(cop[..., None], cc, col)
rough = np.where(cop, 0.8 - 0.2 * paint, rough)

# ---- lamp under a hood at z 232, washing down the middle of a panel
dz = 226.0 - Z
dx = XP - 200.0
# a cone: tight under the hood, widening and fading on the way down, gone before the joints (the next cast has no lamp)
wash = np.where(dz > 0, np.exp(-(dx / (0.50 * np.maximum(dz, 0) + 34.0)) ** 2) * (70.0 / (np.maximum(dz, 0) + 70.0)) ** 1.1, 0.0)
wash *= st(196, 70, np.abs(dx)) * st(-1, 9, dz) * (0.93 + 0.14 * mid)
wash = np.clip(wash, 0, 1)

# ---- save
s = PPC
gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * 0.5 * s
gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * 0.5 * s
gy[0] = gy[-1] = 0
z = 1 / np.sqrt(1 + gx * gx + gy * gy)
to8 = lambda a: np.clip(np.round(a * 255), 0, 255).astype(np.uint8)
srgb = lambda c: np.where(c <= 0.0031308, c * 12.92, 1.055 * np.power(np.maximum(c, 1e-6), 1 / 2.4) - 0.055)
Image.fromarray(to8(np.dstack([srgb(np.clip(col, 0, 1)), paint]))).save(os.path.join(OUT, "T_Barrier_BC.png"))
Image.fromarray(to8(np.dstack([-gx * z * .5 + .5, -gy * z * .5 + .5, z * .5 + .5]))).save(os.path.join(OUT, "T_Barrier_N.png"))
Image.fromarray(to8(np.dstack([ao, np.clip(rough, 0, 1), wash]))).save(os.path.join(OUT, "T_Barrier_ORM.png"))

# ---- wear along the wall: 32 m, tiles
w, hh = 2048, 512
ppm = w / 32.0
Zw = (hh - 0.5 - np.arange(hh))[:, None] / hh * 400.0
rub, scr = np.zeros((hh, w), np.float32), np.zeros((hh, w), np.float32)
for i in range(150):
    x, ln, zc = rnd.uniform(0, 32), rnd.choice((0.6, 1.0, 1.6, 2.6, 4.5)) * rnd.uniform(0.7, 1.3), rnd.gauss(46, 13)
    t = rnd.uniform(0.5, 3.4)
    a = rnd.uniform(0.25, 1.0)
    bend = rnd.uniform(-5, 5)
    xs = np.arange(int(x * ppm), int((x + ln) * ppm))
    u = (xs - xs[0]) / max(1, len(xs) - 1)
    env = np.sin(np.clip(u, 0, 1) * math.pi) ** 0.45
    prof = np.exp(-((Zw - (zc + bend * u * u)[None]) / (t * (0.4 + 0.6 * env)[None])) ** 2) * env[None] * a
    tgt = rub if rnd.random() < 0.66 else scr
    if tgt is scr:
        prof = prof * (0.6 + 0.4 * rng.random(prof.shape[1])[None])
    ix = xs % w
    tgt[:, ix] = np.maximum(tgt[:, ix], prof)
grain = fnoise(hh, w, 128, 160, 3, 0.7)
rub *= st(0.18, 0.55, grain + 0.35 * rub)
rub = np.maximum(rub, 0.55 * np.exp(-((Zw - 34) / 16) ** 2) * st(0.35, 0.75, fnoise(hh, w, 40, 24, 4)))
scr *= st(0.25, 0.6, grain + 0.3 * scr)
d1 = fnoise(1, w, 1, 300, 3).repeat(hh, 0)
d2 = fnoise(1, w, 1, 18, 2).repeat(hh, 0)
top = np.where(Zw * np.ones((1, w)) < 112, 112.0, 400.0)
drip = st(0.50, 0.85, 0.5 * d1 + 0.5 * d2) * np.exp(-(top - Zw) / (30 + 190 * d2) * np.where(top < 200, 2.4, 1.0))
Image.fromarray(to8(np.dstack([rub, scr, drip]))).save(os.path.join(OUT, "T_Barrier_Wear.png"))

# ---- names in stencil paint, worn through
SS = 2
cw, ch = 1024, 128
im = np.zeros((1024, 2048), np.float32)
NAMES = [None, ("KRAVIX", 0), ("NITRO RIFT", 1), ("PELICAN PARCELS", 0), ("VOLTARA TYRES", 1), ("OSTERVALD", 0), ("ZOOMYO", 1), ("HARBOUR 555", 0),
         ("CARGO CAT", 1), ("MERIDEL", 0), ("LOWEN OIL", 1), (">>>>", 2), ("/ / / / / / / / /", 3), ("SLOW EXIT", 4), ("G4", 5), ("KEEP CLEAR", 4)]
fpath = {}
for root, _, fs in os.walk(FONTS):
    for f in sorted(fs):
        if f.lower().endswith((".ttf", ".otf")):
            fpath[f] = os.path.join(root, f)
print(sorted(fpath))
pick = lambda key: next((fpath[f] for f in sorted(fpath) if key in f), "/System/Library/Fonts/Helvetica.ttc")
KAN = pick("Kanit-BlackItalic") if any("BlackItalic" in f for f in fpath) else pick("anit")
CHA = pick("ChakraPetch-Bold")
for i, nm in enumerate(NAMES):
    if not nm:
        continue
    c = Image.new("L", (cw * SS, ch * SS), 0)
    d = ImageDraw.Draw(c)
    s, kind = nm
    if kind == 2:
        for k in range(6):
            x = (90 + k * 150) * SS
            d.polygon([(x, 14 * SS), (x + 44 * SS, 14 * SS), (x + 100 * SS, 64 * SS), (x + 44 * SS, 114 * SS), (x, 114 * SS), (x + 56 * SS, 64 * SS)], fill=255)
    elif kind == 3:
        for k in range(-1, 11):
            x = k * 100 * SS
            d.polygon([(x, ch * SS), (x + 50 * SS, ch * SS), (x + 114 * SS, 0), (x + 64 * SS, 0)], fill=255)
    else:
        size = 150 if kind < 2 else 96
        f = ImageFont.truetype(KAN if kind in (1,) else CHA, size * SS)
        b = d.textbbox((0, 0), s, font=f, anchor="mm")
        k = min(1.0, (cw - 70) * SS / (b[2] - b[0]), (ch - 14) * SS / (b[3] - b[1]))
        f = ImageFont.truetype(KAN if kind in (1,) else CHA, int(size * SS * k))
        d.text((cw * SS / 2, ch * SS / 2), s, font=f, fill=255, anchor="mm")
    a = np.asarray(c.resize((cw, ch), Image.BOX), np.float32) / 255
    r, q = divmod(i, 2)
    im[r * ch:(r + 1) * ch, q * cw:(q + 1) * cw] = a
worn = fnoise(1024, 2048, 60, 90, 5, 0.62)
im *= st(0.30, 0.46, worn) * (0.72 + 0.28 * fnoise(1024, 2048, 256, 512, 2))
Image.fromarray(to8(im)).save(os.path.join(OUT, "T_Barrier_Paint.png"))
print("barrier textures done")
