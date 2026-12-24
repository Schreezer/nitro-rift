"""Solar Canyon modular road-side cliff walls: profile definitions + procedural loft (pure Python / mathutils, no bpy).

Coordinate frame of a piece (Blender metres, the FBX is exported in cm by tools/common.export_ue_fbx):
  u  : distance along the wall-foot line from the Start end (0 .. L)
  y  : into the rock (the visible face looks toward -Y, the road side); y = 0 is the wall-foot reference line,
       the talus apron reaches y = -3.0 m at the ends (max -3.5 m mid-piece, boulders included)
  z  : up, z = 0 = ground contact
Straight pieces: x = u - L/2 (base-centre pivot). Corners: the foot line is an arc of radius R, pivot at the arc
midpoint, local X = arc tangent there.

Every cross-section is the same row list (a polyline: talus front -> face -> lip -> plateau -> back top -> back
bottom; the bottom stays open). The class profiles P15 / P30 / P60 are one MASTER profile truncated at the class
height, so the lower part of every class is identical. All displacement fades to exactly 0 over the last 1 m at both
ends (smoothstep from 1 m to 4.5 m), so the end rings are the class profile itself.

Round-2 rock model (fix round 1 of the review):
  * every hard bed (dark rust 3-4, ochre 7-8, cream cap 11-12 of each 12 m period) has its own seeded parameters per
    piece AND per period: protrusion (flush .. 2.5x the profile overhang), recess of the soft bed under it, lean of the
    soft face, edge chamfer (visible bed thickness 0.55-1.0 m) and a chain of angular blocks along X (1.6-5.5 m cells,
    each with its own offset and tilt, ~20 % broken off = edge retreated flush, chamfered down);
  * "massive" periods (beds nearly flush, sheer face) break up the shelf grid; per-period setback offsets stagger the
    periods so a P60 wall is not a ziggurat;
  * soft beds get blocky joint cells and ridged (sharp-crested) flutes instead of smooth bulges;
  * rockfall scars / alcoves: a window of varying depth (2-3.8 m) between a band boundary floor and a hard-bed roof,
    beds inside broken off, roof bed over-hanging, an angular block pile below;
  * talus boulders are angular convex blocks (chamfered boxes), from 0.2 m scree to 1.8 m fallen blocks;
  * transitions rise as LEVEL benches: the rows of a tier are collapsed exactly onto the tread-back point of the bench
    below and expand to full size over a short (1.2-1.7 m) bench end, so every bench top is the class profile at its band
    boundary and no row can cross the plateau. The plateau row list is padded so the start/end rings (after merging
    coincident vertices) are vertex-for-vertex the low / high class rings (no T-junctions at transition seams).
"""
import math
import random
from mathutils import Vector, noise

PERIOD = 12.0          # strata period (CONVENTIONS canyon contract)
SETBACK = 2.8          # y setback per 12 m period (lips: P15 y 3.55, P30 y 7.05, P60 y 12.95)
BACK_Y = 18.0          # back of the wall
FADE_M = 3.5           # displacement fades in from 1 m to 1 m + FADE_M from each end (ends = exact profile)
CLASSES = {"P15": 15.0, "P30": 30.0, "P60": 60.0}

# Round 7: a taller rubble apron at the angle of repose (42 deg; the toe stays on y = -3 so placement does not change).
TALUS_ROWS = [(-3.0, 0.0, "talus_front"), (-2.3, 0.5, "talus"), (-1.5, 1.15, "talus"), (-0.6, 2.0, "talus"),
              (0.2, 2.9, "talus_top")]
# rows of one 12 m period relative to (period * SETBACK, period * 12): (dy, dz, tag). The last row (tread at 12)
# is the first point of the next period. Hard beds (dark rust 3-4, ochre 7-8, cream cap 11-12) stand out and
# overhang the soft beds below them; their tops are treads. Every ledge / overhang z is a strata band boundary.
# Round 7: steps are less than half of the first version (the ledges read as a stack of slabs from the road); the wall
# leans back between them instead, and the relief goes into vertical clefts (Piece.F).
PERIOD_FACE = [
    (0.40, 1.5, "face"), (0.65, 3.0, "face"),
    (0.42, 3.0, "step_out"), (0.46, 3.5, "hard"), (0.55, 4.0, "edge"), (0.88, 4.0, "tread"),
    (1.08, 5.0, "face"), (1.24, 6.0, "face"), (1.44, 7.0, "face"),
    (1.30, 7.0, "step_out"), (1.40, 8.0, "edge"), (1.58, 8.0, "tread"),
    (1.85, 9.5, "face"), (2.16, 11.0, "face"),
    (1.84, 11.0, "step_out"), (1.95, 11.6, "hard"), (2.08, 12.0, "edge"), (2.80, 12.0, "tread"),
]
SOFT_BASE = (0.0, 4.0, 8.0)
SOFT_TOP = (3.0, 7.0, 11.0)
LOD3_KEEP_LZ = {"edge": (4.0, 12.0), "tread": (4.0, 12.0), "step_out": (11.0,), "face": (3.0, 11.0)}

# max segment length (m) per LOD when densifying the key profile: (talus, face, plateau); None = key rows only
DENSIFY = {0: (0.55, 0.85, 2.6), 1: (1.1, 1.7, 5.0), 2: None, 3: None}


def smooth01(t):
    t = 0.0 if t < 0.0 else (1.0 if t > 1.0 else t)
    return t * t * (3.0 - 2.0 * t)


def lerp(a, b, t):
    return a + (b - a) * t


def clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def n2(x, y, s):
    return noise.noise(Vector((x + s * 13.17, y - s * 7.31, s * 3.7 + 0.5)))


def fbm(x, y, s, oct=3):
    a, f, t, w = 1.0, 1.0, 0.0, 0.0
    for k in range(oct):
        t += a * n2(x * f, y * f, s + k * 11.0)
        w += a
        a *= 0.5
        f *= 2.03
    return t / w * 1.4


# ------------------------------------------------------------------ cells (angular blocks along u)
def make_cells(rnd, L, wmin, wmax, sd, p_broken):
    out, u = [], -2.0
    while u < L + 2.0:
        w = rnd.uniform(wmin, wmax)
        out.append((u, u + w, rnd.gauss(0.0, sd), 1.0 if rnd.random() < p_broken else 0.0,
                    rnd.uniform(-0.09, 0.09), rnd.random()))
        u += w
    return out


