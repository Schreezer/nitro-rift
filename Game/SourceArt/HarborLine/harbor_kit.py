"""Mesh kit for the places of Neon Harbor: start paddock, pavements, container port, launch ramp (build_paddock.py, build_street.py,
../HarborQuay/build_port.py, ../HarborRoof/build_ramp.py). One material for all of it (M_Apex_HarborProp, apex_harbor_look.py), so a
whole van, tent or crane is one draw:

  vertex colour rgb   paint (sRGB bytes; the shader squares them)
  vertex colour a     ambient occlusion, ray-cast here (the game has no screen-space AO)
  UV0                 T_City_PropArt atlas (props_art.py); plain parts sit on its white patch
  UV1                 x = roughness (+2 = metal), y = glow
  UV2                 x = light that reaches the point from the piece's own lamps (radiance / albedo), y = how warm it is; worked out here

Metres, Z up. Blender +Y becomes UE -Y on export (the axes are mirrored), so "front" is built at -Y here and is +Y in the game.
"""
import sys
sys.dont_write_bytecode = True
import bpy, bmesh, math, os, random, json
from contextlib import contextmanager
from mathutils import Vector, Matrix
from mathutils.bvhtree import BVHTree
KITDIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, "/Users/chirag13/development/racing-game/assets-src/tools")
import common as C

ART = json.load(open(os.path.join(KITDIR, "props_art.json")))      # region -> x, y, w, h (pixels, origin top left)
SIZE = float(ART["_size"])
SLOT = "M_Harbor_Prop"

# paints (sRGB)
WHITE, OFF, GREY, DARK, BLACK, RUBBER = (.86, .86, .85), (.70, .70, .67), (.45, .46, .48), (.20, .21, .23), (.09, .09, .10), (.11, .11, .115)
STEEL, GALV, CONC, ASPH = (.52, .54, .57), (.62, .64, .66), (.50, .49, .47), (.24, .24, .25)
RED, ORANGE, YELLOW, GREEN, BLUE, TEAL = (.68, .10, .08), (.86, .36, .07), (.88, .66, .10), (.13, .40, .22), (.10, .24, .52), (.10, .42, .46)
SKIN = [(.80, .60, .48), (.62, .43, .32), (.45, .30, .22), (.86, .68, .57)]
WARM, SOD, COOL = (1.0, .86, .66), (1.0, .70, .36), (.92, .97, 1.0)


