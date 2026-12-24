"""Shared description of the civilian traffic (original designs): shapes, texture views and atlas packing.

Units are cm, X forward, Y left (Blender), Z up, pivot on the road under the middle of the wheelbase. build_cars.py (Blender)
builds the meshes from it, paint_cars.py (numpy + PIL) draws the texture sheets in the same cm coordinates, so a shut line, a
lamp or a window edge is written down once.
"""
import math

ATLAS = 2048
PAD = 10


def lerp(a, b, t):
    return a + (b - a) * t


def ss(t):
    t = max(0.0, min(1.0, t))
    return t * t * (3 - 2 * t)


class Curve(object):
    """Smooth curve through (x, y) points: monotone cubic (Fritsch-Carlson), so it never overshoots between them."""

    def __init__(self, *pts):
        self.p = sorted(pts)
        n = len(self.p)
        d = [(self.p[i + 1][1] - self.p[i][1]) / (self.p[i + 1][0] - self.p[i][0]) for i in range(n - 1)]
        m = [d[0]] + [0.0 if d[i - 1] * d[i] <= 0 else 2 * d[i - 1] * d[i] / (d[i - 1] + d[i]) for i in range(1, n - 1)] + [d[-1]]
        self.m = m

    def __call__(self, x):
        p = self.p
        if x <= p[0][0]:
            return p[0][1]
        if x >= p[-1][0]:
            return p[-1][1]
        i = next(k for k in range(len(p) - 1) if x <= p[k + 1][0])
        h = p[i + 1][0] - p[i][0]
        t = (x - p[i][0]) / h
        return ((2 * t ** 3 - 3 * t ** 2 + 1) * p[i][1] + (t ** 3 - 2 * t ** 2 + t) * h * self.m[i]
                + (-2 * t ** 3 + 3 * t ** 2) * p[i + 1][1] + (t ** 3 - t ** 2) * h * self.m[i + 1])


class View(object):
    """A flat drawing of one side of the vehicle. h: axis along the picture (x or y), its sign, and the range in cm."""

    def __init__(self, name, haxis, hsign, h0, h1, v0, v1, scale, slope=None):
        self.name, self.haxis, self.hsign = name, haxis, hsign
        self.h0, self.h1, self.v0, self.v1 = h0, h1, v0, v1
        self.slope = slope            # (cx, cz, dx, dz): v is measured along this direction in the XZ plane
        self.x = self.y = 0
        self.size(scale)

    def size(self, scale):
        self.scale = scale
        self.w = int(math.ceil((self.h1 - self.h0) * scale)) + 2 * PAD
        self.hh = int(math.ceil((self.v1 - self.v0) * scale)) + 2 * PAD

    def hv(self, p):
        h = p[self.haxis]
        if self.slope:
            cx, cz, dx, dz = self.slope
            v = (p[0] - cx) * dx + (p[2] - cz) * dz
        elif self.haxis == 0 and self.name in ("top", "roof"):
            v = -p[1]
        else:
            v = p[2]
        return h, v

    def px(self, h, v):
        """cm -> atlas pixels (origin top left)."""
        u = (h - self.h0) if self.hsign > 0 else (self.h1 - h)
        return self.x + PAD + u * self.scale, self.y + PAD + (self.v1 - v) * self.scale

    def uv(self, p):
        h, v = self.hv(p)
        h = max(self.h0 - 1.5, min(self.h1 + 1.5, h))
        v = max(self.v0 - 1.5, min(self.v1 + 1.5, v))
        x, y = self.px(h, v)
        return x / ATLAS, 1.0 - y / ATLAS


SWATCHES = ["liner", "trim", "chrome", "rubber", "under", "paint", "white", "amber"]
SW = 40


class Vehicle(object):
    def __init__(self, name, **k):
        self.name = name
        self.views = {}
        self.__dict__.update(k)

    def add(self, *views):
        for v in views:
            self.views[v.name] = v

    def pack(self):
        """Shrinks every drawing by the same factor until the sheet holds them all."""
        base = {v.name: v.scale for v in self.views.values()}
        k = 1.0
        while not self._pack():
            k *= 0.97
            for v in self.views.values():
                v.size(base[v.name] * k)
        self.k = k
        return self

    def _pack(self):
        """Biggest first into the free rectangle that fits tightest; one row at the bottom is kept for the swatches."""
        self.sw_y = ATLAS - SW
        free = [(0, 0, ATLAS, self.sw_y)]
        for v in sorted(self.views.values(), key=lambda q: -max(q.hh, q.w * 0.4)):
            fits = [r for r in free if r[2] >= v.w and r[3] >= v.hh]
            if not fits:
                return False
            r = min(fits, key=lambda q: (q[1], min(q[2] - v.w, q[3] - v.hh)))
            v.x, v.y = r[0], r[1]
            out = []
            for f in free:                                   # cut the used part out of every free rectangle
                x0, y0, x1, y1 = f[0], f[1], f[0] + f[2], f[1] + f[3]
                if v.x >= x1 or v.x + v.w <= x0 or v.y >= y1 or v.y + v.hh <= y0:
                    out.append(f)
                    continue
                for c in ((x0, y0, v.x, y1), (v.x + v.w, y0, x1, y1), (x0, y0, x1, v.y), (x0, v.y + v.hh, x1, y1)):
                    if c[2] - c[0] > 20 and c[3] - c[1] > 20:
                        out.append((c[0], c[1], c[2] - c[0], c[3] - c[1]))
            free = [f for i, f in enumerate(out) if not any(j != i and o[0] <= f[0] and o[1] <= f[1] and o[0] + o[2] >= f[0] + f[2]
                                                            and o[1] + o[3] >= f[1] + f[3] and (o != f or j < i) for j, o in enumerate(out))]
        return True

    def swatch(self, name):
        i = SWATCHES.index(name)
        return ((i + 0.5) * SW / ATLAS, 1.0 - (self.sw_y + 0.5 * SW) / ATLAS)


