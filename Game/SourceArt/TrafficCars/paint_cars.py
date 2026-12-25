"""Draws the texture sheets of the civilian traffic in the cm coordinates of traffic_spec.py.

  python3.14 paint_cars.py [Sedan ...]

  T_Traffic_<Name>_C.png  colour; alpha = how much of it is the car's own paint (the game's colour goes there)
  T_Traffic_<Name>_N.png  normal, green down: shut lines, grilles, seals, ribs
  T_Traffic_<Name>_M.png  R occlusion (baked by build_cars.py x drawn), G roughness, B metal, A light (lamps, signs)

Glass is drawn as what is behind it: seats, heads, the far windows. The pillars carry the same picture under the paint, so the
game's parallax can slide it. Lettering and names are invented.
"""
import math
import os
import random
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter
sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import traffic_spec as TS
from traffic_spec import lerp, ss, ATLAS, PAD, SW, SWATCHES
FONTS = os.path.abspath(os.path.join(HERE, "..", "..", "..", "assets-src", "third_party", "fonts"))
OUT = os.path.join(HERE, "textures")
os.makedirs(OUT, exist_ok=True)
Q = 4        # supersampling


def font(px, bold=True):
    for root, _, fs in os.walk(FONTS):
        for f in sorted(fs):
            if f.lower().endswith((".ttf", ".otf")) and ("Bold" in f) == bold and "Italic" not in f:
                return ImageFont.truetype(os.path.join(root, f), max(4, int(px)))
    return ImageFont.truetype("/System/Library/Fonts/Helvetica.ttc", max(4, int(px)))


def blur(a, s):
    if s < 0.25:
        return a
    a = a.astype(np.float32)
    for ax in (0, 1):
        r = int(math.ceil(3 * s))
        if s < 4:
            k = np.exp(-0.5 * (np.arange(-r, r + 1) / s) ** 2)
            p = np.pad(a, [(r, r) if i == ax else (0, 0) for i in (0, 1)], mode="edge")
            n = a.shape[ax]
            a = sum(np.take(p, range(i, i + n), axis=ax) * w for i, w in enumerate(k / k.sum())).astype(np.float32)
        else:                                             # three box passes
            w = max(1, int(round(s)))
            for _ in range(3):
                p = np.pad(a, [(w + 1, w) if i == ax else (0, 0) for i in (0, 1)], mode="edge").astype(np.float64)
                c = np.cumsum(p, axis=ax)
                n = a.shape[ax]
                a = ((np.take(c, range(2 * w + 1, 2 * w + 1 + n), axis=ax) - np.take(c, range(0, n), axis=ax)) / (2 * w + 1)).astype(np.float32)
    return a


def rounded(pts, closed=False, r=5.0):
    """Shut lines turn corners in a curve: every corner becomes a short arc of at most r cm of each leg."""
    if len(pts) < 3:
        return pts
    out = [] if closed else [pts[0]]
    n = len(pts)
    for i in (range(n) if closed else range(1, n - 1)):
        a, b, c = pts[i - 1], pts[i], pts[(i + 1) % n]
        la, lc = math.dist(a, b), math.dist(b, c)
        ka, kc = min(r, la * 0.45) / max(la, 1e-6), min(r, lc * 0.45) / max(lc, 1e-6)
        p, q = (lerp(b[0], a[0], ka), lerp(b[1], a[1], ka)), (lerp(b[0], c[0], kc), lerp(b[1], c[1], kc))
        for t in (0, .2, .4, .6, .8, 1):
            out.append(tuple((1 - t) ** 2 * p[k] + 2 * t * (1 - t) * b[k] + t * t * q[k] for k in (0, 1)))
    return out if closed else out + [pts[-1]]


class Sheet(object):
    def __init__(self, V):
        self.V = V
        n = ATLAS
        self.col = np.zeros((n, n, 3), np.float32) + 0.02
        self.paint = np.zeros((n, n), np.float32)
        self.h = np.zeros((n, n), np.float32)       # cm
        self.ao = np.ones((n, n), np.float32)
        self.rough = np.full((n, n), 0.6, np.float32)
        self.metal = np.zeros((n, n), np.float32)
        self.em = np.zeros((n, n), np.float32)
        for i, (c, p, r, m) in enumerate((((.006, .006, .007), 0, .95, 0), ((.014, .014, .016), 0, .55, 0), ((.62, .63, .65), 0, .14, 1), ((.01, .01, .01), 0, .8, 0),
                                          ((.012, .012, .012), 0, .9, 0), ((.5, .5, .5), 1, .27, 0), ((.62, .62, .60), 0, .42, 0), ((.9, .42, .03), 0, .4, 0))):
            s = np.s_[V.sw_y:V.sw_y + SW, i * SW:(i + 1) * SW]
            self.col[s], self.paint[s], self.rough[s], self.metal[s] = c, p, r, m
        self.v = None

    # -- drawing in one view, cm coordinates
    def view(self, name):
        self.v = self.V.views[name]
        self.box = np.s_[self.v.y:self.v.y + self.v.hh, self.v.x:self.v.x + self.v.w]
        return self

    def base(self, paint=1.0, rough=0.27, col=(0.35, 0.35, 0.35), metal=0.0):
        self.col[self.box], self.paint[self.box], self.rough[self.box], self.metal[self.box] = col, paint, rough, metal

    def _pt(self, p):
        x, y = self.v.px(*p)
        return (x - self.v.x) * Q, (y - self.v.y) * Q

    def mask(self, fn):
        im = Image.new("L", (self.v.w * Q, self.v.hh * Q), 0)
        fn(ImageDraw.Draw(im))
        return np.asarray(im.resize((self.v.w, self.v.hh), Image.BOX), np.float32) / 255.0

    def poly(self, pts, r=0.0):
        """Filled polygon; r rounds its corners (cm)."""
        p = [self._pt(q) for q in pts]
        m = self.mask(lambda d: d.polygon(p, fill=255))
        if r > 0:
            k = r * self.v.scale * 0.55
            m = np.clip((blur(m, k) - 0.5) * k * 2.4 + 0.5, 0, 1)
        return m

    def rect(self, h0, h1, v0, v1, r=0.0):
        a, b = self._pt((h0, v0)), self._pt((h1, v1))
        x0, x1, y0, y1 = min(a[0], b[0]), max(a[0], b[0]), min(a[1], b[1]), max(a[1], b[1])
        return self.mask(lambda d: d.rounded_rectangle((x0, y0, x1, y1), r * self.v.scale * Q, fill=255))

    def disc(self, h, v, r, r2=0.0):
        c = self._pt((h, v))
        k = self.v.scale * Q

        def f(d):
            d.ellipse((c[0] - r * k, c[1] - r * k, c[0] + r * k, c[1] + r * k), fill=255)
            if r2:
                d.ellipse((c[0] - r2 * k, c[1] - r2 * k, c[0] + r2 * k, c[1] + r2 * k), fill=0)
        return self.mask(f)

    def line(self, pts, w, closed=False):
        p = [self._pt(q) for q in pts]
        if closed:
            p.append(p[0])
        ww = max(1, int(round(w * self.v.scale * Q)))

        def f(d):
            d.line(p, fill=255, width=ww, joint="curve")
            for x, y in p:
                d.ellipse((x - ww / 2, y - ww / 2, x + ww / 2, y + ww / 2), fill=255)
        return self.mask(f)

    def text(self, s, h, v, size, bold=True, squeeze=1.0):
        """Centred lettering; size is the cap height in cm."""
        f = font(size * self.v.scale * Q * 1.38, bold)
        x, y = self._pt((h, v))
        im = Image.new("L", (self.v.w * Q, self.v.hh * Q), 0)
        d = ImageDraw.Draw(im)
        if squeeze == 1.0:
            d.text((x, y), s, font=f, fill=255, anchor="mm")
        else:
            b = d.textbbox((0, 0), s, font=f, anchor="mm")
            t = Image.new("L", (b[2] - b[0] + 8, b[3] - b[1] + 8), 0)
            ImageDraw.Draw(t).text((4 - b[0], 4 - b[1]), s, font=f, fill=255, anchor="mm")
            t = t.resize((max(1, int(t.width * squeeze)), t.height), Image.LANCZOS)
            im.paste(t, (int(x - t.width / 2), int(y - t.height / 2)))
        return np.asarray(im.resize((self.v.w, self.v.hh), Image.BOX), np.float32) / 255.0

    def grid(self):
        """cm coordinates of every pixel of the view."""
        v = self.v
        px = np.arange(v.w) + 0.5 - PAD
        py = np.arange(v.hh) + 0.5 - PAD
        h = v.h0 + px / v.scale if v.hsign > 0 else v.h1 - px / v.scale
        return np.meshgrid(h, v.v1 - py / v.scale)

    def fill(self, m, col=None, paint=None, rough=None, metal=None, em=None, k=1.0):
        m = m * k
        b = self.box
        for a, val in ((self.paint, paint), (self.rough, rough), (self.metal, metal), (self.em, em)):
            if val is not None:
                a[b] = a[b] * (1 - m) + val * m
        if col is not None:
            c = np.asarray(col, np.float32)
            self.col[b] = self.col[b] * (1 - m[..., None]) + c * m[..., None]

    def raise_(self, m, cm, soft=0.0):
        """Lifts (or sinks) the masked area by cm, with an edge softened over soft cm."""
        self.h[self.box] += blur(m, soft * self.v.scale) * cm

    def dark(self, m, k, soft=0.0):
        self.ao[self.box] *= 1.0 - blur(m, soft * self.v.scale) * k

    def gap(self, pts, w=0.75, closed=False, deep=1.0):
        """A shut line: a dark slot with rounded shoulders and a soft shade around it."""
        pts = rounded(pts, closed)
        m = self.line(pts, w, closed)
        self.fill(m, (0.006, 0.006, 0.007), 0.0, 0.85, 0.0, k=0.94)
        self.raise_(self.line(pts, w * 1.9, closed), -0.35 * deep, 0.28)
        self.dark(self.line(pts, w * 2.6, closed), 0.30, 0.55)

    # -- finish
    def save(self):
        V = self.V
        k = {"side": 4.0}
        n = ATLAS
        # height -> normal, per view at its own scale
        nx, ny = np.zeros((n, n), np.float32), np.zeros((n, n), np.float32)
        for v in V.views.values():
            b = np.s_[v.y:v.y + v.hh, v.x:v.x + v.w]
            h = self.h[b]
            gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * 0.5 * v.scale
            gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * 0.5 * v.scale
            gx[:, (0, -1)] = 0
            gy[(0, -1), :] = 0
            nx[b], ny[b] = -gx, -gy
        z = 1.0 / np.sqrt(1 + nx * nx + ny * ny)
        N = np.stack([nx * z * 0.5 + 0.5, ny * z * 0.5 + 0.5, z * 0.5 + 0.5], -1)
        ao = self.ao
        p = os.path.join(HERE, "ao", V.name + ".png")
        if os.path.isfile(p):
            im = Image.open(p).convert("L").resize((n, n), Image.BICUBIC)
            a = np.array(im, np.float32) / 255.0
            for v in V.views.values():         # the bake has only the car's left half: the ends are the same mirrored
                if v.haxis == 1:
                    b = np.s_[v.y:v.y + v.hh, v.x:v.x + v.w]
                    a[b] = np.maximum(a[b], a[b][:, ::-1])
            d = V.views["decal"] if "decal" in V.views else None       # lettering is not in the bake; the flank it lies on is about this open
            if d is not None:
                a[d.y:d.y + d.hh, d.x:d.x + d.w] = 0.94
            ao = ao * np.clip(0.12 + 0.98 * a ** 1.1, 0, 1)
        to8 = lambda a: np.clip(np.round(a * 255), 0, 255).astype(np.uint8)
        srgb = np.where(self.col <= 0.0031308, self.col * 12.92, 1.055 * np.power(np.maximum(self.col, 1e-6), 1 / 2.4) - 0.055)
        for s, a in (("C", np.dstack([srgb, self.paint])), ("N", N), ("M", np.dstack([ao, self.rough, self.metal, self.em]))):
            Image.fromarray(to8(a)).save(os.path.join(OUT, "T_Traffic_%s_%s.png" % (V.name, s)))
        print("painted", V.name)