def cell_eval(cells, u, tw=0.28):
    """(offset, broken, rand) blended over the cell boundaries (partition of unity, tw = half transition width)."""
    lo, hi = 0, len(cells) - 1
    while lo < hi:
        mid = (lo + hi) // 2
        if cells[mid][1] <= u:
            lo = mid + 1
        else:
            hi = mid
    off = brk = rr = wsum = 0.0
    for k in (lo - 1, lo, lo + 1):
        if k < 0 or k >= len(cells):
            continue
        c0, c1, o, b, tilt, r = cells[k]
        w = smooth01((u - c0 + tw) / (2 * tw)) * smooth01((c1 - u + tw) / (2 * tw))
        if w <= 0.0:
            continue
        off += w * (o + tilt * (u - 0.5 * (c0 + c1)))
        brk += w * b
        rr += w * r
        wsum += w
    if wsum <= 0.0:
        return 0.0, 0.0, 0.5
    return off / wsum, brk / wsum, rr / wsum


# ------------------------------------------------------------------ profiles
def _row(y, z, tag, cat, **kw):
    r = dict(y=float(y), z=float(z), tag=tag, cat=cat, role=None, p=None, b=None, t=None, lz=None, key=True, kid=None,
             period=None)
    r.update(kw)
    return r


def _bed_role(tag, lz):
    if tag == "face":
        b = 0 if lz <= 3.0 + 1e-9 else (1 if lz <= 7.0 + 1e-9 else 2)
        return "soft", b
    if tag in ("step_out", "hard", "edge"):
        b = 0 if lz <= 4.0 + 1e-9 else (1 if lz <= 8.0 + 1e-9 else 2)
        return "hard", b
    if tag == "tread":
        b = 0 if abs(lz - 4.0) < 1e-6 else (1 if abs(lz - 8.0) < 1e-6 else 2)
        return "tread", b
    raise ValueError(tag)


def soft_info(z):
    """(period, bed, t) of a soft-face point at height z (t = 0 at the bed base, 1 at the underside of the hard bed)."""
    p = int(math.floor(z / PERIOD + 1e-9))
    lz = z - p * PERIOD
    if lz < 1e-6 and p > 0:
        p, lz = p - 1, PERIOD
    b = 0 if lz <= 3.0 + 1e-6 else (1 if lz <= 7.0 + 1e-6 else 2)
    t = clamp((lz - SOFT_BASE[b]) / (SOFT_TOP[b] - SOFT_BASE[b]), 0.0, 1.0)
    return p, b, t


def master_rows(top=60.0):
    rows = [_row(y, z, t, "talus", role="talus") for y, z, t in TALUS_ROWS]
    p = 0
    while p * PERIOD < top - 1e-9:
        Y0, Z0 = p * SETBACK, p * PERIOD
        for dy, dz, tag in PERIOD_FACE:
            y, z = Y0 + dy, Z0 + dz
            if p == 0 and z <= TALUS_ROWS[-1][1] + 1e-9:
                continue                       # under the talus top
            cat = "face" if tag == "face" else "ledge"
            role, b = _bed_role(tag, dz)
            t = None
            if role == "soft":
                t = (dz - SOFT_BASE[b]) / (SOFT_TOP[b] - SOFT_BASE[b])
            rows.append(_row(y, z, tag, cat, role=role, p=p, b=b, t=t, lz=dz, period=p))
        p += 1
    for i, r in enumerate(rows):
        r["kid"] = i
    return rows


def class_rows(H):
    """Key rows of class profile with height H: master truncated at the first row with z == H (the lip), then the
    plateau (round-over row 1.2 m behind the lip, mid row), back top (18, H), back bottom (18, 0)."""
    out = []
    for r in master_rows():
        out.append(dict(r))
        if abs(r["z"] - H) < 1e-9:
            break
    else:
        raise ValueError(f"no master row at z = {H}")
    lip = out[-1]
    lip["tag_master"], lip["tag"], lip["cat"] = lip["tag"], "lip", "lip"
    yl = lip["y"]
    out += [_row(yl + 1.2, H, "round", "plateau", role="plateau", kid=1000),
            _row((yl + 1.2 + BACK_Y) / 2, H, "plateau", "plateau", role="plateau", kid=1001),
            _row(BACK_Y, H, "back_top", "back", role="back", kid=1002),
            _row(BACK_Y, 0.0, "back_bottom", "back", role="back", kid=1003)]
    return out


def lod3_filter(rows, heights=(15.0, 30.0, 60.0)):
    out = []
    for r in rows:
        t = r["tag"]
        keep = t in ("talus_front", "talus_top", "lip", "plateau", "back_top", "back_bottom")
        if t in LOD3_KEEP_LZ and r["lz"] is not None and any(abs(r["lz"] - v) < 1e-6 for v in LOD3_KEEP_LZ[t]):
            keep = True
        if any(abs(r["z"] - h) < 1e-9 for h in heights) and r["cat"] in ("face", "ledge", "lip"):
            keep = True
        if keep:
            out.append(r)
    return out


def densify(rows, lod):
    lens = DENSIFY[lod]
    if lod == 3:
        rows = lod3_filter(rows)
    if lens is None:
        return [dict(r) for r in rows]
    lt, lf, lp = lens
    out = [dict(rows[0])]
    for a, b in zip(rows[:-1], rows[1:]):
        if b["cat"] == "back" and a["cat"] == "back":
            out.append(dict(b))
            continue
        horiz = abs(a["z"] - b["z"]) < 1e-9
        if a["cat"] == "talus" and b["cat"] == "talus":
            ml, cat = lt, "talus"
        elif horiz and (b["cat"] in ("plateau", "back")):
            ml, cat = lp, "plateau"
        elif horiz:
            ml, cat = 99.0, "ledge"
        else:
            ml, cat = lf, "face"
        if cat == "face" and min(a["z"], b["z"]) >= 30.0 - 1e-9:
            ml *= 1.45
        seg = math.hypot(b["y"] - a["y"], b["z"] - a["z"])
        n = max(1, math.ceil(seg / ml - 1e-9))
        for k in range(1, n):
            t = k / n
            y, z = lerp(a["y"], b["y"], t), lerp(a["z"], b["z"], t)
            if cat == "talus":
                rr = _row(y, z, "fill", "talus", role="talus", key=False)
            elif cat == "plateau":
                rr = _row(y, z, "fill", "plateau", role="plateau", key=False)
            elif a["role"] == "hard" and b["role"] == "hard":
                rr = _row(y, z, "fill", "ledge", role="hard", p=a["p"], b=a["b"], lz=lerp(a["lz"], b["lz"], t),
                          key=False, period=a["p"])
            else:
                pp, bb, tt = soft_info(z)
                rr = _row(y, z, "fill", "face", role="soft", p=pp, b=bb, t=tt, lz=z - pp * PERIOD, key=False, period=pp)
            out.append(rr)
        out.append(dict(b))
    return out


def key_polyline(cls, lod=0):
    rows = class_rows(CLASSES[cls])
    if lod == 3:
        rows = lod3_filter(rows)
    return [(r["y"], r["z"]) for r in rows]


