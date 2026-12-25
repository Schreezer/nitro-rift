"""Standing and working people for the harbor (vertex-painted, one draw a group). A stick figure with a radius at every joint is turned
into a body by the skin modifier, thinned out, and painted by where each face lies on the body."""
import bpy, math
from mathutils import Vector
import harbor_kit as H

# joint: rest position (x to the figure's left, -y forward, z up) and radius
BASE = {"pel": ((0, 0, .95), .150), "wst": ((0, .01, 1.10), .140), "chs": ((0, .0, 1.32), .165), "nck": ((0, 0, 1.50), .062),
        "hed": ((0, -.025, 1.575), .050)}


def limb(a, b, bend, l1, l2):
    """Middle joint of a two-bone limb, bent toward `bend`."""
    a, b, bend = Vector(a), Vector(b), Vector(bend)
    d = b - a
    L = min(d.length, (l1 + l2) * .998)
    d.normalize()
    x = (l1 * l1 - l2 * l2 + L * L) / (2 * L)
    h = math.sqrt(max(l1 * l1 - x * x, 0))
    n = (bend - d * bend.dot(d)).normalized()
    return a + d * x + n * h, a + d * L


def person(k, pose="stand", top=(.2, .2, .24), legs=(.13, .14, .18), skin=0, vest=None, helmet=None, hair=(.10, .07, .05), shoes=(.10, .10, .11),
           coat=False, umbrella=None, cap=None, height=1.0, lean=0.0, headset=False):
    """Adds one figure at the kit's origin, facing -Y (the front)."""
    hands = {"stand": ((.23, .02, .80), (-.23, .02, .80)), "hips": ((.19, -.04, 1.02), (-.19, -.04, 1.02)), "arms": ((-.10, -.22, 1.20), (.12, -.24, 1.24)),
             "phone": ((.10, -.27, 1.30), (-.23, .0, .80)), "wave": ((.42, -.18, 1.92), (-.22, .0, .82)), "camera": ((.08, -.27, 1.56), (-.08, -.27, 1.56)),
             "board": ((.17, -.36, 1.12), (-.17, -.36, 1.12)), "push": ((.20, -.50, 1.02), (-.20, -.50, 1.02)), "umbrella": ((.16, -.20, 1.24), (-.23, .02, .80)),
             "crouch": ((.20, -.44, .52), (-.16, -.46, .62)), "sit": ((.16, -.34, .74), (-.16, -.34, .74)), "walk": ((.22, -.24, .92), (-.22, .20, .90)),
             "drink": ((.09, -.24, 1.46), (-.22, .0, .82))}[pose]
    feet = {"walk": ((.09, -.30, .07), (-.09, .28, .10)), "crouch": ((.15, -.20, .07), (-.13, .16, .07)), "sit": ((.13, -.46, .07), (-.13, -.42, .07)),
            "push": ((.10, -.12, .07), (-.10, .34, .08))}.get(pose, ((.12, -.02, .07), (-.13, .03, .07)))
    drop = {"crouch": -.46, "sit": -.42}.get(pose, 0.0)
    fwd = {"push": -.16, "crouch": -.14}.get(pose, 0.0) - lean
    P, R = [], []

    def add(p, r):
        P.append(Vector(p)); R.append(r)
        return len(P) - 1
    ids = {}
    for n, (p, r) in BASE.items():
        t = max(0.0, (p[2] - .95) / .7)
        ids[n] = add((p[0], p[1] + fwd * t, p[2] + drop), r)
    E = [(ids["pel"], ids["wst"]), (ids["wst"], ids["chs"]), (ids["chs"], ids["nck"]), (ids["nck"], ids["hed"])]
    for i, s in enumerate((1, -1)):
        sh = P[ids["chs"]] + Vector((s * .185, .0, .075))
        hd = Vector(hands[i])
        if pose in ("stand", "hips"):
            hd.z += drop
        el, hd = limb(sh, hd, (s * .6, .8, -.3), .29, .27)
        a = [add(sh, .068), add(el, .048), add(hd, .040)]
        E += [(ids["chs"], a[0]), (a[0], a[1]), (a[1], a[2])]
        hp = P[ids["pel"]] + Vector((s * .095, 0, -.06))
        kn, an = limb(hp, feet[i], (s * .12, -1, 0), .43, .42)
        b = [add(hp, .092), add(kn, .064), add(an, .050), add(an + Vector((s * .02, -.15, -.035)), .043)]
        E += [(ids["pel"], b[0]), (b[0], b[1]), (b[1], b[2]), (b[2], b[3])]
        ids["h%d" % i] = a[2]; ids["e%d" % i] = a[1]; ids["a%d" % i] = b[2]
    me = bpy.data.meshes.new("p")
    me.from_pydata([tuple(p) for p in P], E, [])
    ob = bpy.data.objects.new("p", me)
    bpy.context.scene.collection.objects.link(ob)
    sk = ob.modifiers.new("s", 'SKIN')
    for i, v in enumerate(me.skin_vertices[0].data):
        v.radius = (R[i], R[i] * (.72 if i in (ids["chs"], ids["wst"], ids["pel"]) else 1.0))
    me.skin_vertices[0].data[ids["pel"]].use_root = True
    sk.use_smooth_shade = True
    ob.modifiers.new("u", 'SUBSURF').levels = 1
    if k.lod:
        d = ob.modifiers.new("d", 'DECIMATE'); d.ratio = (.30, .11)[min(k.lod, 2) - 1]
    else:
        d = ob.modifiers.new("d", 'DECIMATE'); d.ratio = .62
    dg = bpy.context.evaluated_depsgraph_get()
    m2 = bpy.data.meshes.new_from_object(ob.evaluated_get(dg))
    bpy.data.objects.remove(ob)
    tmp = bpy.data.objects.new("t", m2)
    nz, wz = P[ids["nck"]].z, P[ids["wst"]].z - .06
    H0 = P[ids["hed"]] + Vector((0, -.012, .075))
    hz = H0.z
    hnd = [P[ids["h0"]], P[ids["h1"]]]
    ank = [P[ids["a0"]].z, P[ids["a1"]].z]

    def paint(c, n):
        if c.z > nz + .005 and (c - P[ids["hed"]]).length < .26:
            return dict(c=helmet if helmet else H.SKIN[skin], r=.55)
        if min((c - q).length for q in hnd) < .055:
            return dict(c=H.SKIN[skin] if not helmet else (.10, .10, .11), r=.6)
        if c.z < .125:
            return dict(c=shoes, r=.5)
        if c.z < wz and min((c - P[ids["e0"]]).length, (c - P[ids["e1"]]).length, *[(c - q).length for q in hnd]) > .13 or (c.z < wz and abs(c.x) < .16):
            return dict(c=top if coat and c.z > wz - .34 else legs, r=.8)
        if vest and abs(c.x) < .215 and c.z < nz - .02:
            z = c.z - P[ids["wst"]].z
            return dict(c=(.86, .86, .80), r=.3) if .02 < z < .09 else dict(c=vest, r=.75)
        return dict(c=top, r=.8)
    with k.at(s=height):
        k.mesh(tmp, paint)
        head(k, H0, H.SKIN[skin], hair, helmet, cap)
        if k.lod < 2 and (cap or helmet):
            q = H0
            with k.ink(c=cap or helmet, r=.5):
                k.box((0, q.y - (.135 if cap else .14), hz + (.045 if cap else .07)), (.14, .10, .016), bottom=True)
        if headset and k.lod == 0:
            with k.ink(c=(.08, .08, .09), r=.5):
                for s in (-1, 1):
                    k.box((s * .092, H0.y + .01, hz + .02), (.035, .07, .085))
                k.strut((-.1, H0.y + .01, hz + .06), (0, H0.y + .01, hz + .135), .025)
                k.strut((.1, H0.y + .01, hz + .06), (0, H0.y + .01, hz + .135), .025)
        h = hnd[0]
        if pose == "camera":
            with k.ink(c=(.08, .08, .09), r=.4):
                k.box((0, -.30, 1.57), (.15, .10, .11)); k.cyl((0, -.34, 1.57), (0, -.56, 1.57), .042, 8)
        elif pose == "phone":
            with k.ink(c=(.55, .75, 1.0), r=.3, e=3.0):
                k.box((h.x, h.y - .04, h.z + .05), (.07, .012, .13))
        elif pose == "board":
            with k.ink(c=(.80, .80, .78), r=.6):
                k.box((0, -.40, 1.13), (.30, .02, .22))
        elif pose == "wave":
            with k.ink(c=H.GALV, r=.4):
                k.cyl(h - Vector((0, 0, .1)), h + Vector((.08, -.05, .62)), .012, 5)
            with k.ink(c=(.16, .50, .24), r=.7):
                a, u = h + Vector((.08, -.05, .62)), h + Vector((.05, -.035, .22))
                q = [a, u, u + Vector((.30, .03, -.05)), u + Vector((.55, .0, .02)), a + Vector((.55, 0, .02)), a + Vector((.30, .03, -.05))]
                for f in ((q[0], q[1], q[2], q[5]), (q[5], q[2], q[3], q[4])):
                    k.face(f); k.face(list(reversed(f)))
        elif pose == "drink":
            with k.ink(c=(.86, .84, .80), r=.6):
                k.cyl(h + Vector((0, -.03, -.03)), h + Vector((0, -.03, .09)), .035, 6)
        if umbrella:
            brolly(k, (h.x, h.y - .02, h.z), umbrella)