# ------------------------------------------------------------------------------------------------ passenger cars

def car(name, **k):
    """Three-box or two-box car. Everything that is not given is the plain saloon."""
    d = dict(kind="car", lf=240.0, lr=240.0, half=90.5, wheel_r=33.0, hubx=(141.0, -141.0), huby=78.0, wheel_w=22.0, arch=5.0,
             plan_f=17.0, plan_r=12.0, crown=4.0, cladding=False,
             ztop=Curve((-240, 98), (-228, 103), (-180, 104.5), (-120, 101), (0, 97), (95, 95), (150, 88), (205, 77), (232, 68), (240, 63)),
             zsill=Curve((-240, 34), (-215, 26), (-160, 21), (0, 19.5), (170, 20), (222, 19), (240, 21)),
             nose=Curve((15, -7), (30, -1.5), (45, 0), (58, -1), (70, -5), (80, -12)),       # x relative to lf over z
             tail=Curve((20, 9), (40, 1.5), (55, 0), (78, 1.5), (95, 4), (106, 9)),            # x relative to -lr
             ws=Curve((90, 104), (104, 84), (120, 60.5), (134, 38), (141, 25), (146, 10)),              # windscreen x over z
             rw=Curve((92, -170), (104, -158), (118, -138), (130, -116), (139, -96), (146, -70)),
             roof=Curve((-170, 137), (-100, 140.5), (-55, 143.8), (-10, 145.0), (30, 142.5), (70, 138)),
             gh_base=80.0, gh_top=58.0, gh_z=92.0, gh_ztop=145.0,
             b_pillar=(-22.0, -13.0), doors=(64.0, -18.0, -108.0), mirrors=True, spoiler=None, sign=None, bar=None,
             lamp="wide", tail_style="bar")
    d.update(k)
    v = Vehicle(name, **d)
    s = 4.0
    v.add(View("side", 0, -1, -v.lr - 2, v.lf + 2, 14, 110, s),
          View("front", 1, 1, -96, 96, 14, 92, s), View("rear", 1, -1, -96, 96, 14, 112, s),
          View("top", 0, -1, -v.lr - 2, v.lf + 2, -96, 96, 2.0),
          View("gside", 0, -1, -v.lr + 2, 112, 88, 152, s),
          View("roof", 0, -1, -v.lr + 2, 112, -84, 84, 1.6))
    # raked glass: drawn along its own slope
    za, zb = 92.0, v.gh_ztop - 4
    xa, xb = v.ws(za), v.ws(zb)
    ln = math.hypot(xb - xa, zb - za)
    v.add(View("gfront", 1, 1, -84, 84, -6, ln + 8, 3.2, (xa, za, (xb - xa) / ln, (zb - za) / ln)))
    xa, xb = v.rw(za), v.rw(zb)
    ln = math.hypot(xb - xa, zb - za)
    v.add(View("grear", 1, -1, -84, 84, -6, ln + 8, 3.2, (xa, za, (xb - xa) / ln, (zb - za) / ln)))
    v.add(View("decal", 0, 1, 0, 200, 0, 50, 3.6))
    return v.pack()


HATCH = dict(lf=196.0, lr=196.0, half=88.0, wheel_r=31.0, hubx=(125.0, -125.0), huby=75.0, wheel_w=20.0, plan_f=20.0, plan_r=16.0,
             ztop=Curve((-196, 92), (-180, 100), (-120, 101), (0, 98.5), (80, 97), (125, 93), (165, 82), (188, 72), (196, 66)),
             zsill=Curve((-196, 32), (-178, 25), (-130, 22), (0, 21), (140, 22), (182, 21), (196, 23)),
             nose=Curve((15, -7), (32, -1), (50, 0), (64, -2), (76, -8), (86, -16)),
             tail=Curve((20, 9), (40, 1), (56, 0), (80, 2.5), (98, 6), (108, 11)),
             ws=Curve((90, 92), (104, 76), (120, 56), (136, 34), (145, 20), (151, 6)),
             rw=Curve((90, -187), (104, -181), (120, -172), (136, -161), (145, -150), (151, -132)),
             roof=Curve((-190, 144), (-150, 147), (-80, 150.0), (-20, 150.5), (20, 148.5), (70, 143)),
             gh_base=79.0, gh_top=60.0, gh_z=92.0, gh_ztop=150.5, b_pillar=(-20.0, -11.0), doors=(60.0, -16.0, -96.0),
             cladding=True, spoiler="roof", tail_style="corner", lamp="tall")