def piece_rows(piece, lod):
    """Row list of a piece at an LOD. Plateau rows carry y0 (start of a transition) and y1 (end) reference y."""
    hi = densify(class_rows(piece.H), lod)
    if piece.kind != "transition":
        for r in hi:
            if r["role"] == "plateau":
                r["y0"] = r["y1"] = r["y"]
        return hi
    lo = densify(class_rows(piece.H_low), lod)
    pl_lo = [r for r in lo if r["role"] == "plateau"]
    pl_hi = [r for r in hi if r["role"] == "plateau"]
    m = max(len(pl_lo), len(pl_hi))
    pl_lo = [pl_lo[0]] * (m - len(pl_lo)) + pl_lo
    pl_hi = [pl_hi[0]] * (m - len(pl_hi)) + pl_hi
    face = [r for r in hi if r["role"] not in ("plateau", "back")]
    back = [r for r in hi if r["role"] == "back"]
    plat = []
    for a, b in zip(pl_lo, pl_hi):
        r = dict(b)
        r["y0"], r["y1"] = a["y"], b["y"]
        plat.append(r)
    # the low-class face rows up to the low lip are the same rows (shared master profile)
    nlo = next(i for i, r in enumerate(lo) if r["tag"] == "lip")
    for i in range(nlo + 1):
        assert abs(lo[i]["y"] - face[i]["y"]) < 1e-9 and abs(lo[i]["z"] - face[i]["z"]) < 1e-9
    return face + plat + back