def head(k, c, skin, hair, helmet, cap):
    """Ovoid head with a jaw; hair, cap or helmet is a shell over the back and the crown."""
    seg, rows = (10, 7) if k.lod == 0 else ((7, 5) if k.lod == 1 else (5, 4))
    g = 1.32 if helmet else 1.0

    def P(i, j, m=1.0):
        a, t = 2 * math.pi * i / seg, math.pi * j / rows
        x, y, z = math.sin(t) * math.cos(a), math.sin(t) * math.sin(a), math.cos(t)
        jaw = 1.0 - .22 * max(0.0, -z) * (1 if y < .3 else .4)
        return c + Vector((x * .074 * jaw * m, y * .094 * jaw * m, z * .118 * m))
    for j in range(rows):
        for i in range(seg):
            q = [P(i, j, g), P(i + 1, j, g), P(i + 1, j + 1, g), P(i, j + 1, g)]
            q = q[:1] + q[2:] if j == 0 else (q[:3] if j == rows - 1 else q)
            m = sum(q, Vector()) / len(q) - c
            up, front = m.z / .118, -m.y / .094
            if helmet:
                col, r = ((.05, .06, .08), .12) if front > .55 and -.45 < up < .62 else (helmet, .22)
            elif up > .62 or (front < .12 and up > -.45):
                col, r = (cap, .8) if cap and up > .25 else (hair, .7)
            else:
                col, r = skin, .5
            with k.ink(c=col, r=r, smooth=True):
                k.face(q, want=m)