VEH = {}


def van():
    """One-box parcel van: bumper, short bonnet, raked screen and roof are one front profile."""
    v = Vehicle("Van", kind="van", lf=268.0, lr=262.0, half=99.0, wheel_r=36.0, hubx=(165.0, -165.0), huby=86.5, wheel_w=23.0, arch=6.0,
                plan_f=16.0, plan_r=5.0,
                xf=Curve((20, 258), (34, 266), (55, 268), (72, 266), (92, 258), (104, 244), (116, 214), (126, 188), (150, 163), (190, 121), (222, 92), (236, 70)),
                xr=Curve((20, -256), (36, -261), (60, -262), (120, -261), (200, -258), (232, -250)),
                zroof=Curve((-262, 231), (-200, 236), (0, 236), (80, 231), (130, 226)), zsill=Curve((-262, 40), (-215, 30), (0, 27), (220, 28), (268, 27)),
                top_half=88.0)
    v.add(View("side", 0, -1, -264, 270, 20, 240, 3.4), View("front", 1, 1, -103, 103, 18, 242, 3.4),
          View("rear", 1, -1, -103, 103, 18, 242, 3.4), View("top", 0, -1, -264, 270, -103, 103, 1.2), View("decal", 0, 1, 0, 240, 0, 60, 3.0))
    return v.pack()


def truck():
    v = Vehicle("BoxTruck", kind="truck", lf=350.0, lr=400.0, half=111.0, wheel_r=48.0, hubx=(215.0, -215.0), huby=102.5, wheel_w=30.0, arch=8.0,
                plan_f=10.0, plan_r=2.0,
                cab=(150.0, 350.0), cab_z=(45.0, 247.0), xf=Curve((40, 340), (60, 349), (95, 350), (125, 346), (150, 336), (200, 312), (235, 292), (250, 276)),
                box=(-405.0, 138.0, 95.0, 342.0, 120.0))
    v.add(View("side", 0, -1, 146, 354, 40, 252, 3.0), View("front", 1, 1, -116, 116, 40, 252, 3.0),
          View("box", 0, -1, -408, 142, 92, 346, 2.6), View("boxr", 1, -1, -123, 123, 40, 346, 3.0),
          View("top", 0, -1, -408, 354, -123, 123, 0.8), View("decal", 0, 1, 0, 300, 0, 100, 2.4))
    return v.pack()


def bus():
    v = Vehicle("Bus", kind="bus", lf=600.0, lr=619.0, half=125.0, wheel_r=50.0, hubx=(310.0, -310.0), huby=108.5, wheel_w=30.0, arch=8.0,
                plan_f=14.0, plan_r=6.0,
                xf=Curve((25, 590), (45, 598), (80, 600), (120, 597), (200, 589), (290, 578), (312, 560)),
                xr=Curve((25, -608), (50, -617), (90, -619), (200, -616), (290, -610), (312, -596)),
                zroof=Curve((-619, 304), (-560, 311), (0, 312), (560, 308), (600, 300)), zsill=Curve((-619, 44), (-540, 32), (0, 28), (500, 28), (600, 32)),
                top_half=114.0)
    # 12 m side at 2.6 px/cm is wider than the sheet: two halves
    v.add(View("side", 0, -1, -4, 604, 22, 316, 2.6), View("sideb", 0, -1, -622, -4, 22, 316, 2.6), View("front", 1, 1, -129, 129, 22, 316, 2.4),
          View("rear", 1, -1, -129, 129, 22, 316, 2.4), View("top", 0, -1, -622, 604, -129, 129, 0.6))
    return v.pack()


def load():
    VEH["Sedan"] = car("Sedan")
    VEH["Hatchback"] = car("Hatchback", **HATCH)
    VEH["Taxi"] = car("Taxi", sign="taxi", lamp="square", tail_style="square",
                      roof=Curve((-170, 137), (-120, 140.5), (-55, 145), (-10, 146), (30, 143.5), (70, 138)))
    VEH["Police"] = car("Police", bar="patrol", lamp="wide", tail_style="bar", spoiler="deck")
    VEH["Van"] = van()
    VEH["BoxTruck"] = truck()
    VEH["Bus"] = bus()
    return VEH


load()