# ------------------------------------------------------------------ piece
class Piece:
    """kind: 'straight' (cls), 'transition' (cls_low -> cls_high along +u), 'corner' (cls, angle_deg, R, concave)."""

    def __init__(self, name, kind, seed, L=None, cls=None, cls_low=None, cls_high=None, angle_deg=None, R=None,
                 concave=True, target=12000, cap=15000, style=None):
        self.name, self.kind, self.seed = name, kind, seed
        self.target, self.cap = target, cap
        self.style = dict(buttress=1.25, joints=1.35, flutes=1.0, overhang=0.5, notch=1.25, cones=1.5, scars=1.0,
                          massive=1.6)
        if style:
            self.style.update(style)
        if kind == "corner":
            self.angle = math.radians(angle_deg)
            self.angle_deg = angle_deg
            self.R = R
            self.concave = concave
            L = R * self.angle
        self.L = float(L)
        if kind == "transition":
            self.cls_start, self.cls_end = cls_low, cls_high
            self.H = CLASSES[cls_high]
            self.H_low = CLASSES[cls_low]
        else:
            self.cls_start = self.cls_end = cls
            self.H = CLASSES[cls]
            self.H_low = None
        self._features()

    # ---------------- random features (seeded)
    def _features(self):
        rnd = random.Random(self.seed * 7919 + 17)
        L, H = self.L, self.H
        self.s = rnd.uniform(0, 100)
        # vertical joints: wide gullies (deep, from the toe or mid-height) + narrow cracks
        js = []
        ng = max(1, int(round(L / rnd.uniform(15.0, 23.0) * self.style["joints"])))
        nc = max(2, int(round(L / rnd.uniform(7.5, 10.5) * self.style["joints"])))
        tries = 0
        while len(js) < ng + nc and tries < 600:
            tries += 1
            gully = len(js) < ng
            u = rnd.uniform(4.5, L - 4.5)
            if any(abs(u - j["u"]) < (4.5 if gully or j["gully"] else 2.8) for j in js):
                continue
            if gully:
                w, d = rnd.uniform(2.0, 4.6), rnd.uniform(1.0, 2.8)
                z0 = 0.0 if rnd.random() < 0.5 else rnd.uniform(0.1, 0.45) * H
                notch = rnd.uniform(1.2, min(3.4, 0.22 * H))
            else:
                w, d = rnd.uniform(0.6, 1.4), rnd.uniform(0.4, 1.2)
                z0 = 0.0 if rnd.random() < 0.3 else rnd.uniform(0.1, 0.6) * H
                notch = rnd.uniform(0.6, min(2.0, 0.15 * H)) if rnd.random() < 0.35 else 0.0
            if (gully and rnd.random() < 0.65) or rnd.random() < 0.25:
                z1 = H + 5.0
            else:
                z1 = min(H, z0 + rnd.uniform(6.0, 20.0))
            js.append(dict(u=u, w=w, d=d, z0=z0, z1=z1, notch=(notch if z1 > H else 0.0) * self.style["notch"], gully=gully,
                           mz=rnd.uniform(5.0, 9.0), ms=rnd.uniform(0, 50), cone=gully or rnd.random() < 0.3))
        self.joints = sorted(js, key=lambda j: j["u"])
        # buttresses (negative = toward the road) and alcoves (positive = into the rock)
        bs = []
        m = max(2, int(round(L / rnd.uniform(8.0, 13.0))))
        for i in range(m):
            c = rnd.uniform(-2.0, L + 2.0)
            sig = rnd.uniform(3.2, 9.0)
            amp = rnd.choice([-1, -1, 1]) * rnd.uniform(0.6, 0.9) * min(3.0, 0.42 * sig) * self.style["buttress"]
            bs.append(dict(c=c, sig=sig, amp=amp, a0=rnd.uniform(0.3, 1.2), a1=rnd.uniform(0.2, 1.3),
                           lean=rnd.uniform(-4.0, 4.0)))
        self.bumps = bs
        # per period: setback offset (staggers the periods), massiveness (beds nearly flush = sheer section)
        nper = int(math.ceil(H / PERIOD)) + 1
        self.per = []
        for p in range(nper):
            massive = rnd.random() < (0.3 if H >= 60 else 0.2) * self.style["massive"] and p > 0
            self.per.append(dict(off=(rnd.uniform(-0.9, 1.5) if p > 0 else rnd.uniform(-0.3, 0.4)),
                                 mass=rnd.uniform(0.72, 0.95) if massive else rnd.uniform(0.0, 0.25),
                                 ph=rnd.uniform(0, 100)))
        if H >= 60 and not any(pp["mass"] > 0.5 for pp in self.per[1:]):
            self.per[rnd.randint(1, nper - 2)]["mass"] = rnd.uniform(0.75, 0.92)
        # per period and hard bed: protrusion, recess, lean, chamfer, angular block cells (hard edge) + soft cells
        self.bed = {}
        for p in range(nper):
            for b in range(3):
                r = rnd.random()
                prot = 0.0 if r < 0.27 else (rnd.uniform(0.45, 1.15) if r < 0.65 else rnd.uniform(1.35, 2.6))
                prot *= self.style["overhang"]
                self.bed[(p, b)] = dict(
                    prot=prot * (1.0 - self.per[p]["mass"]),
                    recess=rnd.uniform(0.0, 1.3) * (1.0 - self.per[p]["mass"]),
                    lean=rnd.uniform(-0.6, 0.9),
                    cham=rnd.uniform(0.08, 0.45),
                    cells=make_cells(rnd, L, 1.4, 6.0, 0.3, 0.55),
                    soft=make_cells(rnd, L, 1.4, 4.2, 0.2, 0.0),
                    s=rnd.uniform(0, 100))
        # rockfall scars / alcoves
        self.scars = []
        nsc = 0 if L < 18 else (rnd.choice([1, 2]) if L < 34 else rnd.choice([2, 2, 3]))
        nsc = int(round(nsc * self.style["scars"]))
        zmax = (self.H_low if self.kind == "transition" else H)
        floors = [0.0] + [12.0 * p + lz for p in range(5) for lz in (4.0, 8.0, 12.0)]
        roofs = [12.0 * p + lz for p in range(5) for lz in (3.0, 7.0, 11.0)]
        tries = 0
        while len(self.scars) < nsc and tries < 300:
            tries += 1
            w = rnd.uniform(4.5, min(10.0, 0.34 * L))
            uc = rnd.uniform(5.5 + w / 2, L - 5.5 - w / 2)
            if any(abs(uc - s["uc"]) < (w + s["w"]) / 2 + 2.5 for s in self.scars):
                continue
            fl = [f for f in floors if f <= zmax - 9.0]
            floor = 0.0 if rnd.random() < 0.5 else rnd.choice(fl)
            rf = [z for z in roofs if floor + 5.0 <= z <= min(floor + 17.0, zmax - 3.0)]
            if not rf:
                continue
            roof = rnd.choice(rf)
            jit = {(p, b): (rnd.uniform(-1.3, 1.3), rnd.uniform(-1.3, 1.3)) for p in range(nper) for b in range(3)}
            self.scars.append(dict(uc=uc, w=w, u0=uc - w / 2, u1=uc + w / 2, floor=floor, roof=roof,
                                   depth=rnd.uniform(2.0, 3.8), jit=jit, s=rnd.uniform(0, 100)))
        # talus cones (below big joints + scars + a few random debris fans)
        cones = [dict(u=j["u"], w=rnd.uniform(2.5, 4.5), h=rnd.uniform(0.5, 1.0)) for j in self.joints if j["cone"]]
        for sc in self.scars:
            cones.append(dict(u=sc["uc"] + rnd.uniform(-1, 1), w=sc["w"] * 0.42, h=rnd.uniform(0.7, 1.0)))
        for _ in range(int(L / 15) + 1):
            cones.append(dict(u=rnd.uniform(4, L - 4), w=rnd.uniform(2.0, 4.0), h=rnd.uniform(0.25, 0.6)))
        for c in cones:
            c["h"] *= self.style["cones"]
        self.cones = cones
        # transition tiers: level benches. Tier k spans band boundaries z0 -> z1; tiers of one bench rise a little
        # apart (stepped bench end); each tier expands over a short ramp [c - r, c + r].
        self.tiers = []
        if self.kind == "transition":
            hi = class_rows(self.H)
            zs = sorted({r["z"] for r in hi if r["tag"] == "tread" and self.H_low < r["z"] < self.H} | {self.H})
            bnd = [self.H_low] + zs
            K = len(bnd) - 1
            groups, k = [], 0
            while k < K:
                g = min(K - k, rnd.choice([1, 2, 2, 3]))
                groups.append(list(range(k, k + g)))
                k += g
            wts = [rnd.uniform(0.7, 1.5) for _ in groups]
            span0, span1 = 0.13 * L, 0.87 * L
            acc, cprev = 0.0, -1e9
            for gi, g in enumerate(groups):
                gap = (span1 - span0) * wts[gi] / sum(wts)
                c = span0 + acc + rnd.uniform(0.3, 0.7) * gap
                acc += gap
                r = rnd.uniform(0.6, 0.85)
                cc = max(c, cprev + 2 * r + 1.5)
                cc = min(max(cc, 2.2 + r), L - 2.2 - r)
                for k in g:
                    self.tiers.append(dict(z0=bnd[k], z1=bnd[k + 1], c=cc, r=r, g=gi))
                cprev = cc
            self.benches = []
            for gi in range(len(groups)):
                ts = [t for t in self.tiers if t["g"] == gi]
                self.benches.append((ts[0]["c"] - ts[0]["r"], ts[-1]["c"] + ts[-1]["r"]))
        # boulders
        self.boulder_seed = rnd.randint(0, 10 ** 6)

    # ---------------- frames
    def frame(self, u):
        """(origin Vector, tangent Vector, inward normal Vector) of the foot line at u."""
        if self.kind != "corner":
            return Vector((u - self.L / 2, 0, 0)), Vector((1, 0, 0)), Vector((0, 1, 0))
        a = (u - self.L / 2) / self.R
        R = self.R
        if self.concave:
            o = Vector((R * math.sin(a), -R + R * math.cos(a), 0))
            return o, Vector((math.cos(a), -math.sin(a), 0)), Vector((math.sin(a), math.cos(a), 0))
        o = Vector((R * math.sin(a), R - R * math.cos(a), 0))
        return o, Vector((math.cos(a), math.sin(a), 0)), Vector((-math.sin(a), math.cos(a), 0))

    def to_world(self, u, y, z, dx=0.0):
        o, t, nrm = self.frame(u)
        p = o + t * dx + nrm * y
        p.z = z
        return p

    def socket_frames(self):
        """[(name, origin, yaw_rad)] in piece space (Blender)."""
        out = []
        for nm, u in (("SOCKET_Start", 0.0), ("SOCKET_End", self.L)):
            o, t, _ = self.frame(u)
            out.append((nm, o, math.atan2(t.y, t.x)))
        return out

    # ---------------- displacement fields
    def tier_s(self, k, u):
        if k < 0 or not self.tiers:
            return 1.0
        t = self.tiers[k]
        return smooth01((u - (t["c"] - t["r"])) / (2 * t["r"]))

    def B(self, u, z):
        st = self.style["buttress"]
        v = 0.0
        for b in self.bumps:
            c = b["c"] + b["lean"] * z / max(self.H, 1) + 1.6 * n2(z / 14.0, b["c"], self.s + 81)
            g = math.exp(-((u - c) / b["sig"]) ** 2)
            v += b["amp"] * g * lerp(b["a0"], b["a1"], min(1.0, z / max(self.H, 1)))
        v += 1.3 * st * fbm(u / 13.0, z / 21.0, self.s, 2)
        if z < 4.0:
            v = max(v, -2.0)
        return v

    def T(self, u, p):
        """staggered tiers: each 12 m period retreats / advances on its own along u (top period more)."""
        top = (p + 1) * PERIOD >= self.H - 1e-6
        pp = self.per[min(p, len(self.per) - 1)]
        wave = 0.55 + 0.45 * fbm(u / 17.0, 0.7, self.s + pp["ph"], 2)
        return (0.9 + (0.6 if top else 0.0)) * fbm(u / 12.5, p * 3.1, self.s + 61, 2) + pp["off"] * wave

    def J(self, u, z, widen=1.0):
        v = 0.0
        for j in self.joints:
            uc = j["u"] + 0.35 * n2(z / j["mz"], 0.0, j["ms"])
            t = abs(u - uc) / (0.5 * j["w"] * widen)
            if t < 1.0:
                # cracks: sharp V notch (flat rock between them, no pillars); gullies: flat-bottomed U
                prof = (1.0 - t) ** 1.6 if not j["gully"] else smooth01((1.0 - t) / 0.45)
                v += j["d"] * prof * smooth01((z - j["z0"]) / 3.0) * smooth01((j["z1"] - z) / 2.5)
        return v * self.style["joints"]

    def joint_mask(self, u, z):
        v = 0.0
        for j in self.joints:
            uc = j["u"] + 0.35 * n2(z / j["mz"], 0.0, j["ms"])
            t = abs(u - uc) / (0.9 * j["w"])
            if t < 1.0:
                v = max(v, (1 - t * t) ** 2 * smooth01((z - j["z0"] + 2.0) / 3.0) * smooth01((j["z1"] - z + 2.0) / 3.0))
        return v

    def F(self, u, z):
        """Vertical clefts between rounded columns, running through every bed with a slow wander, plus fine grain."""
        patch = 0.6 + 0.4 * smooth01(0.5 + 1.3 * fbm(u / 19.0, z / 40.0, self.s + 91, 2))
        a = abs(n2(u / 5.6, z / 48.0, self.s + 3))
        b = abs(n2(u / 2.3, z / 27.0, self.s + 5))
        v = 2.3 * max(0.0, 1.0 - a / 0.17) ** 1.3 + 0.95 * max(0.0, 1.0 - b / 0.18) ** 1.2 - 0.75
        return self.style["flutes"] * (patch * v + 0.22 * n2(u / 0.7, z / 2.4, self.s + 9))

    def notch(self, u):
        v = 0.0
        for j in self.joints:
            if j["notch"] <= 0:
                continue
            t = abs(u - j["u"]) / (0.9 * j["w"] + 1.2)
            if t < 1.0:
                v += j["notch"] * (1 - t * t) ** 2
        return min(v, 3.5, 0.25 * self.H)

    def cone(self, u):
        v = 0.0
        for c in self.cones:
            v += c["h"] * math.exp(-((u - c["u"]) / c["w"]) ** 2)
        return min(v, 1.6)

    def scar_w(self, u, role, z, p, b):
        """(window 0..1, depth m, roof weight 0..1) of the rockfall scars at a row."""
        w_in, dep, roofw = 0.0, 0.0, 0.0
        for sc in self.scars:
            fl, rf = sc["floor"], sc["roof"]
            j0, j1 = sc["jit"].get((p or 0, b or 0), (0.0, 0.0))
            wu = smooth01((u - (sc["u0"] + j0)) / 0.7) * smooth01((sc["u1"] + j1 - u) / 0.7)
            if wu <= 0.0:
                continue
            inside = (fl + 1e-6 < z < rf - 1e-6) or (abs(z - fl) < 1e-6 and role == "tread") or \
                     (abs(z - rf) < 1e-6 and role == "soft") or (fl < 1e-6 and z < rf - 1e-6 and role != "talus")
            if inside:
                tz = clamp((z - fl) / max(rf - fl, 1.0), 0.0, 1.0)
                d = sc["depth"] * (0.55 + 0.45 * tz) + 0.3 * n2(u / 2.0, z / 2.0, sc["s"])
                if wu > w_in:
                    w_in, dep = wu, d
            elif role == "hard" and rf - 1e-6 <= z <= rf + 1.0 + 1e-6:
                roofw = max(roofw, wu)
        return w_in, dep, roofw

    def prot(self, u, p, b, z):
        """protrusion multiplier of hard bed (p, b) at u (0 = flush, 1 = profile overhang) + cell offset, broken."""
        bp = self.bed[(min(p, len(self.per) - 1), b)]
        off, brk, rr = cell_eval(bp["cells"], u)
        P = bp["prot"] * (0.3 + 1.4 * rr) * (0.75 + 0.5 * smooth01(0.5 + fbm(u / 7.0, 0.3, bp["s"], 2))) * (1.0 - brk)
        return P, off, brk, rr, bp

    # ---------------- cross-section
    def prepare(self, rows):
        """Per-row data that does not depend on u."""
        n = len(rows)
        info = dict(rows=rows, n=n)
        per = []
        for r in rows:
            if r["role"] == "tread" and r["lz"] is not None and abs(r["lz"] - PERIOD) < 1e-6:
                per.append(r["p"] + 1)
            elif r["p"] is not None:
                per.append(r["p"])
            else:
                per.append(int(math.floor(max(r["z"], 0.0) / PERIOD - 1e-9)))
        info["per"] = per
        info["lip_idx"] = max(i for i, r in enumerate(rows) if r["role"] not in ("plateau", "back"))
        ovd = {}
        for i, r in enumerate(rows):
            if r["tag"] == "step_out":
                ovd[(r["p"], r["b"])] = rows[i - 1]["y"] - r["y"]
        info["ovd"] = ovd
        # base row (tread / talus top) of each soft row
        base, last = [], 0
        for i, r in enumerate(rows):
            if r["role"] in ("tread", "talus"):
                last = i
            base.append(last)
        info["base"] = base
        if self.kind == "transition":
            anc, top = [], []
            for k, t in enumerate(self.tiers):
                if k == 0:
                    a = next(i for i, r in enumerate(rows) if r["role"] in ("soft", "hard", "tread")
                             and abs(r["z"] - self.H_low) < 1e-9)
                else:
                    # the tread-back row at z0 (LOD3 may drop it: then the last row below z0)
                    a = max(i for i in range(info["lip_idx"] + 1) if rows[i]["z"] <= t["z0"] + 1e-9)
                    a = max(a, anc[-1])
                anc.append(a)
            for k in range(len(self.tiers)):
                top.append(anc[k + 1] if k + 1 < len(self.tiers) else info["lip_idx"])
            info["tier_anchor"], info["tier_top"] = anc, top
        # zero-mean displacement per row along the piece: the exact end profile then looks like an average slice of
        # the wall, so chained seams do not read as recessed slots (or proud ribs)
        info["mdy"] = None
        acc = [0.0] * n
        us = [4.5 + (self.L - 9.0) * (k + 0.5) / 24 for k in range(24)]
        for u in us:
            self.section(info, u)
            for i, d in enumerate(self._last_dy):
                acc[i] += d / len(us)
        info["mdy"] = acc
        return info

    def section(self, info, u, displace=True):
        """[(y, z)] and [(varnish, sand)] of every row at u."""
        rows, n = info["rows"], info["n"]
        L = self.L
        d = min(u, L - u)
        we = smooth01((d - 1.0) / FADE_M) if displace else 0.0
        lip_i = info["lip_idx"]
        H = self.H
        trans = self.kind == "transition"
        y = [r["y"] for r in rows]
        z = [r["z"] for r in rows]
        ry, rz = list(y), list(z)
        attrs = []
        for r in rows:
            if r["role"] == "talus":
                ti = clamp((r["y"] + 3.0) / 3.2, 0.0, 1.0)
                attrs.append((0.25, 1.0 - 0.8 * ti))
            elif r["role"] in ("plateau", "back"):
                attrs.append((0.35, 0.8))
            elif r["tag"] == "step_out":
                attrs.append((0.6, 0.0))
            else:
                attrs.append((0.75, 1.0))
        N = 0.0
        if we > 0.0:
            N = self.notch(u) * (self.tier_s(len(self.tiers) - 1, u) ** 4 if trans else 1.0)
            cone = self.cone(u) * self.style["cones"]
            Bbot = self.B(u, 2.0)
            vbase = 0.78 + 0.22 * fbm(u / 7.0, 1.0, self.s + 21, 2)
            top = H
            mdy = info.get("mdy")
            self._last_dy = [0.0] * n
            for i in range(lip_i + 1):
                r = rows[i]
                role, tag = r["role"], r["tag"]
                zi = rz[i]
                dy = dz = 0.0
                if role == "talus":
                    t = clamp((r["y"] + 3.0) / 3.2, 0.0, 1.0)
                    sw, sd, _ = self.scar_w(u, "soft", 1.8, 0, 0)
                    dy = (0.15 + 0.65 * t) * Bbot - (1 - t) * 0.45 * cone + 0.6 * t * sw * sd
                    if tag != "talus_front":
                        dz = cone * (0.35 + 0.85 * t) + 0.12 * n2(u / 2.2, t * 3, self.s + 5)
                    attrs[i] = (0.25, clamp(1.0 - 0.85 * t + 0.25 * n2(u / 5.0, t, self.s + 7), 0.1, 1.0))
                else:
                    p = r["p"] if r["p"] is not None else info["per"][i]
                    b = r["b"] if r["b"] is not None else 0
                    sw, sd, roofw = self.scar_w(u, role, zi, p, b)
                    dy = self.B(u, zi) + self.J(u, zi) + self.T(u, info["per"][i]) + sw * sd
                    # massive periods: pull the period's rows onto one straight setback line (sheer face, no shelves)
                    if r["lz"] is not None:
                        pp = min(p, len(self.per) - 1)
                        mline = p * SETBACK + SETBACK * r["lz"] / PERIOD + 0.5
                        dy += self.per[pp]["mass"] * (0.75 + 0.25 * n2(u / 9.0, p, self.s + 13)) * (mline - ry[i])
                    va = vbase + 0.5 * self.joint_mask(u, zi) + 0.25 * sw
                    sa = 1.0
                    if role == "soft":
                        P, off, brk, rr, bp = self.prot(u, p, b, zi)
                        P = P * (1.0 - sw) * (1.0 + 0.9 * roofw)
                        ovd = info["ovd"].get((p, b), 0.5)
                        t = r["t"] if r["t"] is not None else 0.5
                        wt = smooth01((t - 0.3) / 0.7)
                        soff, _, srr = cell_eval(bp["soft"], u, 0.22)
                        wn = smooth01((t - 0.6) / 0.4)          # undercut notch right under the hard bed
                        dy += 0.5 * (P - 1.0) * ovd * wt + bp["recess"] * min(P, 1.5) / 1.5 * wn
                        dy += (bp["lean"] + 1.1 * (srr - 0.5)) * t * (1.0 - sw) + soff * min(1.0, 2.5 * t) + self.F(u, zi)
                        if t > 0.6:
                            va += 0.25 * (t - 0.6) / 0.4          # dark sheet under the overhang
                        # small z jitter of soft rows between their neighbours
                        if not r["key"] and 0 < i < lip_i:
                            jz = 0.22 * n2(u / 3.0, zi / 2.0, self.s + 17)
                            lo, hi = rz[i - 1] + 0.15, rz[i + 1] - 0.15
                            if hi > lo:
                                dz = clamp(zi + jz, lo, hi) - zi
                    elif role == "hard":
                        P, off, brk, rr, bp = self.prot(u, p, b, zi)
                        P = P * (1.0 - sw) * (1.0 + 0.9 * roofw)
                        ovd = info["ovd"].get((p, b), 0.5)
                        dy += -0.5 * (P - 1.0) * ovd + (1.0 - brk) * (1.0 - sw) * off + 0.45 * brk
                        dy += 0.92 * self.F(u, zi)
                        if tag == "edge":
                            cham = bp["cham"] * (0.35 + 0.65 * rr) + 0.3 * brk + 0.2 * sw
                            dz = -min(cham, 0.45)
                            dy += 0.3 * cham
                            va += 0.15
                        elif tag in ("hard", "fill"):
                            dy += 0.12 * n2(u / 1.5, zi, bp["s"])
                            if tag == "hard":
                                cham = bp["cham"] * (0.35 + 0.65 * rr) + 0.3 * brk + 0.2 * sw
                                dz = -0.5 * min(cham, 0.45)
                        if tag == "step_out":
                            sa = 0.0
                    elif role == "tread":
                        dy += 0.35 * n2(u / 4.0, zi / 3.0, self.s + 31) + 0.9 * self.F(u, zi)
                        va = 0.45
                    if r["cat"] == "lip":
                        dy += 0.3 * n2(u / 3.0, 0.5, self.s + 41) + 0.5 * N
                        va += 0.2
                    # notch: compress the top 5 m
                    if N > 0 and zi > top - 5.0:
                        znew = (top - 5.0) + (zi - (top - 5.0)) * (1.0 - N / 5.0)
                        dz += znew - zi
                        va += 0.3
                    attrs[i] = (clamp(va, 0.2, 1.0), sa)
                self._last_dy[i] = dy
                if mdy is not None:
                    dy -= mdy[i]
                y[i] = ry[i] + we * dy
                z[i] = rz[i] + we * dz
            # ---- constraints on the full face (keep the ledge topology valid, keep the toe off the road)
            for i in range(1, lip_i + 1):
                r = rows[i]
                if r["tag"] == "talus_front":
                    y[i] = clamp(y[i], -3.5, -2.2)
                    z[i] = 0.0
                if abs(rz[i] - rz[i - 1]) < 1e-6:
                    dref = ry[i] - ry[i - 1]
                    if r["role"] == "tread":
                        m = min(abs(dref), 0.25)
                        z[i] = rz[i] + (z[i] - rz[i])          # tread keeps its band boundary (+ notch)
                    else:
                        m = min(abs(dref), 0.08)
                        z[i] = z[i - 1]
                    m *= we
                    if dref >= 0:
                        y[i] = max(y[i], y[i - 1] + m)
                    else:
                        y[i] = min(y[i], y[i - 1] - m)
                elif rz[i] > rz[i - 1]:
                    z[i] = max(z[i], z[i - 1] + min(0.1, 0.5 * (rz[i] - rz[i - 1])))
                if r["role"] == "soft" and info["base"][i] < i:
                    y[i] = max(y[i], y[info["base"][i]] - 0.1 * we)
                if r["role"] in ("soft", "hard", "tread"):
                    y[i] = clamp(y[i], -2.6, 15.0)
            y[0] = clamp(y[0], -3.5, -2.2)
            z[0] = 0.0
        # ---- transitions: collapse the tiers (bottom-up) onto the tread-back point of the bench below
        Zc, w = H, 1.0
        if trans:
            fy, fz, fa = list(y), list(z), list(attrs)
            zr = list(rz)           # reference z through the collapse: the current bench level = zr[lip]
            for k, t in enumerate(self.tiers):
                s = self.tier_s(k, u)
                a, tp = info["tier_anchor"][k], info["tier_top"][k]
                Ay, Az = y[a], z[a]
                for i in range(a + 1, tp + 1):
                    y[i] = Ay + (fy[i] - fy[a]) * s
                    z[i] = Az + (fz[i] - fz[a]) * s
                    zr[i] = zr[a] + (rz[i] - rz[a]) * s
                    attrs[i] = (lerp(attrs[a][0], fa[i][0], s), lerp(attrs[a][1], fa[i][1], s))
            Zc = zr[lip_i]
            w = (Zc - self.H_low) / (H - self.H_low)
        # ---- plateau (level at the current top Zc, padded rows lerp from the low to the high class layout)
        Lp_y = y[lip_i]
        pl = list(range(lip_i + 1, n - 2))
        for j in pl:
            r = rows[j]
            yr = lerp(r["y0"], r["y1"], w)
            dy = dz = 0.0
            if we > 0.0:
                off = max(0.0, 1.0 - (yr - Lp_y) / 6.0)
                if r["tag"] == "round":
                    dy = 0.4 * self.B(u, Zc) + 0.25 + 0.5 * self.J(u, Zc)
                    dz = -(0.35 + 0.2 * n2(u / 3.0, 1.5, self.s + 43))
                else:
                    dy = 0.2 * self.B(u, Zc) * off
                    dome = fbm(u / 11.0, yr / 7.0, self.s + 47, 2)
                    dz = (min(2.4, 0.12 * H) * max(0.0, dome) if yr - Lp_y > 2.5 else 0.0) \
                        - 0.35 * abs(n2(u / 5.0, yr / 4.0, self.s + 53))
                dz -= N * off
                attrs[j] = (0.35, clamp(0.7 + 0.3 * n2(u / 9.0, yr / 8.0, self.s + 49), 0.3, 1.0))
            y[j] = yr + we * dy
            z[j] = Zc + we * dz
        y[n - 2], z[n - 2] = BACK_Y, Zc
        y[n - 1], z[n - 1] = BACK_Y, 0.0
        m = 0.4 * we
        for j in reversed(pl):
            y[j] = min(y[j], y[j + 1] - m)
        prev = Lp_y + 0.2 * we
        for j in pl:
            y[j] = max(y[j], prev + m)
            prev = y[j]
        if we > 0.0 and pl:
            # no face row may sit behind the plateau front (deep scars / notches under the lip)
            ycap = y[pl[0]] - 0.3 * we
            for i in range(1, lip_i):
                if z[i] > z[pl[0]] - 8.0 and y[i] > ycap:
                    y[i] = ycap
        return list(zip(y, z)), attrs

    # ---------------- rings
    def ring_us(self, lod, dx):
        L = self.L
        n = max(2, int(math.ceil(L / dx - 1e-9)))
        forced = [0.0, L]
        if lod <= 1:
            forced += [1.0, L - 1.0]
        for j in self.joints:
            if lod == 0:
                forced += [j["u"], j["u"] - 0.5 * j["w"], j["u"] + 0.5 * j["w"], j["u"] - 0.22 * j["w"], j["u"] + 0.22 * j["w"]]
            elif lod == 1:
                forced += [j["u"], j["u"] - 0.45 * j["w"], j["u"] + 0.45 * j["w"]]
            elif lod == 2 and j["gully"]:
                forced += [j["u"]]
        for b0, b1 in getattr(self, "benches", []):
            forced += [b0, b1]          # every LOD keeps the bench end faces (no ramp at LOD2/3)
            if lod == 0:
                forced += [0.5 * (b0 + b1)]
        for sc in self.scars:
            if lod == 0:
                forced += [sc["u0"] - 0.4, sc["u0"] + 0.5, sc["u1"] - 0.5, sc["u1"] + 0.4]
            elif lod <= 2:
                forced += [sc["u0"], sc["u1"]]
        forced = sorted(set(round(f, 4) for f in forced if 0.0 <= f <= L))
        ff = [forced[0]]
        for f in forced[1:]:
            if f - ff[-1] > 0.12 or f == L:
                if f == L and L - ff[-1] <= 0.12 and ff[-1] != 0.0:
                    ff[-1] = L
                else:
                    ff.append(f)
        forced = ff
        step = L / n
        us = list(forced)
        for i in range(1, n):
            u = i * step
            if all(abs(u - f) > 0.42 * step for f in forced):
                us.append(u)
        return sorted(us)

    # ---------------- boulders: angular convex blocks (point clouds, hulled on the bpy side)
    def boulders(self, lod, sec_fn, foot_idx, ledge_idx=None):
        """[(points)] of talus blocks: same list on every LOD (LOD0 all, chamfered corners; LOD1 r >= 0.4 m,
        LOD2 r >= 0.8 m, LOD3 r >= 1.2 m, plain 8-corner blocks). Always behind y = -3.45 m."""
        rnd = random.Random(self.boulder_seed)
        L = self.L
        spots = []          # (u, r, kind)
        for sc in self.scars:
            for _ in range(rnd.randint(2, 4)):
                spots.append((sc["uc"] + rnd.uniform(-0.6, 0.6) * sc["w"], rnd.uniform(0.9, 1.7), "big"))
            for _ in range(rnd.randint(3, 6)):
                spots.append((sc["uc"] + rnd.uniform(-0.7, 0.7) * sc["w"], rnd.uniform(0.35, 0.8), "mid"))
        for j in self.joints:
            if j["gully"] and rnd.random() < 0.6:
                spots.append((j["u"] + rnd.uniform(-1.5, 1.5), rnd.uniform(0.7, 1.3), "big"))
        for _ in range(max(1, int(L / 16))):
            spots.append((rnd.uniform(3, L - 3), rnd.uniform(0.9, 1.5), "big"))
        for _ in range(int(L / 5)):
            c = rnd.choice(self.cones)
            u = c["u"] + rnd.uniform(-1.2, 1.2) * c["w"] if rnd.random() < 0.6 else rnd.uniform(2.5, L - 2.5)
            spots.append((u, rnd.uniform(0.4, 0.85), "mid"))
        for _ in range(int(L / 2.2)):
            c = rnd.choice(self.cones)
            u = c["u"] + rnd.uniform(-1.4, 1.4) * c["w"] if rnd.random() < 0.65 else rnd.uniform(2.0, L - 2.0)
            spots.append((u, rnd.uniform(0.17, 0.38), "scree"))
        out = []
        for (u, r, kind) in spots:
            # consume the random stream identically on every LOD
            sx, sy, sz = r * rnd.uniform(0.95, 1.5), r * rnd.uniform(0.7, 1.05), r * rnd.uniform(0.45, 0.85)
            corners = []
            for cx in (-1, 1):
                for cy in (-1, 1):
                    for cz in (-1, 1):
                        base = [cx * sx * rnd.uniform(0.72, 1.0), cy * sy * rnd.uniform(0.72, 1.0),
                                cz * sz * rnd.uniform(0.72, 1.0)]
                        cut = [rnd.uniform(0.5, 0.85) for _ in range(3)]
                        chamf = rnd.random() < (0.75 if kind == "big" else (0.4 if kind == "mid" else 0.0))
                        corners.append((base, cut, chamf))
            yaw = rnd.uniform(0, math.tau)
            pitch = rnd.uniform(-0.35, 0.35) if kind == "big" else rnd.uniform(-0.2, 0.2)
            roll = rnd.uniform(-0.35, 0.35) if kind == "big" else rnd.uniform(-0.2, 0.2)
            ty = rnd.random()
            sink = rnd.uniform(0.25, 0.45)
            if (lod == 1 and r < 0.4) or (lod == 2 and r < 0.8) or (lod == 3 and r < 1.2):
                continue
            u = clamp(u, 2.2 + r * 1.5, L - 2.2 - r * 1.5)
            pts = []
            for base, cut, chamf in corners:
                if chamf and lod == 0:
                    for ax in range(3):
                        q = list(base)
                        q[ax] *= cut[ax]
                        pts.append(q)
                else:
                    pts.append(base)
            # rotate (roll about x, pitch about y, yaw about z)
            cr, sr, cp, sp, cyw, syw = math.cos(roll), math.sin(roll), math.cos(pitch), math.sin(pitch), math.cos(yaw), math.sin(yaw)
            loc = []
            for x0, y0, z0 in pts:
                y1, z1 = y0 * cr - z0 * sr, y0 * sr + z0 * cr
                x1, z2 = x0 * cp + z1 * sp, -x0 * sp + z1 * cp
                loc.append((x1 * cyw - y1 * syw, x1 * syw + y1 * cyw, z2))
            sec, _ = sec_fn(u)
            ymin_l = min(l[1] for l in loc)
            ymax_l = max(l[1] for l in loc)
            ylim = -3.45
            if self.kind == "corner" and not self.concave:
                ylim += max(abs(l[0]) for l in loc) ** 2 / (2 * self.R) + 0.02   # arc curvature
            yfront = max(sec[0][0], ylim) - ymin_l
            yfoot = min(p[0] for p in sec[foot_idx:foot_idx + 3]) - 0.3 * ymax_l
            if yfoot < yfront:
                yfoot = yfront
            yy = lerp(yfront, yfoot, ty)
            tz = _talus_height(sec, yy)
            zmin_l = min(l[2] for l in loc)
            zc = tz - zmin_l - sink * (max(l[2] for l in loc) - zmin_l)
            out.append([self.to_world(u, yy + yr, max(zc + z0, 0.02), dx=xr) for xr, yr, z0 in loc])
        # fallen blocks resting on wide treads (LOD0 / LOD1)
        for _ in range(int(L / 3.5)):
            u = rnd.uniform(3.0, L - 3.0)
            r = rnd.uniform(0.22, 0.6)
            sx, sy, sz = r * rnd.uniform(1.0, 1.6), r * rnd.uniform(0.6, 0.9), r * rnd.uniform(0.45, 0.8)
            yaw = rnd.uniform(-0.6, 0.6)
            pick = rnd.random()
            ty = rnd.random()
            if lod >= 2 or (lod == 1 and r < 0.4) or not ledge_idx:
                continue
            sec, _ = sec_fn(u)
            i = ledge_idx[int(pick * len(ledge_idx)) % len(ledge_idx)]
            (ye, ze), (yb, zb) = sec[i - 1], sec[i]
            if zb > sec[-2][1] - 1.0:
                continue
            cyw, syw = math.cos(yaw), math.sin(yaw)
            loc = []
            for cx in (-1, 1):
                for cy in (-1, 1):
                    for cz in (-1, 1):
                        x0, y0 = cx * sx, cy * sy
                        loc.append((x0 * cyw - y0 * syw, x0 * syw + y0 * cyw, cz * sz))
            ymin_l, ymax_l = min(l[1] for l in loc), max(l[1] for l in loc)
            lo, hi = ye + 0.12 - ymin_l, yb + 0.35 - ymax_l
            if hi < lo or yb - ye < 0.9:
                continue
            yy = lerp(lo, hi, ty)
            zc = zb + sz * 0.7
            out.append([self.to_world(u, yy + yr, zc + z0, dx=xr) for xr, yr, z0 in loc])
        return out


def _talus_height(sec, y):
    """z of the talus surface at y (first crossing of the section polyline)."""
    if y <= sec[0][0]:
        return 0.0
    for (y0, z0), (y1, z1) in zip(sec[:-1], sec[1:]):
        if y0 <= y <= y1 and y1 > y0:
            return z0 + (z1 - z0) * (y - y0) / (y1 - y0)
    return sec[4][1] if len(sec) > 4 else 0.5