def brolly(k, h, col):
    x, y, z = h
    with k.ink(c=(.16, .16, .17), r=.4):
        k.cyl((x, y, z - .1), (x, y, z + .92), .011, 5)
    n = 8
    rim, mid = [], []
    for i in range(n):
        a = 2 * math.pi * i / n
        rim.append(Vector((x + .56 * math.cos(a), y + .56 * math.sin(a), z + .62)))
        mid.append(Vector((x + .32 * math.cos(a), y + .32 * math.sin(a), z + .83)))
    top = Vector((x, y, z + .91))
    for i in range(n):
        j = (i + 1) % n
        c = col if i % 2 or len(col) == 3 and not isinstance(col[0], tuple) else col
        with k.ink(c=c, r=.45):
            sag = (rim[i] + rim[j]) / 2 + Vector((0, 0, .045))
            for f in ((mid[i], mid[j], top), (rim[i], sag, mid[i]), (sag, mid[j], mid[i]), (sag, rim[j], mid[j])):
                k.face(f, want=(0, 0, 1)); k.face(f, want=(0, 0, -1))


VEST = (.92, .42, .06)
LIME = (.72, .86, .12)


def marshal(k, i=0):
    person(k, ("wave", "arms", "hips", "stand")[i % 4], top=(.88, .40, .08), legs=(.86, .38, .08), vest=(.95, .50, .08), skin=i % 4, cap=(.88, .40, .08) if i % 2 else None,
           helmet=(.90, .90, .88) if i % 2 == 0 else None)


def mechanic(k, i=0, col=(.16, .17, .22), pose=None):
    person(k, pose or ("arms", "hips", "push", "crouch")[i % 4], top=col, legs=col, helmet=(.86, .86, .85) if i % 3 != 2 else None, cap=(.1, .1, .12), skin=(i * 3) % 4, headset=True)


STREET = [dict(top=(.16, .20, .30), legs=(.12, .13, .17), pose="umbrella", umbrella=(.60, .12, .12), coat=True), dict(top=(.50, .42, .32), legs=(.14, .14, .16), pose="phone", coat=True, hair=(.20, .12, .07)),
          dict(top=(.62, .62, .60), legs=(.18, .22, .32), pose="walk", hair=(.07, .06, .06)), dict(top=(.36, .12, .16), legs=(.11, .11, .13), pose="umbrella", umbrella=(.12, .14, .18), coat=True),
          dict(top=(.13, .30, .28), legs=(.22, .20, .18), pose="hips", cap=(.70, .66, .58)), dict(top=(.78, .74, .64), legs=(.13, .14, .20), pose="walk", umbrella=None, coat=True, hair=(.32, .20, .10)),
          dict(top=(.24, .24, .27), legs=(.12, .12, .14), pose="drink"), dict(top=(.70, .46, .14), legs=(.16, .18, .26), pose="umbrella", umbrella=(.82, .82, .80), coat=True)]


def walker(k, i):
    d = dict(STREET[i % len(STREET)])
    person(k, skin=(i * 5 + 1) % 4, height=.94 + .012 * ((i * 7) % 11), **d)