# ------------------------------------------------------------------------------------------------ shared details

GLASS_R = 0.045
BLACK = (0.010, 0.010, 0.011)


def cabin_side(S, z_belt, z_roof, x_front, rows, floor=None, busy=True, seed=1, bright=1.0):
    """What the eye finds behind side glass: the light of the far windows, seat backs and heads against it, darker below."""
    X, Z = S.grid()
    t = np.clip((Z - z_belt) / (z_roof - z_belt), 0, 1)
    c = np.zeros(X.shape + (3,), np.float32)
    far = np.array((0.105, 0.118, 0.130), np.float32) * bright * (0.35 + 0.65 * ss_np(t * 1.3))[..., None]
    c += far
    S.col[S.box] = c
    rnd = random.Random(seed)
    dark = (0.012, 0.012, 0.013)
    for i, x in enumerate(rows):
        seat = [(x + 9, z_belt - 14), (x + 1, z_belt + 6), (x - 5, z_belt + 21), (x - 15, z_belt + 21), (x - 12, z_belt - 14)]
        S.fill(S.poly(seat, 3), dark, k=0.93)
        S.fill(S.rect(x - 17, x - 7, z_belt + 21, z_belt + 33, 3), dark, k=0.93)
        S.fill(S.rect(x - 13.4, x - 10.8, z_belt + 14, z_belt + 25), dark, k=0.93)
        if i == 0 and busy:      # the driver: shoulder, head, an arm on the wheel
            sk = (0.050, 0.034, 0.026)
            S.fill(S.poly([(x + 16, z_belt - 14), (x + 11, z_belt + 9), (x + 2, z_belt + 16), (x - 7, z_belt + 14), (x - 8, z_belt - 14)], 4), (0.020, 0.022, 0.030), k=0.96)
            S.fill(S.disc(x + 3.5, z_belt + 26, 8.6), sk, k=0.96)
            S.fill(S.poly([(x + 9, z_belt + 29), (x + 6, z_belt + 36), (x - 3, z_belt + 36), (x - 7, z_belt + 26), (x - 4, z_belt + 20), (x + 1, z_belt + 28)], 2.5), (0.010, 0.008, 0.007), k=0.96)
            S.fill(S.line([(x + 10, z_belt + 6), (x + 30, z_belt + 3), (x + 40, z_belt + 6)], 7), (0.020, 0.022, 0.030), k=0.96)
            S.fill(S.line([(x + 38, z_belt - 6), (x + 45, z_belt + 13)], 2.6), dark, k=0.96)