class Kit(object):
    """Mesh builder with a pen: colour, roughness, metal, glow, art region."""

    def __init__(self, name, lod=0):
        self.name, self.lod = name, lod
        self.bm = bmesh.new()
        self.uv0 = self.bm.loops.layers.uv.new("UVMap")
        self.uv1 = self.bm.loops.layers.uv.new("Surf")
        self.uv2 = self.bm.loops.layers.uv.new("Lamp")
        self.col = self.bm.loops.layers.color.new("Col")
        self.mats = [SLOT]
        self.M = Matrix.Identity(4)
        self.pen = dict(c=GREY, r=0.6, m=0, e=0.0, smooth=False, slot=0)
        self.ucx = []

    @contextmanager
    def at(self, x=0, y=0, z=0, yaw=0.0, pitch=0.0, roll=0.0, s=1.0):
        old = self.M
        self.M = old @ Matrix.Translation((x, y, z)) @ Matrix.Rotation(math.radians(yaw), 4, 'Z') @ Matrix.Rotation(math.radians(pitch), 4, 'Y') \
            @ Matrix.Rotation(math.radians(roll), 4, 'X') @ Matrix.Diagonal((s, s, s, 1))
        yield self
        self.M = old

    @contextmanager
    def ink(self, c=None, r=None, m=None, e=None, smooth=None, slot=None):
        old = dict(self.pen)
        for k, v in (("c", c), ("r", r), ("m", m), ("e", e), ("smooth", smooth)):
            if v is not None:
                self.pen[k] = v
        if slot is not None:
            if slot not in self.mats:
                self.mats.append(slot)
            self.pen["slot"] = self.mats.index(slot)
        yield self
        self.pen = old

    # ------------------------------------------------------------------------------------------------ faces
    def face(self, pts, art=None, uvs=None, want=None, raw_uv=False):
        """art: region name; its rectangle is laid over the quad in the order bottom-left, bottom-right, top-right, top-left."""
        q = [self.M @ Vector(p) for p in pts]
        if want is not None:
            n = (q[1] - q[0]).cross(q[2] - q[0])
            if n.dot(self.M.to_3x3() @ Vector(want)) < 0:
                q.reverse()
                uvs = list(reversed(uvs)) if uvs else None
                if art and not uvs:
                    uvs = [(0, 1), (1, 1), (1, 0), (0, 0)]
        vs = [self.bm.verts.new(p) for p in q]
        try:
            f = self.bm.faces.new(vs)
        except ValueError:
            return None
        p = self.pen
        f.smooth = p["smooth"]
        f.material_index = p["slot"]
        x, y, w, h = ART[art or "white"]
        if raw_uv:
            uv = uvs
        else:
            if not art:
                uvs = [(.5, .5)] * len(vs)
            elif uvs is None:
                uvs = [(0, 0), (1, 0), (1, 1), (0, 1)]
            pad = 1.0
            uv = [((x + pad + u * (w - 2 * pad)) / SIZE, 1.0 - (y + h - pad - v * (h - 2 * pad)) / SIZE) for u, v in uvs]
        for l, t in zip(f.loops, uv):
            l[self.uv0].uv = t
            l[self.uv1].uv = (min(p["r"], 1.0) + (2.0 if p["m"] else 0.0), p["e"])
            l[self.col] = (*p["c"], 1.0)
        return f

    def box(self, c, s, bev=0.0, art=None, bottom=False, sides="xXyYzZ"):
        """Box by centre and size. bev = chamfer (only close up). art = {side: region}. sides: x -X, X +X, y -Y (front), ..."""
        cx, cy, cz = c
        hx, hy, hz = s[0] / 2.0, s[1] / 2.0, s[2] / 2.0
        art = art or {}
        if self.lod > 0 or min(s) < bev * 3:
            bev = 0.0
        b = bev
        F = {'z': [(-1, 1, -1), (1, 1, -1), (1, -1, -1), (-1, -1, -1)], 'Z': [(-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)],
             'y': [(-1, -1, -1), (1, -1, -1), (1, -1, 1), (-1, -1, 1)], 'Y': [(1, 1, -1), (-1, 1, -1), (-1, 1, 1), (1, 1, 1)],
             'x': [(-1, 1, -1), (-1, -1, -1), (-1, -1, 1), (-1, 1, 1)], 'X': [(1, -1, -1), (1, 1, -1), (1, 1, 1), (1, -1, 1)]}
        ax = {'x': 0, 'y': 1, 'z': 2}
        for k, q in F.items():
            if k not in sides or (k == 'z' and not bottom):
                continue
            a = ax[k.lower()]
            pts = []
            for v in q:
                p = [v[0] * (hx - b), v[1] * (hy - b), v[2] * (hz - b)]
                p[a] = v[a] * (hx, hy, hz)[a]
                pts.append((cx + p[0], cy + p[1], cz + p[2]))
            self.face(pts, art.get(k))
        if b > 0.0:
            h = (hx, hy, hz)
            for a in range(3):                                   # 12 edges
                o1, o2 = (a + 1) % 3, (a + 2) % 3
                for s1 in (-1, 1):
                    for s2 in (-1, 1):
                        def P(t, w):
                            p = [0, 0, 0]
                            p[a] = t * (h[a] - b)
                            p[o1] = s1 * (h[o1] - (b if w else 0))
                            p[o2] = s2 * (h[o2] - (0 if w else b))
                            return (cx + p[0], cy + p[1], cz + p[2])
                        want = [0, 0, 0]
                        want[o1], want[o2] = s1, s2
                        self.face([P(-1, 0), P(1, 0), P(1, 1), P(-1, 1)], want=want)
            for sx in (-1, 1):                                   # 8 corners
                for sy in (-1, 1):
                    for sz in (-1, 1):
                        self.face([(cx + sx * hx, cy + sy * (hy - b), cz + sz * (hz - b)), (cx + sx * (hx - b), cy + sy * hy, cz + sz * (hz - b)),
                                   (cx + sx * (hx - b), cy + sy * (hy - b), cz + sz * hz)], want=(sx, sy, sz))

    def cyl(self, a, b, r, n=10, r1=None, caps=(True, True), art=None):
        a, b = Vector(a), Vector(b)
        r1 = r if r1 is None else r1
        n = max(4, n if self.lod == 0 else (n * 2 // 3 if self.lod == 1 else n // 2))
        d = (b - a).normalized()
        u = d.cross(Vector((0, 0, 1)))
        u = Vector((1, 0, 0)) if u.length < 1e-3 else u.normalized()
        w = d.cross(u)
        R = [u * math.cos(2 * math.pi * i / n) + w * math.sin(2 * math.pi * i / n) for i in range(n)]
        old = self.pen["smooth"]
        self.pen["smooth"] = True
        for i in range(n):
            j = (i + 1) % n
            q = [a + R[i] * r, a + R[j] * r, b + R[j] * r1, b + R[i] * r1]
            if r1 < 1e-4:
                q = q[:3]
            self.face(q, want=(R[i] + R[j]) * 1.0 + d * (r - r1) * 0.01)
        self.pen["smooth"] = False
        for k, (p, rr, s) in enumerate(((a, r, -1), (b, r1, 1))):
            if caps[k] and rr > 1e-4:
                ring = [p + R[i] * rr for i in range(n)]
                uv = [(.5 + .5 * math.cos(2 * math.pi * i / n), .5 + .5 * math.sin(2 * math.pi * i / n)) for i in range(n)]
                self.fan(ring, d * s, art, uv)
        self.pen["smooth"] = old

    def fan(self, ring, want, art=None, uv=None):
        """n-gon as triangles round its middle (long n-gons come back from the FBX with holes)."""
        c = sum((Vector(p) for p in ring), Vector()) / len(ring)
        n = len(ring)
        for i in range(n):
            j = (i + 1) % n
            self.face([c, ring[i], ring[j]], art, [(.5, .5), uv[i], uv[j]] if art and uv else None, want=want)

    def strut(self, a, b, w, h=None):
        """Square bar from a to b."""
        a, b = Vector(a), Vector(b)
        d = (b - a).normalized()
        s = d.cross(Vector((0, 0, 1)))
        s = Vector((1, 0, 0)) if s.length < 1e-3 else s.normalized()
        u = s.cross(d).normalized()
        s, u = s * w / 2, u * (h or w) / 2
        p = [a - s - u, a + s - u, a + s + u, a - s + u]
        q = [v + (b - a) for v in p]
        for i in range(4):
            j = (i + 1) % 4
            self.face([p[i], p[j], q[j], q[i]], want=(p[i] + p[j]) / 2 - a)
        self.face(p, want=-d)
        self.face(q, want=d)

    def tube(self, pts, r, n=6):
        for a, b in zip(pts, pts[1:]):
            self.cyl(a, b, r, n, caps=(False, False))

    def prism(self, prof, y0, y1, art=None):
        """Profile (x, z), counter-clockwise seen from the front (-Y), pushed from y0 to y1."""
        a = [Vector((x, y0, z)) for x, z in prof]
        b = [Vector((x, y1, z)) for x, z in prof]
        n = len(prof)
        c = sum(a, Vector()) / n
        for i in range(n):
            j = (i + 1) % n
            m = (a[i] + a[j]) / 2 - c
            e = a[j] - a[i]
            nrm = Vector((e.z, 0, -e.x))
            if nrm.dot(m) < 0:
                nrm = -nrm
            self.face([a[i], a[j], b[j], b[i]], want=nrm)
        self.face(a, art, want=(0, -1, 0)) if len(a) <= 4 else self.fan(a, (0, -1, 0))
        self.face(b, art, want=(0, 1, 0)) if len(b) <= 4 else self.fan(b, (0, 1, 0))

    def mesh(self, bm_or_ob, colour):
        """Adds another object's faces; colour(co, normal) -> pen dict changes."""
        me = bm_or_ob.data
        for p in me.polygons:
            pts = [me.vertices[i].co.copy() for i in p.vertices]
            c = sum(pts, Vector()) / len(pts)
            with self.ink(smooth=True, **colour(c, p.normal)):
                self.face(pts)

    # ------------------------------------------------------------------------------------------------ output
    def finish(self, ao=1.6, ground=True, rays=28, floor=0.30, cell=1.3, lamps=True, gain=1.0):
        bm = self.bm
        bmesh.ops.triangulate(bm, faces=[f for f in bm.faces if len(f.verts) > 4])
        bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=0.0008)
        bm.normal_update()
        L = lamp_samples(bm, self.uv1, self.col) if lamps else []
        if L and self.lod < 2:
            cut_near_lamps(bm, L, cell * (1.0 if self.lod == 0 else 2.0))
        name = self.name + ("" if self.lod == 0 else "_LOD%d" % self.lod)
        if ao:
            bake_ao(bm, self.col, ao, ground, rays, floor, self.uv1)
        if L:
            bake_lamps(bm, [(p, n, w * gain, q) for p, n, w, q in L], self.uv1, self.uv2)
        me = bpy.data.meshes.new(name)
        bm.to_mesh(me)
        bm.free()
        ob = bpy.data.objects.new(name, me)
        bpy.context.scene.collection.objects.link(ob)
        for m in self.mats:
            me.materials.append(bpy.data.materials.get(m) or bpy.data.materials.new(m))
        for m in list(me.materials):
            m.use_nodes = True
        me.set_sharp_from_angle(angle=math.radians(38))
        objs = [ob]
        for i, pts in enumerate(self.ucx if self.lod == 0 else []):
            b2 = bmesh.new()
            for p in pts:
                b2.verts.new(p)
            bmesh.ops.convex_hull(b2, input=b2.verts)
            m2 = bpy.data.meshes.new("UCX_%s_%02d" % (name, i))
            b2.to_mesh(m2)
            b2.free()
            u = bpy.data.objects.new(m2.name, m2)
            bpy.context.scene.collection.objects.link(u)
            objs.append(u)
        return objs

    def hull(self, x0, y0, z0, x1, y1, z1):
        self.ucx.append([(x, y, z) for x in (x0, x1) for y in (y0, y1) for z in (z0, z1)])


_DIRS = []


def bake_ao(bm, layer, dist, ground, rays, floor, surf):
    global _DIRS
    if len(_DIRS) != rays:
        r = random.Random(7)
        _DIRS = []
        for i in range(rays):                                    # cosine-weighted spiral
            u = (i + .5) / rays
            a = i * 2.399963 + r.random() * .1
            _DIRS.append((math.sqrt(u) * math.cos(a), math.sqrt(u) * math.sin(a), math.sqrt(1 - u)))
    tree = BVHTree.FromBMesh(bm, epsilon=0.0)
    cache = {}
    for f in bm.faces:
        if f.loops[0][surf].uv.y > 0.5:                          # lamps
            continue
        n = f.normal
        c = f.calc_center_median()
        t = n.cross(Vector((0, 0, 1)) if abs(n.z) < .9 else Vector((1, 0, 0))).normalized()
        b = n.cross(t)
        for l in f.loops:
            p = l.vert.co.lerp(c, 0.04) + n * 0.008
            k = (round(p.x, 2), round(p.y, 2), round(p.z, 2), round(n.x, 1), round(n.y, 1), round(n.z, 1))
            v = cache.get(k)
            if v is None:
                hit = 0.0
                for dx, dy, dz in _DIRS:
                    d = t * dx + b * dy + n * dz
                    h = tree.ray_cast(p, d, dist)
                    q = h[3] if h[0] is not None else None
                    if ground and d.z < -1e-3 and p.z > 0:
                        g = p.z / -d.z
                        if g < dist and (q is None or g < q):
                            q = g
                    if q is not None:
                        hit += 1.0 - 0.7 * q / dist
                v = cache[k] = max(floor, 1.0 - hit / rays) ** 1.15
            col = l[layer]
            l[layer] = (col[0], col[1], col[2], v)


def lamp_samples(bm, surf, col):
    """Every glowing face as points of light: position, normal, radiance x area, warmth."""
    out = []
    for f in bm.faces:
        e = f.loops[0][surf].uv.y
        if e < 0.8:
            continue
        c = f.loops[0][col]
        lum = (c[0] ** 2 * .3 + c[1] ** 2 * .59 + c[2] ** 2 * .11) * (0.42 if e < 5 else 1.0)       # prints and screens are half dark
        warm = min(max((c[0] ** 2 - c[2] ** 2) * 1.1, 0.0), 1.0) if e >= 5 else .45
        v = [l.vert.co for l in f.loops]
        a = f.calc_area()
        if a * e * lum < 0.004:
            continue
        n = max(1, min(6, int(math.ceil(max((v[i] - v[i - 1]).length for i in range(len(v))) / 1.2))))
        t = v[:3]
        pts = []
        for i in range(n):                                       # points spread over the triangle
            for j in range(n - i):
                x, y = (i + 1 / 3.) / n, (j + 1 / 3.) / n
                pts.append(t[0] + (t[1] - t[0]) * x + (t[2] - t[0]) * y)
        for p in pts:
            out.append((p + f.normal * .03, f.normal.copy(), a * e * lum / len(pts), warm))
    return out


def cut_near_lamps(bm, lamps, cell):
    """Light is kept at the corners of the faces, so big faces near a lamp are cut up."""
    for _ in range(6):
        long = []
        for e in bm.edges:
            ln = e.calc_length()
            if ln <= cell:
                continue
            m = (e.verts[0].co + e.verts[1].co) / 2
            if min((m - p).length for p, n, w, q in lamps) < 2.0 + 4.0 * cell + ln * .5:
                long.append(e)
        if not long:
            break
        bmesh.ops.subdivide_edges(bm, edges=long, cuts=1)
        bmesh.ops.triangulate(bm, faces=[f for f in bm.faces if len(f.verts) > 3])
    bm.normal_update()


def bake_lamps(bm, lamps, surf, layer):
    tree = BVHTree.FromBMesh(bm, epsilon=0.0)
    cache = {}
    for f in bm.faces:
        if f.loops[0][surf].uv.y >= 5:
            continue
        n = f.normal
        c = f.calc_center_median()
        for l in f.loops:
            p = l.vert.co.lerp(c, 0.05) + n * 0.012
            k = (round(p.x, 2), round(p.y, 2), round(p.z, 2), round(n.x, 1), round(n.y, 1), round(n.z, 1))
            v = cache.get(k)
            if v is None:
                E = W = 0.0
                for q, m, w, warm in lamps:
                    d = q - p
                    r2 = d.length_squared
                    if w / r2 < 0.0025:
                        continue
                    r = math.sqrt(r2)
                    d /= r
                    a, b = n.dot(d), -m.dot(d)
                    if a <= 0.02 or b <= 0.0:
                        continue
                    g = w * a * b / max(r2, .09)
                    if g < 0.0008 or tree.ray_cast(p, d, r - .05)[0] is not None:
                        continue
                    E += g
                    W += g * warm
                v = cache[k] = (min(E / math.pi, 8.0), W / E if E > 0 else .5)
            l[layer].uv = v


def tris(ob):
    return sum(len(p.vertices) - 2 for p in ob.data.polygons)


def export(out, name, build, lods=3, **kw):
    """Builds name and its LODs with build(Kit) and writes FBX files."""
    os.makedirs(out, exist_ok=True)
    rep = []
    for lod in range(lods):
        C.reset_scene()
        k = Kit(name, lod)
        build(k)
        objs = k.finish(**kw)
        rep.append(tris(objs[0]))
        mn, mx = C.bounds([objs[0]])
        C.export_ue_fbx(os.path.join(out, objs[0].name + ".fbx"), objs)
        if lod == 0:
            box = [round(v, 2) for v in mn], [round(v, 2) for v in mx]
    print("KIT %-26s tris %s box %s" % (name, rep, box))


# ------------------------------------------------------------------------------------------------ preview

def preview(builders, path, cam, look, lens=40, res=(1600, 900), lod=0, sun=0.15, grid=None):
    """Renders pieces side by side with the material's own logic (paint x art x AO, glow)."""
    C.reset_scene()
    x = 0.0
    for name, fn, kw, pos in builders:
        k = Kit(name, lod)
        fn(k)
        ob = k.finish(**kw)[0]
        ob.rotation_euler = (0, 0, math.radians(pos[3])) if len(pos) > 3 else (0, 0, 0)
        ob.location = pos[:3]
    img0 = bpy.data.images.load(os.path.join(KITDIR, "T_City_PropArt.png"))
    for m in bpy.data.materials:
        m.use_nodes = True
        nt = m.node_tree
        nt.nodes.clear()
        N, L = nt.nodes.new, nt.links.new
        out, bsdf = N("ShaderNodeOutputMaterial"), N("ShaderNodeBsdfPrincipled")
        L(bsdf.outputs[0], out.inputs[0])
        t, uv0, uv1, vc = N("ShaderNodeTexImage"), N("ShaderNodeUVMap"), N("ShaderNodeUVMap"), N("ShaderNodeVertexColor")
        uv0.uv_map, uv1.uv_map, vc.layer_name = "UVMap", "Surf", "Col"
        own = os.path.join(KITDIR, "..", "HarborRoof", "T_" + m.name[2:] + "_BC.png")
        t.image = bpy.data.images.load(own) if os.path.exists(own) else img0
        L(uv0.outputs[0], t.inputs[0])
        mix, mul = N("ShaderNodeMix"), N("ShaderNodeMix")
        mix.data_type = mul.data_type = 'RGBA'
        mul.blend_type = 'MULTIPLY'
        ci = lambda n, i: [s for s in n.inputs if s.type == 'RGBA'][i]
        co = lambda n: [s for s in n.outputs if s.type == 'RGBA'][0]
        L(t.outputs[1], mix.inputs[0])
        ci(mix, 0).default_value = (1, 1, 1, 1)
        L(vc.outputs[0], ci(mix, 1))
        mul.inputs[0].default_value = 1.0
        L(co(mix), ci(mul, 0)); L(t.outputs[0], ci(mul, 1))
        ao = N("ShaderNodeMix"); ao.data_type = 'RGBA'; ao.blend_type = 'MULTIPLY'; ao.inputs[0].default_value = 1.0
        L(co(mul), ci(ao, 0)); L(vc.outputs[1], ci(ao, 1))
        L(co(ao), bsdf.inputs["Base Color"])
        sep, mm, mt = N("ShaderNodeSeparateXYZ"), N("ShaderNodeMath"), N("ShaderNodeMath")
        L(uv1.outputs[0], sep.inputs[0])
        mt.operation = 'GREATER_THAN'; mt.inputs[1].default_value = 1.5
        L(sep.outputs[0], mt.inputs[0]); L(mt.outputs[0], bsdf.inputs["Metallic"])
        mm.operation = 'MODULO'; mm.inputs[1].default_value = 2.0
        L(sep.outputs[0], mm.inputs[0]); L(mm.outputs[0], bsdf.inputs["Roughness"])
        uv2, sp2, add = N("ShaderNodeUVMap"), N("ShaderNodeSeparateXYZ"), N("ShaderNodeMath")
        uv2.uv_map = "Lamp"
        L(uv2.outputs[0], sp2.inputs[0]); L(sep.outputs[1], add.inputs[0]); L(sp2.outputs[0], add.inputs[1])
        L(co(mul), bsdf.inputs["Emission Color"]); L(add.outputs[0], bsdf.inputs["Emission Strength"])
    sc = bpy.context.scene
    cd = bpy.data.cameras.new("c"); cd.lens = lens
    co_ = bpy.data.objects.new("c", cd); sc.collection.objects.link(co_)
    co_.location = cam
    co_.rotation_euler = (Vector(look) - Vector(cam)).to_track_quat('-Z', 'Y').to_euler()
    sc.camera = co_
    s = bpy.data.lights.new("s", 'SUN'); s.energy = sun; s.angle = .3
    so = bpy.data.objects.new("s", s); so.rotation_euler = (.7, .25, .4); sc.collection.objects.link(so)
    w = bpy.data.worlds.new("w"); sc.world = w; w.use_nodes = True
    next(n for n in w.node_tree.nodes if n.type == "BACKGROUND").inputs[0].default_value = (.05, .055, .07, 1)
    bpy.ops.mesh.primitive_plane_add(size=300, location=(0, 0, -.005))
    g = bpy.data.materials.new("g"); g.use_nodes = True
    next(n for n in g.node_tree.nodes if n.type == "BSDF_PRINCIPLED").inputs["Base Color"].default_value = (.05, .05, .055, 1)
    bpy.context.object.data.materials.append(g)
    for e in ('BLENDER_EEVEE_NEXT', 'BLENDER_EEVEE'):
        try:
            sc.render.engine = e
            break
        except TypeError:
            pass
    sc.render.resolution_x, sc.render.resolution_y = res
    sc.render.filepath = path
    sc.view_settings.view_transform = 'AgX'
    bpy.ops.render.render(write_still=True)