def ss_np(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


def glaze(S, m, seal=1.6, rubber=True):
    """Turns the masked area into glass set in a black seal, a hair below the panel."""
    if rubber:
        ring = np.clip(blur(m, seal * S.v.scale * 0.45) * 3.2, 0, 1) * (1 - m)
        S.fill(ring, BLACK, 0.0, 0.42, 0.0)
    b = S.box
    S.paint[b] *= 1 - m
    S.rough[b] = S.rough[b] * (1 - m) + GLASS_R * m
    S.metal[b] *= 1 - m
    S.raise_(m, -0.35, 0.25)
    S.dark(np.clip(blur(m, 1.2 * S.v.scale) * 4 * (1 - blur(m, 1.0 * S.v.scale)), 0, 1) * m, 0.35)


def frit(S, m, w):
    """The black dotted band printed round bonded glass."""
    inner = (blur(m, w * S.v.scale * 0.6) > 0.93).astype(np.float32)
    band = np.clip(m - blur(inner, 0.6), 0, 1)
    S.fill(band, (0.004, 0.004, 0.005), rough=0.06)


def plate(S, h, v, s):
    m = S.rect(h - 23, h + 23, v - 5.2, v + 5.2, 0.9)
    S.fill(m, (0.60, 0.61, 0.60), 0.0, 0.35, 0.0)
    S.fill(S.line([(h - 22, v - 4.3), (h + 22, v - 4.3), (h + 22, v + 4.3), (h - 22, v + 4.3)], 0.35, True), (0.02, 0.05, 0.12))
    S.fill(S.text(s, h, v, 6.0, squeeze=0.95), (0.015, 0.03, 0.07))


def grille(S, m, kind="slats", pitch=2.6, col=(0.012, 0.012, 0.013)):
    H, Z = S.grid()
    S.fill(m, col, 0.0, 0.5, 0.0)
    if kind == "slats":
        w = 0.5 + 0.5 * np.cos(Z / pitch * 2 * math.pi)
    else:
        w = np.maximum(np.cos((H + Z * 1.0) / pitch * math.pi) ** 8, np.cos((H - Z * 1.0) / pitch * math.pi) ** 8)
    S.fill(m * ss_np(w * 1.6 - 0.5), (0.045, 0.045, 0.05), rough=0.4)
    S.dark(m * (1 - ss_np(w * 1.6 - 0.2)), 0.65)
    S.h[S.box] += m * w * 0.5
    S.dark(np.clip(blur(m, 1.6 * S.v.scale), 0, 1) * m * (1 - blur(m, 1.6 * S.v.scale)) * 2.5, 0.6)


def lamp(S, m, kind, seed=0):
    """Lamp unit behind clear plastic. kind: head, tail, amber."""
    H, Z = S.grid()
    S.dark(np.clip(blur(m, 0.6 * S.v.scale) * 2, 0, 1) * (1 - m), 0.5)
    S.raise_(m, 0.35, 0.35)
    edge = 1 - blur(m, 0.9 * S.v.scale)
    if kind == "head":
        S.fill(m, (0.05, 0.052, 0.056), 0.0, 0.05, 0.0, 0.0)
        S.fill(m * np.clip(edge * 2.2, 0, 1), (0.012, 0.012, 0.013))
    elif kind == "tail":
        S.fill(m, (0.20, 0.004, 0.006), 0.0, 0.10, 0.0, 0.10)
        # moulded prisms
        pr = 0.5 + 0.5 * np.cos(H * 2 * math.pi / 1.3) * np.cos(Z * 2 * math.pi / 1.3)
        S.fill(m * pr, (0.42, 0.012, 0.014), k=0.55)
        S.fill(m * np.clip(edge * 2.2, 0, 1), (0.05, 0.002, 0.002), em=0.02)
    else:
        S.fill(m, (0.55, 0.18, 0.012), 0.0, 0.12, 0.0, 0.0)


def projector(S, h, v, r, em=1.0):
    S.fill(S.disc(h, v, r * 1.35), (0.16, 0.16, 0.17), 0.0, 0.12, 0.8)
    S.fill(S.disc(h, v, r * 1.08), (0.008, 0.008, 0.009), metal=0.0)
    S.fill(S.disc(h, v, r * 0.92), (0.80, 0.86, 0.95), em=em, rough=0.05)
    core = S.disc(h, v, r * 0.45, r * 0.3)                # hot in the middle, darker towards the bezel
    S.fill(S.disc(h, v, r * 0.92) * (1 - core), (0.30, 0.34, 0.40), em=em * 0.45, k=0.75)


def tail_glow(S, m, em):
    """Lit strip inside a lamp: hot in the middle, falling off into the red."""
    c = np.clip(blur(m, 0.35 * S.v.scale), 0, 1)
    S.fill(c, (0.95, 0.020, 0.016), em=em)
    core = np.clip(blur(m, 0.8 * S.v.scale) * 2 - 1, 0, 1)
    S.fill(core, (1.0, 0.10, 0.05), em=min(1, em * 1.25), k=0.7)


def flake(S, amp=0.03):
    """Tiny unevenness of a used car's paint so highlights are not ruler straight."""
    rng = np.random.default_rng(3)
    b = S.box
    g = rng.standard_normal(S.h[b].shape).astype(np.float32)
    S.h[b] += blur(g, 9.0) * amp


def dirt(S, z0, z1, k=0.5, seed=5):
    """Road film low on the flanks, thrown up behind the wheels."""
    H, Z = S.grid()
    rng = np.random.default_rng(seed)
    n = blur(rng.standard_normal(H.shape).astype(np.float32), 7) * 8
    m = np.clip((z1 - Z) / (z1 - z0), 0, 1) ** 1.6
    if S.v.haxis == 0:
        for x in S.V.hubx:
            m = np.maximum(m, 0.75 * np.exp(-((H - (x - S.V.wheel_r - 14)) / 22.0) ** 2) * np.clip((z1 + 14 - Z) / (z1 + 14 - z0), 0, 1) ** 1.3)
    m = np.clip(m * (0.85 + 0.35 * n), 0, 1) * k
    glass = (S.rough[S.box] < 0.12)
    m = np.where(glass, 0, m)
    S.fill(m, (0.10, 0.085, 0.068), rough=0.72)
    S.paint[S.box] *= 1 - m * 0.75


# ------------------------------------------------------------------------------------------------ cars

def paint_car(V):
    S = Sheet(V)
    lf, lr, ra = V.lf, V.lr, V.wheel_r + V.arch
    seed = sum(map(ord, V.name))
    hatch, taxi, pol = V.name == "Hatchback", V.name == "Taxi", V.name == "Police"
    # ---- flank
    S.view("side").base()
    flake(S)
    X, Z = S.grid()
    # a pressed line under the handles and one above the sill
    for za, dz, amp in ((0.60, 2.2, 0.45), (0.22, 2.6, -0.5)):
        zl = [(x, lerp(V.zsill(x), V.ztop(x), za) + 3.0 * (x + lr) / (lf + lr)) for x in range(int(-lr + 34), int(lf - 40), 8)]
        m = S.line(zl, dz)
        S.raise_(m, amp, 0.5)
    if V.cladding:
        lo = S.poly([(-lr - 5, 0)] + [(x, V.zsill(x) + 11) for x in range(int(-lr), int(lf) + 1, 10)] + [(lf + 5, 0)])
        for hx in V.hubx:
            lo = np.maximum(lo, S.disc(hx, V.wheel_r, ra + 6.6))
        S.fill(lo, (0.020, 0.020, 0.021), 0.0, 0.62)
        S.raise_(lo, 0.5, 0.25)
    else:
        sk = S.poly([(V.hubx[1] + ra + 2, 0)] + [(x, V.zsill(x) + 5.5) for x in range(int(V.hubx[1] + ra + 2), int(V.hubx[0] - ra - 1), 10)] + [(V.hubx[0] - ra - 2, 0)])
        S.fill(sk, (0.018, 0.018, 0.019), 0.0, 0.5)
        S.raise_(sk, -0.5, 0.2)
    fd, bp, rd = V.doors
    zt = lambda x: V.ztop(x) + 3
    zb = lambda x: V.zsill(x) + (12.5 if V.cladding else 7.5)
    # front door, rear door (its back edge runs over the wheel arch)
    S.gap([(fd - 4, zt(fd)), (fd, 74), (fd + 1.0, 56), (fd - 3, zb(fd) + 7), (fd - 10, zb(fd)), (bp + 6, zb(bp)), (bp + 1, zb(bp) + 5), (bp, 60), (bp + 1, zt(bp))])
    ax = V.hubx[1]
    arc = [(ax + (ra + 6.0) * math.cos(t), V.wheel_r + (ra + 6.0) * math.sin(t)) for t in np.linspace(0.35, 1.02, 9)]
    S.gap([(bp + 1, zb(bp)), (ax + ra + 13, zb(bp)), arc[0]] + arc[1:] + [(rd + 3, 82), (rd - 1, zt(rd))])
    # wing to bumper, front and rear
    fx = V.hubx[0] + ra
    S.gap([(fx - 7, 62), (fx + 9, 61), (lf - 20, 62.5), (lf, 63)], 0.6, deep=0.6)
    S.gap([(-lr, 64), (-lr + 18, 63), (V.hubx[1] - ra + 6, 60)], 0.6, deep=0.6)
    # bonnet edge
    S.gap([(fd + 12, V.ztop(fd + 12) - 3.6), (150, V.ztop(150) - 4.4), (lf - 34, V.ztop(lf - 34) - 4.0)], 0.7, deep=0.7)
    # fuel flap
    S.gap([(rd - 22, 80), (rd - 22, 91), (rd - 35, 91), (rd - 35, 80)], 0.45, closed=True, deep=0.7)
    # handles: the recess behind each grip
    for x in (bp + 13, rd + 14):
        z = V.ztop(x) - 17
        m = S.rect(x - 10, x + 10, z - 3.1, z + 3.4, 3.0)
        S.raise_(m, -1.0, 0.6)
        S.dark(m, 0.55, 0.4)
    S.fill(S.disc(bp + 13 + 13, V.ztop(bp + 13) - 17, 0.9), (0.05, 0.05, 0.055), 0.0, 0.3, 0.8)
    # side repeater and lamps that wrap round the corners
    S.fill(S.rect(fd + 8, fd + 14, 66, 68, 0.8), (0.5, 0.18, 0.02), 0.0, 0.2)
    hz = {"wide": (69.5, 61.5), "square": (71, 58), "tall": (69, 57)}[V.lamp]
    lx = lf - (34 if not hatch else 30)
    m = S.poly([(lf + 3, hz[0] - 4), (lx + 8, hz[0]), (lx, hz[0] - 1.2), (lx + 10, hz[1]), (lf + 3, hz[1] - .5)], 1.2)
    lamp(S, m, "head")
    S.fill(S.poly([(lx + 4, hz[0] - 1.6), (lx + 10, hz[1] + 1), (lx + 15, hz[1] + 1), (lx + 11, hz[0] - 1.6)], 0.6) * m, (0.55, 0.17, 0.01), rough=0.1)
    if hatch:
        tz = (93, 72)
    else:
        tz = (96, 82) if taxi else (97, 87)
    tx = -lr + (24 if not hatch else 21)
    m = S.poly([(-lr - 3, tz[0]), (tx - 5, tz[0]), (tx, tz[0] - 2), (tx - 9, tz[1]), (-lr - 3, tz[1])], 1.2)
    lamp(S, m, "tail")
    if hatch:                                             # the lit bar comes round the corner; the bumper is black plastic all the way
        tail_glow(S, S.rect(-lr - 3, tx - 7, 88.2, 92.2) * m, 0.95)
        low = S.poly([(-lr - 5, 10), (-lr - 5, 48), (V.hubx[1] - ra + 3, 48), (V.hubx[1] - ra + 3, 10)])
        S.fill(low, (0.018, 0.018, 0.019), 0.0, 0.6)
        S.raise_(low, 0.5, 0.3)
    else:
        S.fill(S.poly([(-lr - 3, tz[1] + 5), (tx - 12, tz[1] + 5), (tx - 11, tz[1] + 1), (-lr - 3, tz[1] + 1)]) * m, (0.6, 0.02, 0.02), em=0.25)
    S.fill(S.rect(-lr + 20, -lr + 26, 47, 49.4, 0.5), (0.30, 0.006, 0.006), 0.0, 0.2)
    S.dark(S.rect(-lr - 3, lf + 3, 14, 21), 0.5, 3)
    if taxi:       # a chequer row along the belt
        for i in range(-24, 12):
            x = i * 6.0
            for j in (0, 1):
                if (i + j) % 2 == 0 and x < fd + 2:
                    z0 = V.ztop(x + 3) - 11.5 + j * 3.0
                    S.fill(S.rect(x, x + 6, z0, z0 + 3.0), (0.012, 0.012, 0.012), 0.0, 0.3)
    dirt(S, 18, 52, 0.42, seed)

    # ---- glass house, seen from the side
    S.view("gside").base()
    zr = V.gh_ztop
    zbel = V.gh_z + 4
    cabin_side(S, zbel, zr, 60, (30, -62), seed=seed)
    S.paint[S.box] = 1.0
    top = lambda x: V.roof(x) - 9.0
    f0 = V.ws(zbel + 1) - 17
    f1 = min(V.ws(top(20)) - 8, 40)
    b0, b1 = V.b_pillar
    r0 = V.rw(zbel + 1) + (26 if not hatch else 30)
    r1 = V.rw(V.gh_ztop - 14) + (18 if not hatch else 26)
    zbe = lambda x: max(zbel + 0.5, V.ztop(x) + 1.2)
    whole = S.poly([(f0, zbe(f0))] + [(f1 + 2, top(f1) - 4)] + [(x, top(x)) for x in range(int(f1) - 6, int(r1), -10)] + [(r1, top(r1) - 1), (r0, zbe(r0))], 3)
    glaze(S, whole, 1.8)
    if not hatch and not pol:       # bright strip under the glass
        S.fill(S.line([(f0, zbe(f0) - 1.7), (r0, zbe(r0) - 1.7)], 0.9), (0.6, 0.61, 0.63), 0.0, 0.18, 1.0)
    pil = S.poly([(b1 + 1, zbe(b1) - 2), (b1 - 3, top(b1) + 2), (b0 - 3, top(b0) + 2), (b0 + 1, zbe(b0) - 2)]) * np.clip(whole * 2, 0, 1)
    S.fill(pil, (0.007, 0.007, 0.008), 0.0, 0.10)
    q0 = r0 + 20
    S.fill(S.line([(q0, zbe(q0) - 2), (q0 + 2, top(q0) + 2)], 2.0) * whole, (0.007, 0.007, 0.008), 0.0, 0.25)
    # lower edge of the drop glass and the door frame
    S.gap([(f0 + 4, zbe(f0) + 1), (f1 + 6, top(f1) + 0.5), (f1 - 6, top(f1) + 4.2), (b0 + 1, top(b0) + 4.6), (b0 - 1, zbe(b0) - 6)], 0.55, deep=0.6)
    S.gap([(b0 - 2, top(b0) + 4.6), (r1 + 8, top(r1) + 4.0), (r1 - 2, top(r1) - 2), (rd + 6, zbe(rd) - 4)], 0.55, deep=0.6)
    S.gap([(V.ws(V.gh_ztop - 6) - 4, V.roof(20) - 4.6), (0, V.roof(0) - 4.8), (r1, V.roof(r1) - 4.8)], 0.8)     # roof gutter
    S.dark(S.rect(-lr, 120, V.gh_z - 6, V.gh_z + 3.6), 0.75, 1.2)
    # ---- windscreen
    S.view("gfront").base()
    H, D = S.grid()
    ln = S.v.v1 - 8
    t = np.clip(D / ln, 0, 1)
    S.col[S.box] = (np.array((0.052, 0.058, 0.066)) * (0.25 + 1.0 * ss_np(t * 1.2))[..., None])
    for y in (34, -34):
        S.fill(S.poly([(y - 20, ln * .22), (y - 20, ln * .52), (y - 14, ln * .60), (y + 14, ln * .60), (y + 20, ln * .52), (y + 20, ln * .22)], 5), (0.013, 0.013, 0.014))
        S.fill(S.rect(y - 11, y + 11, ln * .62, ln * .77, 4), (0.013, 0.013, 0.014))
    S.fill(S.poly([(12, ln * .2), (16, ln * .50), (26, ln * .58), (42, ln * .58), (52, ln * .50), (56, ln * .2)], 5), (0.022, 0.024, 0.032))     # driver
    S.fill(S.disc(34, ln * .69, 9.4), (0.055, 0.037, 0.028))
    S.fill(S.poly([(24, ln * .70), (25, ln * .80), (43, ln * .80), (44, ln * .70), (40, ln * .755), (28, ln * .755)], 2), (0.010, 0.008, 0.007))
    S.fill(S.disc(34, ln * .30, 17, 14.6), (0.008, 0.008, 0.008))
    S.fill(S.poly([(-84, -6), (-84, ln * .17), (-20, ln * .20), (18, ln * .235), (52, ln * .235), (84, ln * .17), (84, -6)], 2), (0.017, 0.017, 0.018))       # dash
    S.fill(S.rect(-8, 8, ln * .90, ln * .97, 2), (0.01, 0.01, 0.01))
    wt = V.gh_top / V.gh_base
    m = S.poly([(-74, 1), (-74 * wt - 3, ln - 2), (74 * wt + 3, ln - 2), (74, 1)], 5)
    glaze(S, m, 1.6)
    frit(S, m, 4.5)
    S.fill(S.rect(-84, 84, -6, 1.5), (0.010, 0.010, 0.011), 0.0, 0.7)
    # ---- rear screen
    S.view("grear").base()
    H, D = S.grid()
    ln = S.v.v1 - 8
    t = np.clip(D / ln, 0, 1)
    S.col[S.box] = (np.array((0.060, 0.066, 0.074)) * (0.2 + 1.0 * ss_np(t * 1.3))[..., None])
    for y in (38, 0, -38):
        S.fill(S.rect(y - (12 if y else 9), y + (12 if y else 9), ln * .30, ln * .58, 4), (0.011, 0.011, 0.012))
    S.fill(S.disc(34, ln * .66, 7.5), (0.018, 0.013, 0.011))
    S.fill(S.rect(-84, 84, -6, ln * .30, 2), (0.013, 0.013, 0.014))
    m = S.poly([(-68, 2), (-66 * wt - 4, ln - 3), (66 * wt + 4, ln - 3), (68, 2)], 5)
    glaze(S, m, 1.5)
    for i in range(1, 11):          # heating wires
        S.fill(S.line([(-62, ln * (.08 + .083 * i)), (62, ln * (.08 + .083 * i))], 0.28) * m, (0.10, 0.045, 0.02), k=0.55)
    frit(S, m, 4.0)
    if hatch:
        S.fill(S.line([(4, 3), (-34, 12)], 1.7), (0.01, 0.01, 0.01), 0.0, 0.5)
        S.raise_(S.line([(4, 3), (-34, 12)], 1.7), 0.8, 0.2)
    # ---- roof
    S.view("roof").base()
    for y in (49, -49):
        S.gap([(V.roof.p[-1][0] - 20, y), (r1 - 12, y)], 1.0)
    if hatch:
        for y in (54, -54):
            m = S.line([(10, y), (r1 + 6, y)], 3.0)
            S.fill(m, (0.02, 0.02, 0.021), 0.0, 0.45)
            S.raise_(m, 2.0, 0.6)
    # ---- bonnet, boot lid
    S.view("top").base()
    flake(S)
    hw = V.half
    S.gap([(V.ws(V.gh_z) - 4, -hw + 13), (150, -hw + 9), (lf - 38, -hw + 14), (lf - 17, -hw + 34), (lf - 9, 0), (lf - 17, hw - 34), (lf - 38, hw - 14), (150, hw - 9), (V.ws(V.gh_z) - 4, hw - 13)], 1.0)
    m = S.rect(V.ws(V.gh_z) - 14, V.ws(V.gh_z) + 11, -hw + 12, hw - 12, 3)
    grille(S, m, "slats", 3.0)
    if not hatch:
        xb = V.rw(V.gh_z)
        S.gap([(xb + 4, -hw + 17), (-lr + 30, -hw + 13), (-lr + 4, -hw + 15)], 1.0)
        S.gap([(xb + 4, hw - 17), (-lr + 30, hw - 13), (-lr + 4, hw - 15)], 1.0)
        S.gap([(xb - 1, -hw + 17), (xb - 1, hw - 17)], 1.0)
    # ---- nose
    S.view("front").base()
    X, Z = S.grid()
    g0, g1 = {"wide": (47, 61), "square": (47, 66), "tall": (43, 60)}[V.lamp]
    lw = 60 if V.lamp != "tall" else 64
    low = S.poly([(-96, 0), (-96, 30), (-74, 31), (-60, 27), (60, 27), (74, 31), (96, 30), (96, 0)], 1.5)
    S.fill(low, (0.018, 0.018, 0.019), 0.0, 0.6)
    S.raise_(low, -0.6, 0.3)
    grille(S, S.poly([(-56, 21), (-62, 30), (-50, 40), (50, 40), (62, 30), (56, 21)], 2), "slats", 3.2)
    if V.lamp == "wide":
        g = S.poly([(-46, 49), (-52, 60), (52, 60), (46, 49)], 2.5)
        grille(S, g, "slats", 2.4)
        S.fill(np.clip(S.line([(-46, 49), (-52, 60), (52, 60), (46, 49)], 1.3, True), 0, 1), (0.6, 0.61, 0.63), 0.0, 0.16, 1.0)
        hp = [(54, 60.5), (90, 65), (96, 64), (96, 56), (84, 53.5), (58, 53.5)]
    elif V.lamp == "square":
        g = S.rect(-50, 50, 48, 66, 2)
        grille(S, g, "mesh", 3.4)
        S.fill(S.line([(-50, 48), (-50, 66), (50, 66), (50, 48)], 1.6, True), (0.6, 0.61, 0.63), 0.0, 0.16, 1.0)
        hp = [(55, 67), (92, 68), (96, 66), (96, 53), (57, 51)]
    else:
        g = S.poly([(-34, 53), (-40, 60), (40, 60), (34, 53)], 2)
        grille(S, g, "slats", 2.2)
        hp = [(56, 60), (74, 66.5), (90, 68), (96, 67), (96, 56), (62, 51)]
    for s in (1, -1):
        m = S.poly([(h * s, v) for h, v in hp], 2.2)
        lamp(S, m, "head")
        cz = sum(v for _, v in hp) / len(hp)
        projector(S, s * 66, cz - 0.6, 4.3)
        projector(S, s * 78, cz + 0.8, 3.5, 0.55)
        S.fill(S.line([(s * (hp[0][0] + 3), hp[-1][1] + 1.6), (s * 90, hp[-2][1] + 1.6)], 1.3) * m, (0.85, 0.9, 1.0), em=0.8)
        S.fill(S.rect(*sorted((s * 86, s * 93)), cz - 3, cz + 4, 1) * m, (0.6, 0.2, 0.015), rough=0.1)
        # lower intake with a fog lamp
        m = S.poly([(s * 68, 34), (s * 72, 45), (s * 86, 46), (s * 89, 35)], 2)
        grille(S, m, "slats", 2.6)
        projector(S, s * 78, 39.5, 2.7, 0.0)
        S.gap([(s * 96, 48.5), (s * 88, 49), (s * 60, 46.5)], 0.5, deep=0.5)
    m = S.poly([(0, 58.6), (3.6, 55), (0, 51.4), (-3.6, 55)], 0.4)         # plain lozenge badge
    S.fill(m, (0.65, 0.66, 0.68), 0.0, 0.14, 1.0)
    S.raise_(m, 0.5, 0.2)
    plate(S, 0, 36, {"Sedan": "7 KVN 208", "Hatchback": "4 RBD 551", "Taxi": "T 1183 C", "Police": "P 07 RFT"}[V.name])
    S.dark(S.rect(-96, 96, 14, 24), 0.6, 2)
    dirt(S, 18, 50, 0.35, seed + 1)
    # ---- tail
    S.view("rear").base()
    pz = 62 if hatch else 52
    low = S.poly([(-96, 0), (-96, 34), (-70, 35), (-60, 40), (60, 40), (70, 35), (96, 34), (96, 0)], 1.5) if not hatch else S.rect(-96, 96, 0, 48)
    S.fill(low, (0.018, 0.018, 0.019), 0.0, 0.6)
    S.raise_(low, 0.5, 0.3)
    S.dark(S.rect(-60, 60, 14, 26, 2), 0.7, 1.5)
    if hatch:
        S.gap([(-62, 100), (-72, 80), (-66, 56), (-56, 51), (56, 51), (66, 56), (72, 80), (62, 100)], 0.9)
        tp = [(62, 92), (96, 94), (96, 72), (74, 72), (69, 81)]
    else:
        S.gap([(-72, 104), (-74, 92), (-66, 64), (66, 64), (74, 92), (72, 104)], 0.9)
        S.gap([(-96, 63), (-74, 63), (74, 63), (96, 63)], 0.6, deep=0.6)
        tp = [(44, 97), (96, 97), (96, 86), (50, 87)] if not taxi else [(52, 97), (96, 98), (96, 80), (52, 80)]
    rc = S.rect(-32, 32, pz - 8.5, pz + 9, 3)            # number plate recess
    S.raise_(rc, -1.4, 0.8)
    S.dark(rc, 0.45, 0.8)
    for s in (1, -1):
        m = S.poly([(h * s, v) for h, v in tp], 1.8)
        lamp(S, m, "tail")
        if V.tail_style == "bar":
            tail_glow(S, S.line([(s * 52, 92), (s * 92, 92)], 1.8), 0.9)
            tail_glow(S, S.line([(s * 92, 92), (s * 90, 88.4)], 1.5), 0.8)
        elif V.tail_style == "corner":
            tail_glow(S, S.line([(s * 69, 89.3), (s * 90, 90.3), (s * 89.5, 76)], 2.2), 0.95)
            S.fill(S.rect(*sorted((s * 76, s * 84)), 75.5, 79, 1) * m, (0.62, 0.62, 0.62), rough=0.1, em=0.0)
        else:
            for q in (65, 77):
                tail_glow(S, S.disc(s * q, 90, 4.4, 2.6), 0.9)
            S.fill(S.rect(*sorted((s * 54, s * 58.5)), 83, 95, 1) * m, (0.62, 0.2, 0.015), em=0.0)
        S.fill(S.rect(*sorted((s * 70, s * 86)), 40.5, 43.5, 1), (0.26, 0.006, 0.006), 0.0, 0.15)
    if V.tail_style == "bar":
        m = S.rect(-46, 46, 90, 94.6, 1.6)
        S.fill(m, (0.012, 0.012, 0.013), 0.0, 0.10)
        tail_glow(S, S.line([(-44, 92.2), (44, 92.2)], 0.9), 0.55)
    S.fill(S.line([(-26, pz + 8), (26, pz + 8)], 1.1), (0.55, 0.56, 0.58) if not hatch else (0.02, 0.02, 0.02), 0.0, 0.2, 1.0 if not hatch else 0)
    for q in (-14, 14):       # plate lights
        S.fill(S.rect(q - 2, q + 2, pz + 5.8, pz + 7.0, 0.4), (0.8, 0.8, 0.72), em=0.35)
    plate(S, 0, pz, {"Sedan": "7 KVN 208", "Hatchback": "4 RBD 551", "Taxi": "T 1183 C", "Police": "P 07 RFT"}[V.name])
    badge = {"Sedan": "MERIDEL 24", "Hatchback": "PIPIT", "Taxi": "", "Police": "INTERCEPT"}[V.name]
    if badge:
        m = S.text(badge, -46 if not hatch else -40, 80 if not hatch else 74, 3.0)
        S.fill(m, (0.62, 0.63, 0.65), 0.0, 0.18, 1.0)
        S.raise_(m, 0.3, 0.1)
    dirt(S, 18, 60, 0.45, seed + 2)
    # ---- lettering
    S.view("decal").base(0.0, 0.3, (0.3, 0.3, 0.3))
    if taxi:
        S.fill(S.rect(0, 60, 0, 14), (0.95, 0.62, 0.16), em=0.55, rough=0.3)
        S.fill(S.text("TAXI", 30, 7, 7.6), (0.02, 0.012, 0.004), em=0.0)
        S.base_rect((0, 150, 18, 48), None)
        S.fill(S.rect(0, 150, 18, 48), None, 1.0, 0.27)
        S.fill(S.text("HARBOUR CAB", 90, 37, 10.5), (0.010, 0.010, 0.012), 0.0, 0.32)
        S.fill(S.text("CALL 555 0142", 90, 24, 4.6, False), (0.010, 0.010, 0.012), 0.0, 0.32)
    if pol:
        for a, b, c in ((70, 120, (0.02, 0.12, 1.0)), (130, 180, (1.0, 0.015, 0.02))):
            S.fill(S.rect(a, b, 0, 16), c, em=0.8, rough=0.1)
        S.fill(S.rect(120, 130, 0, 16), (0.02, 0.02, 0.02), em=0.0)
        S.fill(S.rect(0, 200, 17, 50), None, 1.0, 0.27)
        S.fill(S.poly([(0, 21), (150, 21), (150, 45), (12, 45)]), (0.62, 0.63, 0.65), 0.0, 0.3)
        S.fill(S.poly([(0, 18.5), (150, 18.5), (150, 21), (0, 21)]), (0.02, 0.12, 0.55), 0.0, 0.3)
        S.fill(S.text("PATROL", 82, 33, 14.5, squeeze=1.25), (0.012, 0.03, 0.12), 0.0, 0.3)
    S.save()


Sheet.base_rect = lambda self, r, c: None


# ------------------------------------------------------------------------------------------------ van, truck, bus

def paint_van(V):
    S = Sheet(V)
    ra = V.wheel_r + V.arch
    S.view("side").base(rough=0.32)
    flake(S)
    lf, lr = V.lf, V.lr
    # cab window first (its picture sits under the paint)
    X, Z = S.grid()
    cab = (X > 20).astype(np.float32)
    old = S.col[S.box].copy()
    cabin_side(S, 128, 205, 100, (62,), seed=9)
    S.col[S.box] = S.col[S.box] * cab[..., None] + old * (1 - cab[..., None])
    m = S.poly([(160, 127), (124, 170), (106, 192), (96, 196), (36, 196), (36, 127)], 4)
    glaze(S, m, 2.0)
    S.fill(S.line([(120, 126), (120, 172)], 2.2) * m, BLACK, rough=0.4)
    # doors
    S.gap([(26, 214), (26, 36), (118, 36), (131, 44), (132, 72), (168, 122), (126, 176), (104, 204), (92, 212), (26, 214)], 0.9)
    S.gap([(18, 218), (18, 34), (-98, 34), (-98, 218)], 0.9, True)
    m = S.rect(-245, 14, 104.5, 107.5, 1)            # slide rail
    S.fill(m, (0.02, 0.02, 0.02), 0, 0.5)
    S.raise_(m, -1.2, 0.3)
    S.gap([(-262, 226), (-262, 34)], 1.2)
    for a, b in ((-236, -118), (-84, 6)):            # pressed panels where windows would go
        m = S.rect(a, b, 124, 200, 8)
        S.raise_(m, -1.6, 1.6)
    S.raise_(S.rect(-250, 20, 66, 84, 4), 1.1, 1.4)
    S.gap([(-262, 222), (100, 224)], 1.1)
    for z in (112,):
        S.fill(S.rect(48, 72, z - 3.6, z + 3.6, 3), (0.02, 0.02, 0.02), 0, 0.5, k=0.9)
        S.raise_(S.rect(48, 72, z - 3.6, z + 3.6, 3), -1.0, 0.6)
    low = S.poly([(-270, 0), (-270, 50), (V.hubx[1] - ra - 6, 50), (V.hubx[1] - ra - 6, 38), (V.hubx[0] + ra + 2, 38), (V.hubx[0] + ra + 6, 70), (275, 70), (275, 0)])
    S.fill(low, (0.020, 0.020, 0.021), 0, 0.6)
    S.raise_(low, 0.6, 0.3)
    m = S.poly([(272, 96), (232, 112), (228, 104), (246, 86), (272, 82)], 2)
    lamp(S, m, "head")
    m = S.poly([(272, 78), (240, 80), (240, 76), (272, 74)], 1)
    S.fill(m, (0.5, 0.17, 0.01), 0, 0.12)
    m = S.rect(-264, -254, 82, 128, 2)
    lamp(S, m, "tail")
    for hx in range(-230, 240, 58):                  # side markers
        S.fill(S.rect(hx - 3, hx + 3, 57, 59.5, 0.8), (0.55, 0.19, 0.01), 0, 0.2, em=0.25)
    dirt(S, 28, 86, 0.5, 3)
    S.view("front").base(rough=0.32)
    H, Z = S.grid()
    z0, z1 = 120, 217
    t = np.clip((Z - z0) / (z1 - z0), 0, 1)
    glass = np.array((0.050, 0.056, 0.064)) * (0.25 + ss_np(t * 1.2))[..., None]
    S.col[S.box] = glass
    for y in (44, -44):
        S.fill(S.rect(y - 23, y + 23, 100, 168, 6), (0.013, 0.013, 0.014))
        S.fill(S.rect(y - 12, y + 12, 170, 186, 4), (0.013, 0.013, 0.014))
    S.fill(S.poly([(20, 110), (24, 152), (34, 160), (54, 160), (64, 152), (68, 110)], 5), (0.030, 0.016, 0.012))
    S.fill(S.disc(44, 171, 10), (0.05, 0.034, 0.026))
    S.fill(S.disc(44, 176, 10) * (Z > 175), (0.03, 0.05, 0.10))        # cap
    S.fill(S.poly([(-103, 100), (-103, 130), (20, 133), (70, 134), (103, 130), (103, 100)], 2), (0.016, 0.016, 0.017))
    S.fill(S.rect(-60, -30, 132, 140, 1), (0.30, 0.29, 0.26))         # a parcel note on the dash
    m = S.poly([(-90, 121), (-80, 214), (80, 214), (90, 121)], 7)
    glaze(S, m, 2.0)
    frit(S, m, 5)
    S.gap([(-90, 113), (-84, 98), (-60, 94), (60, 94), (84, 98), (90, 113)], 0.9)
    low = S.poly([(-104, 0), (-104, 62), (-70, 62), (-60, 56), (60, 56), (70, 62), (104, 62), (104, 0)], 2)
    S.fill(low, (0.020, 0.020, 0.021), 0, 0.6)
    S.raise_(low, 0.8, 0.4)
    grille(S, S.poly([(-56, 66), (-62, 90), (62, 90), (56, 66)], 3), "slats", 4.0)
    S.fill(S.line([(-58, 78), (58, 78)], 2.0), (0.6, 0.61, 0.63), 0, 0.2, 1)
    grille(S, S.rect(-52, 52, 26, 39, 2), "slats", 3.4)
    for s in (1, -1):
        m = S.poly([(s * 66, 70), (s * 68, 92), (s * 103, 104), (s * 103, 76)], 3)
        lamp(S, m, "head")
        projector(S, s * 78, 83, 5.6)
        projector(S, s * 92, 88, 4.4, 0.6)
        S.fill(S.rect(*sorted((s * 70, s * 100)), 71.5, 73.5, 1) * m, (0.85, 0.9, 1.0), em=0.7)
        projector(S, s * 82, 48, 3.6, 0.0)
    plate(S, 0, 46, "2 HLV 947")
    S.dark(S.rect(-104, 104, 18, 30), 0.6, 2)
    dirt(S, 22, 74, 0.35, 4)
    S.view("rear").base(rough=0.32)
    flake(S)
    S.gap([(0, 222), (0, 48)], 1.2)
    S.gap([(-92, 222), (-92, 48), (92, 48), (92, 222)], 1.1, True)
    for s in (1, -1):
        m = S.rect(*sorted((s * 12, s * 78)), 130, 200, 6)
        S.raise_(m, -1.4, 1.4)
        S.raise_(S.rect(*sorted((s * 14, s * 80)), 60, 112, 6), -0.9, 1.2)
        m = S.rect(*sorted((s * 93.5, s * 101)), 82, 130, 2)
        lamp(S, m, "tail")
        tail_glow(S, S.rect(*sorted((s * 95, s * 100)), 104, 126, 1), 0.9)
        S.fill(S.rect(*sorted((s * 94.5, s * 100.5)), 94, 101, 1), (0.6, 0.2, 0.015), em=0)
        S.fill(S.rect(*sorted((s * 94.5, s * 100.5)), 84, 91, 1), (0.6, 0.6, 0.6), em=0)
    m = S.rect(-3, 9, 104, 122, 2)
    S.fill(m, (0.02, 0.02, 0.02), 0, 0.5)
    S.raise_(m, 1.0, 0.4)
    S.fill(S.rect(-20, 20, 226, 230, 1), (0.6, 0.02, 0.02), 0, 0.2, em=0.4)
    plate(S, -44, 74, "2 HLV 947")
    m = S.text("Pelican Parcels", 44, 88, 7)
    S.fill(m, (0.02, 0.06, 0.16), 0, 0.35)
    dirt(S, 34, 120, 0.55, 5)
    S.view("top").base(rough=0.4)
    for x in range(-240, 60, 26):
        S.raise_(S.rect(x, x + 13, -76, 76, 3), -1.4, 1.0)
    S.view("decal").base(1.0, 0.32)
    navy = (0.012, 0.045, 0.13)
    S.fill(S.text("Pelican", 92, 36, 20), navy, 0, 0.35)
    S.fill(S.text("PARCELS  -  SAME DAY, EVERY DAY", 105, 10, 5.4, False), navy, 0, 0.35)
    # the bird: beak, head, one wing
    S.fill(S.poly([(176, 22), (236, 34), (236, 38), (192, 40)], 2), (0.80, 0.25, 0.02), 0, 0.35)
    S.fill(S.disc(186, 38, 10), navy, 0, 0.35)
    S.fill(S.poly([(196, 36), (178, 54), (206, 56), (232, 50), (214, 44)], 3), navy, 0, 0.35)
    S.fill(S.disc(188, 41, 1.8), (0.8, 0.8, 0.8), 0, 0.35)
    S.save()


def paint_truck(V):
    S = Sheet(V)
    ra = V.wheel_r + V.arch
    S.view("side").base(rough=0.32)
    X, Z = S.grid()
    cabin_side(S, 150, 222, 300, (235,), seed=12)
    m = S.poly([(330, 150), (306, 214), (298, 220), (218, 220), (218, 150)], 4)
    glaze(S, m, 2.2)
    S.fill(S.line([(300, 148), (300, 222)], 2.4) * m, BLACK, rough=0.4)
    S.gap([(208, 230), (208, 112), (216, 104), (262, 104), (278, 96), (284, 60), (318, 60), (336, 146), (308, 230)], 1.0, True)
    m = S.rect(262, 282, 124.5, 131.5, 3)
    S.fill(m, (0.02, 0.02, 0.02), 0, 0.5)
    S.raise_(m, -1.0, 0.6)
    S.gap([(150, 108), (206, 108)], 0.8)
    for z in range(120, 210, 12):                    # intake louvres behind the door
        m = S.rect(158, 196, z, z + 6, 2)
        S.raise_(m, -1.6, 0.7)
        S.dark(m, 0.5, 0.6)
    low = S.poly([(140, 0), (140, 66), (170, 66), (262, 66), (268, 78), (360, 78), (360, 0)])
    S.fill(low, (0.020, 0.020, 0.021), 0, 0.6)
    for z in (50, 66):
        S.raise_(S.rect(284, 326, z, z + 3, 1), 1.4, 0.4)
    m = S.rect(338, 356, 82, 100, 2)
    lamp(S, m, "head")
    S.fill(S.rect(332, 337, 84, 98, 1), (0.55, 0.18, 0.01), 0, 0.12)
    dirt(S, 42, 118, 0.5, 6)
    S.view("front").base(rough=0.32)
    H, Z = S.grid()
    t = np.clip((Z - 148) / 74, 0, 1)
    S.col[S.box] = np.array((0.052, 0.058, 0.066)) * (0.3 + ss_np(t * 1.2))[..., None]
    for y in (56, -40):
        S.fill(S.rect(y - 24, y + 24, 130, 190, 6), (0.013, 0.013, 0.014))
        S.fill(S.rect(y - 12, y + 12, 192, 206, 4), (0.013, 0.013, 0.014))
    S.fill(S.poly([(30, 140), (34, 176), (44, 184), (68, 184), (78, 176), (82, 140)], 5), (0.012, 0.028, 0.030))
    S.fill(S.disc(56, 195, 10), (0.05, 0.034, 0.026))
    S.fill(S.disc(56, 200, 10) * (Z > 198), (0.008, 0.008, 0.008))
    S.fill(S.disc(56, 158, 20, 17), (0.008, 0.008, 0.008))
    m = S.poly([(-102, 150), (-98, 220), (98, 220), (102, 150)], 6)
    glaze(S, m, 2.2)
    frit(S, m, 5)
    # grille with the maker's name cast in its bar, plus a black mask joining the lamps
    grille(S, S.poly([(-72, 84), (-76, 134), (76, 134), (72, 84)], 4), "slats", 6.0)
    m = S.rect(-70, 70, 116, 126, 1.5)
    S.fill(m, (0.55, 0.56, 0.58), 0, 0.25, 1)
    S.raise_(m, 0.8, 0.3)
    S.fill(S.text("OSTERVALD", 0, 121, 6.2, squeeze=1.3), (0.02, 0.02, 0.022), 0, 0.5, 0)
    low = S.rect(-118, 118, 0, 78)
    S.fill(low, (0.020, 0.020, 0.021), 0, 0.55)
    S.raise_(low, 1.2, 0.5)
    grille(S, S.rect(-50, 50, 68, 76, 1), "slats", 3)
    for s in (1, -1):
        m = S.poly([(s * 78, 82), (s * 80, 100), (s * 114, 102), (s * 114, 80)], 2.5)
        lamp(S, m, "head")
        projector(S, s * 88, 91, 5.6)
        projector(S, s * 101, 91, 4.6, 0.6)
        projector(S, s * 86, 60, 4.2, 0.0)
        S.fill(S.rect(*sorted((s * 70, s * 84)), 236, 239, 0.8), (0.6, 0.24, 0.02), 0, 0.2, em=0.5)
    plate(S, 0, 58, "H 6620 OV")
    dirt(S, 44, 100, 0.4, 7)
    # ---- the box: ribbed sheet between top and bottom rails, sun-bleached panels, rivets, rub marks
    white = (0.56, 0.56, 0.54)
    x0, x1, z0, z1, hw = V.box
    S.view("box").base(0.0, 0.45, white)
    X, Z = S.grid()
    rng = np.random.default_rng(8)
    n = blur(rng.standard_normal(X.shape).astype(np.float32), 14) * 14
    run = blur(rng.standard_normal((1, X.shape[1])).astype(np.float32).repeat(X.shape[0], 0), 1.2) * 1.5
    S.col[S.box] *= (1 + 0.05 * n + 0.03 * run)[..., None]
    pitch = 60.0
    for i in range(10):
        x = x0 + i * pitch
        S.gap([(x, z0 + 10), (x, z1 - 8)], 0.8, deep=0.7)
        for z in range(int(z0) + 14, int(z1) - 8, 11):
            for d in (-2.6, 2.6):
                m = S.disc(x + d, z, 0.75)
                S.raise_(m, 0.35, 0.12)
                S.dark(S.disc(x + d, z - 0.6, 1.0), 0.25, 0.3)
    S.h[S.box] += 0.45 * ss_np(np.cos((X - x0) / 7.5 * 2 * math.pi) * 1.8) * ((Z > z0 + 10) & (Z < z1 - 9))
    for a, b in ((z0 - 3, z0 + 9), (z1 - 8, z1 + 4)):
        m = S.rect(x0 - 5, x1 + 5, a, b)
        S.fill(m, (0.42, 0.43, 0.44), 0, 0.35, 0.8)
        S.raise_(m, 1.0, 0.3)
    for x in range(int(x0) + 30, int(x1), 78):
        S.fill(S.rect(x - 4, x + 4, z0 + 1.5, z0 + 5, 1), (0.6, 0.22, 0.02), 0, 0.2, em=0.35)
        S.fill(S.rect(x + 12, x + 40, z0 + 2.2, z0 + 4.6), (0.62, 0.55, 0.05) if (x // 78) % 2 else (0.5, 0.02, 0.02), 0, 0.3)
    st = np.clip(run * 1.4 - 0.4, 0, 1) * np.clip((Z - z0) / 200, 0, 1) * 0.22
    S.fill(st, (0.16, 0.13, 0.10), rough=0.7)
    dirt(S, z0, z0 + 70, 0.4, 9)
    # ---- roll-up door
    S.view("boxr").base(0.0, 0.42, white)
    H, Z = S.grid()
    S.fill(S.rect(-124, 124, 38, 94), (0.018, 0.018, 0.018), 0, 0.6)
    d = S.rect(-108, 108, 104, 326, 1)
    slat = 17.0
    f = (Z - 104) / slat
    fr = f - np.floor(f)
    S.h[S.box] += d * 1.1 * np.sin(np.clip(fr, 0, 1) * math.pi) ** 0.5
    S.dark(d * (np.exp(-((fr - 0.0) / 0.05) ** 2) + np.exp(-((fr - 1.0) / 0.05) ** 2)), 0.75)
    S.gap([(-108, 104), (-108, 326), (108, 326), (108, 104)], 1.4, True)
    for y in (-112, 112, 0):
        if y:
            m = S.rect(y - 5, y + 5, 96, 336)
            S.fill(m, (0.42, 0.43, 0.44), 0, 0.35, 0.8)
    m = S.rect(-120, 120, 95, 104)
    S.fill(m, (0.40, 0.41, 0.42), 0, 0.4, 0.8)
    m = S.rect(-14, 14, 108, 114, 1.5)
    S.fill(m, (0.05, 0.05, 0.05), 0, 0.4, 0.8)
    S.raise_(m, 1.2, 0.4)
    # chevrons, lamps on the under-run bar, marker lamps on the head rail
    ch = S.rect(-106, 106, 122, 136)
    band = (np.mod((np.abs(H) + Z) / 14.0, 1.0) < 0.5)
    S.fill(ch * band, (0.55, 0.03, 0.025), 0, 0.35)
    S.fill(ch * (1 - band), (0.70, 0.52, 0.04), 0, 0.35)
    for s in (1, -1):
        m = S.rect(*sorted((s * 62, s * 104)), 53.6, 66.4, 1.5)
        lamp(S, m, "tail")
        tail_glow(S, S.rect(*sorted((s * 86, s * 102)), 55.4, 64.6, 1.2), 0.9)
        S.fill(S.rect(*sorted((s * 75, s * 84)), 55, 65, 1), (0.6, 0.2, 0.015), em=0)
        S.fill(S.rect(*sorted((s * 64, s * 73)), 55, 65, 1), (0.6, 0.6, 0.6), em=0)
        S.fill(S.rect(*sorted((s * 100, s * 112)), 331, 335, 1), (0.7, 0.02, 0.02), 0, 0.2, em=0.5)
    plate(S, 0, 60, "H 6620 OV")
    m = S.text("CARGO CAT", 0, 240, 22, squeeze=1.05)
    S.fill(m, (0.55, 0.13, 0.015), 0, 0.4)
    S.fill(S.text("HOW IS MY DRIVING?  555 0177", 0, 212, 6, False), (0.03, 0.03, 0.035), 0, 0.45)
    H2 = blur(rng.standard_normal(H.shape).astype(np.float32), 10) * 10
    S.fill(np.clip((190 - Z) / 130, 0, 1) ** 1.4 * np.clip(0.55 + 0.4 * H2, 0, 1) * 0.6, (0.14, 0.11, 0.085), rough=0.75)
    S.view("top").base(0.0, 0.6, (0.45, 0.45, 0.43))
    S.view("decal").base(0.0, 0.45, white)
    S.h[S.box] += 0.45 * ss_np(np.cos(S.grid()[0] / 7.5 * 2 * math.pi) * 1.8)
    org, ink = (0.62, 0.15, 0.015), (0.03, 0.03, 0.035)
    S.fill(S.text("CARGO", 172, 72, 30, squeeze=1.15), ink, 0, 0.42)
    S.fill(S.text("CAT", 134, 30, 30, squeeze=1.15), org, 0, 0.42)
    S.fill(S.text("LANDS ON TIME", 226, 22, 7.5, False), ink, 0, 0.42)
    # the cat: two ears, a head, whiskers
    S.fill(S.poly([(14, 40), (14, 92), (30, 78), (52, 78), (68, 92), (68, 40), (54, 22), (28, 22)], 5), org, 0, 0.42)
    for q in (29, 53):
        S.fill(S.disc(q, 56, 5), (0.7, 0.7, 0.66))
        S.fill(S.rect(q - 1.3, q + 1.3, 51.5, 60.5, 1.2), ink)
    S.fill(S.poly([(37, 44), (45, 44), (41, 39)], 0.8), ink)
    for s in (1, -1):
        for d in (-5, 1, 7):
            S.fill(S.line([(41 + s * 12, 40 + d * 0.5), (41 + s * 38, 38 + d)], 1.2), ink)
    S.save()


def paint_bus(V):
    S = Sheet(V)
    ra = V.wheel_r + V.arch
    rnd = random.Random(21)
    z0, z1 = 124, 252
    warm = np.array((0.30, 0.25, 0.17), np.float32)
    front_x = 604
    for vn in ("side", "sideb"):
        S.view(vn).base(rough=0.30)
        flake(S, 0.05)
        X, Z = S.grid()
        # lit saloon: ceiling light strip, far windows, grab rails, seat backs, people
        t = np.clip((Z - z0) / (z1 - z0), 0, 1)
        S.col[S.box] = (0.45 * warm)[None, None] * (0.55 + 0.6 * t)[..., None]
        for i in range(-9, 10):
            x = i * 68.0
            S.fill(S.rect(x + 8, x + 60, z0 + 34, z1 - 26, 3), (0.028, 0.032, 0.040), k=0.85)
        S.fill(S.rect(-640, 640, z1 - 14, z1 - 8), (0.85, 0.78, 0.62), em=0.35)
        for i in range(-17, 17):
            x = i * 36.0 + 10
            if abs(x - 250) < 60 or abs(x + 40) < 60:
                continue
            S.fill(S.rect(x - 5, x + 6, z0 - 10, z0 + 34, 4), (0.012, 0.030, 0.075), k=0.95)
            if rnd.random() < 0.45:
                c = rnd.choice(((0.05, 0.02, 0.02), (0.02, 0.03, 0.05), (0.05, 0.05, 0.045), (0.015, 0.015, 0.017), (0.03, 0.05, 0.03)))
                S.fill(S.poly([(x + 6, z0 - 10), (x + 8, z0 + 20), (x + 14, z0 + 27), (x + 24, z0 + 27), (x + 30, z0 + 18), (x + 31, z0 - 10)], 4), c, k=0.96)
                S.fill(S.disc(x + 19, z0 + 37, 9), rnd.choice(((0.12, 0.075, 0.05), (0.06, 0.035, 0.022), (0.16, 0.10, 0.07))), k=0.96)
                S.fill(S.disc(x + 16, z0 + 41, 8.4), (0.012, 0.009, 0.007), k=0.94)
        for i in range(-9, 10):
            x = i * 68.0 - 4
            S.fill(S.line([(x, z0 - 12), (x, z1 - 8)], 2.0), (0.62, 0.42, 0.03))
        S.fill(S.line([(-640, z1 - 24), (640, z1 - 24)], 2.0), (0.62, 0.42, 0.03))
        gl = S.rect(-594, 574, z0, z1, 6)
        glaze(S, gl, 2.4)
        S.em[S.box] = np.maximum(S.em[S.box], gl * 0.10)
        # window posts and the opening lights on top
        for i in range(-8, 9):
            x = i * 68.0 + 30
            S.fill(S.line([(x, z0), (x, z1)], 3.0) * gl, (0.006, 0.006, 0.007), rough=0.15, em=0.0)
            if i % 2:
                S.fill(S.line([(x + 2, z1 - 34), (x + 66, z1 - 34)], 2.0) * gl, (0.006, 0.006, 0.007), rough=0.3, em=0.0)
        # skirt panels, light line, colour band
        for i in range(-9, 10):
            x = i * 68.0 + 30
            S.gap([(x, 34), (x, 86)], 0.7)
        S.gap([(-640, 88), (640, 88)], 0.8)
        S.gap([(-640, 264), (640, 264)], 0.8)
        S.fill(S.rect(-640, 640, 92, 100), (0.66, 0.66, 0.64), 0, 0.3)
        S.fill(S.rect(-640, 640, 102, 104.5), (0.75, 0.30, 0.02), 0, 0.3)
        for i in range(-8, 9, 2):
            S.fill(S.rect(i * 68 - 4, i * 68 + 4, 78, 81, 1), (0.6, 0.22, 0.02), 0, 0.2, em=0.4)
        S.fill(S.text("HARBOUR LINE", 420 if vn == "side" else -400, 283, 13, squeeze=1.2), (0.70, 0.70, 0.68), 0, 0.35)
        low = S.rect(-640, 640, 0, 40)
        S.fill(low, (0.02, 0.02, 0.021), 0, 0.6)
        m = S.rect(-624, -608, 90, 150, 3) if vn == "sideb" else S.poly([(606, 70), (570, 72), (574, 92), (606, 96)], 3)
        lamp(S, m, "tail" if vn == "sideb" else "head")
        dirt(S, 30, 110, 0.5, 11)
    S.view("front").base(rough=0.3)
    H, Z = S.grid()
    t = np.clip((Z - 104) / 160, 0, 1)
    S.col[S.box] = (0.32 * warm) * (0.3 + 0.8 * ss_np(t * 1.1))[..., None]
    S.fill(S.rect(28, 92, 90, 176, 8), (0.012, 0.012, 0.014))
    S.fill(S.poly([(34, 90), (38, 160), (50, 170), (72, 170), (84, 160), (88, 90)], 6), (0.018, 0.026, 0.055))
    S.fill(S.disc(61, 183, 11), (0.10, 0.066, 0.045))
    S.fill(S.disc(61, 189, 11) * (Z > 186), (0.012, 0.012, 0.016))
    S.fill(S.disc(61, 128, 24, 21), (0.008, 0.008, 0.008))
    S.fill(S.rect(-129, 129, 90, 112), (0.014, 0.014, 0.015))
    m = S.poly([(-116, 104), (-112, 262), (112, 262), (116, 104)], 8)
    glaze(S, m, 2.6)
    frit(S, m, 5)
    m = S.rect(-100, 100, 268, 300, 3)
    S.fill(m, (0.004, 0.004, 0.005), 0, 0.08)
    # amber dot matrix
    tx = S.text("24  OLD QUAY", 0, 284, 17, squeeze=1.1)
    dots = ss_np((np.cos(H * 2 * math.pi / 1.9) * np.cos(Z * 2 * math.pi / 1.9)) * 2.0 + 0.7)
    S.fill(tx * (0.35 + 0.65 * dots), (1.0, 0.42, 0.04), em=0.9)
    S.fill(S.rect(-129, 129, 40, 50), (0.02, 0.02, 0.021), 0, 0.6)
    S.fill(S.rect(-129, 129, 0, 46), (0.02, 0.02, 0.021), 0, 0.6)
    S.gap([(-129, 100), (129, 100)], 0.9)
    grille(S, S.rect(-40, 40, 54, 66, 2), "slats", 3)
    for s in (1, -1):
        m = S.poly([(s * 70, 68), (s * 74, 90), (s * 126, 96), (s * 126, 70)], 4)
        lamp(S, m, "head")
        projector(S, s * 86, 79, 6.4)
        projector(S, s * 102, 81, 5.4, 0.6)
        S.fill(S.rect(*sorted((s * 111, s * 121)), 75, 89, 2) * m, (0.6, 0.2, 0.015))
    plate(S, 0, 78, "B 24 HLC")
    dirt(S, 26, 90, 0.35, 12)
    S.view("rear").base(rough=0.3)
    m = S.rect(-96, 96, 176, 256, 6)
    S.fill(m, (0.05, 0.045, 0.035))
    for q in (-60, 0, 58):
        S.fill(S.rect(q - 20, q + 20, 160, 206, 6) * m, (0.012, 0.030, 0.075))
    glaze(S, m, 2.4)
    S.em[S.box] = np.maximum(S.em[S.box], m * 0.06)
    grille(S, S.rect(-84, 84, 60, 112, 3), "slats", 5)
    S.gap([(-100, 50), (-100, 166), (100, 166), (100, 50)], 1.0, True)
    m = S.rect(-60, 60, 270, 292, 2)
    S.fill(m, (0.004, 0.004, 0.005), 0, 0.08)
    S.fill(S.text("24", 0, 281, 14) * (0.4 + 0.6 * dots_like(S)), (1.0, 0.42, 0.04), em=0.9)
    for s in (1, -1):
        m = S.rect(*sorted((s * 104, s * 122)), 92, 156, 4)
        S.fill(m, (0.012, 0.012, 0.013), 0, 0.2)
        for z, c in ((146, 0), (128, 1), (110, 2)):
            if c != 1:
                lamp(S, S.disc(s * 113, z, 7.6), "tail")
                tail_glow(S, S.disc(s * 113, z, 5.6), 0.9 if c == 0 else 0.5)
            else:
                S.fill(S.disc(s * 113, z, 7.6), (0.6, 0.2, 0.015), 0, 0.12)
    S.fill(S.rect(-129, 129, 0, 46), (0.02, 0.02, 0.021), 0, 0.6)
    plate(S, 0, 136, "B 24 HLC")
    S.fill(S.text("PULLING OUT? LET ME GO FIRST", 0, 156, 6, False), (0.66, 0.66, 0.64), 0, 0.35)
    dirt(S, 30, 170, 0.5, 13)
    S.view("top").base(rough=0.5)
    S.save()


def dots_like(S):
    H, Z = S.grid()
    return ss_np((np.cos(H * 2 * math.pi / 1.9) * np.cos(Z * 2 * math.pi / 1.9)) * 2.0 + 0.7)


PAINT = {"car": paint_car, "van": paint_van, "truck": paint_truck, "bus": paint_bus}
if __name__ == "__main__":
    from concurrent.futures import ProcessPoolExecutor
    names = [n for n in TS.VEH if len(sys.argv) < 2 or n in sys.argv[1:]]
    with ProcessPoolExecutor(4) as ex:
        for f in [ex.submit(PAINT[TS.VEH[n].kind], TS.VEH[n]) for n in names]:
            f.result()
