"""Builds the civilian traffic meshes (three levels of detail each), their wheels and their baked ambient occlusion.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python build_cars.py -- [Sedan ...] [--no-ao]

Every hull is a box with rounded edges that is cut into a grid and then bent on to the curves of traffic_spec.py, so the sides are
smooth, the wheel arches are real circles and each level of detail is the same shape with fewer cuts. Normals come from the hull
before the arches are cut. Output (cm, UE axes): meshes/SM_Traffic_<Name>_LOD<n>.fbx, _Wrecked.fbx, _Wheel.fbx, ao/<Name>.png
"""
import sys
sys.dont_write_bytecode = True
import bpy, bmesh, math, os, random
import numpy as np
from mathutils import Vector, Matrix, noise
from mathutils.bvhtree import BVHTree
from mathutils.interpolate import poly_3d_calc
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import traffic_spec as TS
from traffic_spec import ss, lerp

MESH, AO = os.path.join(HERE, "meshes"), os.path.join(HERE, "ao")
os.makedirs(MESH, exist_ok=True)
os.makedirs(AO, exist_ok=True)
MAT = "M_TrafficBody"
PROUD = 0.0       # cm added under the lettering of a wrecked truck: its long flat sides bend further than the letters' grid follows
BARE = False      # occlusion is baked without the lettering: under it the panel came out black


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.scene.unit_settings.scale_length = 0.01


# ------------------------------------------------------------------------------------------------ mesh soup

class Soup(object):
    """Faces with their own corner normals and UVs."""

    def __init__(self):
        self.co, self.faces, self.nrm, self.uv, self.mat = [], [], [], [], []

    def add(self, pts, nrm, uv, mat=MAT):
        n = len(self.co)
        self.co += [tuple(p) for p in pts]
        self.faces.append(tuple(range(n, n + len(pts))))
        self.nrm += [tuple(q) for q in nrm]
        self.uv += [tuple(q) for q in uv]
        self.mat.append(mat)

    def bm(self, bm, nf, uvf, mat=MAT):
        lay = bm.faces.layers.int.get("cls")
        if lay is not None and uvf.__code__.co_argcount == 3:
            u3 = uvf
            uvf = lambda f, l: u3(f, l, lay)
        for f in bm.faces:
            pts = [l.vert.co.copy() for l in f.loops]
            self.add(pts, [nf(f, l) for l in f.loops], [uvf(f, l) for l in f.loops], mat)

    def object(self, name):
        me = bpy.data.meshes.new(name)
        me.from_pydata(self.co, [], self.faces)
        slots = []
        for m in self.mat:
            if m not in slots:
                slots.append(m)
        for m in slots:
            me.materials.append(bpy.data.materials.get(m) or bpy.data.materials.new(m))
        me.polygons.foreach_set("material_index", [slots.index(m) for m in self.mat])
        me.polygons.foreach_set("use_smooth", [True] * len(self.faces))
        layer = me.uv_layers.new(name="UVMap")
        layer.data.foreach_set("uv", [c for t in self.uv for c in t])
        me.update()
        me.normals_split_custom_set([tuple(Vector(n).normalized()) for n in self.nrm])
        # weld what shares position, normal and UV: the importer does the same, this only keeps the file small
        ob = bpy.data.objects.new(name, me)
        bpy.context.scene.collection.objects.link(ob)
        return ob

    def tris(self):
        return sum(len(f) - 2 for f in self.faces)


def export(ob, name):
    bpy.ops.object.select_all(action="DESELECT")
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.export_scene.fbx(filepath=os.path.join(MESH, name + ".fbx"), use_selection=True, apply_unit_scale=True,
                             apply_scale_options="FBX_SCALE_NONE", axis_forward="-Z", axis_up="Y", object_types={"MESH"},
                             mesh_smooth_type="FACE", use_tspace=True, add_leaf_bones=False, bake_anim=False, path_mode="STRIP",
                             embed_textures=False)


# ------------------------------------------------------------------------------------------------ rounded grid box

def round_box(lo, hi, r_corner, r_top, r_nose, r_bot, segs, cuts):
    """Box lo..hi; r_corner: upright edges, r_top: along the length on top, r_nose: across the top at both ends, r_bot: all below."""
    bm = bmesh.new()
    vs = {}
    for i in (0, 1):
        for j in (0, 1):
            for k in (0, 1):
                vs[i, j, k] = bm.verts.new(((lo, hi)[i][0], (lo, hi)[j][1], (lo, hi)[k][2]))
    for f in (((0, 0, 0), (0, 1, 0), (1, 1, 0), (1, 0, 0)), ((0, 0, 1), (1, 0, 1), (1, 1, 1), (0, 1, 1)),
              ((0, 0, 0), (1, 0, 0), (1, 0, 1), (0, 0, 1)), ((0, 1, 0), (0, 1, 1), (1, 1, 1), (1, 1, 0)),
              ((0, 0, 0), (0, 0, 1), (0, 1, 1), (0, 1, 0)), ((1, 0, 0), (1, 1, 0), (1, 1, 1), (1, 0, 1))):
        bm.faces.new([vs[q] for q in f])
    wl = bm.edges.layers.float.new("bevel_weight_edge")
    big = max(r_corner, r_top, r_nose, r_bot)
    if segs > 0:
        for e in bm.edges:
            a, b = e.verts
            d = b.co - a.co
            z = 0.5 * (a.co.z + b.co.z)
            if abs(d.z) > 1:
                r = r_corner
            elif z < 0.5 * (lo[2] + hi[2]):
                r = r_bot
            else:
                r = r_top if abs(d.x) > 1 else r_nose
            e[wl] = r / big
        me = bpy.data.meshes.new("t")
        bm.to_mesh(me)
        bm.free()
        ob = bpy.data.objects.new("t", me)
        bpy.context.scene.collection.objects.link(ob)
        m = ob.modifiers.new("b", "BEVEL")
        m.width, m.segments, m.limit_method, m.use_clamp_overlap = big, segs, "WEIGHT", False
        dg = bpy.context.evaluated_depsgraph_get()
        bm = bmesh.new()
        bm.from_mesh(ob.evaluated_get(dg).to_mesh())
        bpy.data.objects.remove(ob)
    for ax, vals in enumerate(cuts):
        no = [0, 0, 0]
        no[ax] = 1
        for c in vals:
            co = [0, 0, 0]
            co[ax] = c
            bmesh.ops.bisect_plane(bm, geom=bm.verts[:] + bm.edges[:] + bm.faces[:], plane_co=co, plane_no=no, dist=0.02)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    # which drawing a face belongs to is decided on the plain box, so the seam between two drawings is a straight line
    lay = bm.faces.layers.int.new("cls")
    for f in bm.faces:
        n = f.normal
        ax = max(range(3), key=lambda i: (abs(n[i]), i == 1))
        f[lay] = {0: 1 if n.x > 0 else 2, 1: 3, 2: 4 if n.z > 0 else 5}[ax]
    return bm


class Hull(object):
    """A bent box: keeps its uncut mesh for normals and for finding its surface."""

    def __init__(self, bm, fn):
        for v in bm.verts:
            v.co = Vector(fn(*v.co))
        bm.normal_update()
        self.bm = bm
        self.freeze()

    def freeze(self):
        self.bm.verts.ensure_lookup_table()
        self.bm.faces.ensure_lookup_table()
        self.co = [v.co.copy() for v in self.bm.verts]
        # area weighted normals, so the flat panels stay flat and the rounding does the turning
        nv = [Vector() for _ in self.co]
        for f in self.bm.faces:
            a = f.calc_area()
            for l in f.loops:
                nv[l.vert.index] += f.normal * a * l.calc_angle()
        self.nv = [n.normalized() for n in nv]
        self.fv = [[v.index for v in f.verts] for f in self.bm.faces]
        self.bvh = BVHTree.FromPolygons(self.co, self.fv)

    def normal(self, p):
        hit, n, i, d = self.bvh.find_nearest(p)
        w = poly_3d_calc([self.co[k] for k in self.fv[i]], hit)
        r = Vector()
        for k, q in zip(self.fv[i], w):
            r += self.nv[k] * q
        return r.normalized() if r.length > 1e-6 else n

    def side_y(self, x, z):
        hit, n, i, d = self.bvh.ray_cast(Vector((x, 400, z)), Vector((0, -1, 0)))
        return hit.y if hit else 0.0

    def top_z(self, x, y):
        hit, n, i, d = self.bvh.ray_cast(Vector((x, y, 500)), Vector((0, 0, -1)))
        return hit.z if hit else 0.0

    def cut_arches(self, wheels, ra, hz, depth, segs):
        """Round pockets for the wheels, open at the bottom. Returns nothing; the mesh is replaced."""
        me = bpy.data.meshes.new("h")
        self.bm.to_mesh(me)
        ob = bpy.data.objects.new("h", me)
        bpy.context.scene.collection.objects.link(ob)
        cb = bmesh.new()
        for x in wheels:
            for s in (-1, 1):
                m = Matrix.Translation((x, s * (400 + depth) / 2.0, hz)) @ Matrix.Rotation(math.pi / 2, 4, "X")
                g = bmesh.ops.create_cone(cb, cap_ends=True, segments=segs, radius1=ra, radius2=ra, depth=400 - depth, matrix=m)
                # square off below the hub so the sill is cut straight down
                for v in g["verts"]:
                    if v.co.z < hz - 0.2 * ra:
                        v.co.z = hz - 120.0
                        v.co.x = x + math.copysign(ra * 0.99, v.co.x - x) if abs(v.co.x - x) > ra * 0.05 else x
        cm = bpy.data.meshes.new("c")
        cb.to_mesh(cm)
        co = bpy.data.objects.new("c", cm)
        bpy.context.scene.collection.objects.link(co)
        md = ob.modifiers.new("b", "BOOLEAN")
        md.operation, md.solver, md.object = "DIFFERENCE", "EXACT", co
        dg = bpy.context.evaluated_depsgraph_get()
        out = bmesh.new()
        out.from_mesh(ob.evaluated_get(dg).to_mesh())
        bpy.data.objects.remove(ob)
        bpy.data.objects.remove(co)
        out.normal_update()
        self.bm = out


def fan(bm):
    bmesh.ops.triangulate(bm, faces=[f for f in bm.faces if len(f.verts) > 4])


# ------------------------------------------------------------------------------------------------ parts

def part_box(soup, V, c, size, uv, r=1.5, segs=2, rot=None):
    h = Vector(size) / 2
    bm = round_box(-h, h, r, r, r, r, segs, ((), (), ()))
    M = Matrix.Translation(c) @ (rot.to_4x4() if rot else Matrix.Identity(4))
    for v in bm.verts:
        v.co = M @ v.co
    bm.normal_update()
    H = Hull(bm, lambda x, y, z: (x, y, z))
    soup.bm(H.bm, lambda f, l: H.nv[l.vert.index] if segs else f.normal, uv)
    bm.free()


def part_tube(soup, a, b, r, uv, n=10, cap=True):
    a, b = Vector(a), Vector(b)
    t = (b - a).normalized()
    u = t.orthogonal().normalized()
    w = t.cross(u)
    ring = [(math.cos(2 * math.pi * i / n), math.sin(2 * math.pi * i / n)) for i in range(n)]
    d = [u * c + w * s for c, s in ring]
    for i in range(n):
        j = (i + 1) % n
        soup.add([a + d[i] * r, a + d[j] * r, b + d[j] * r, b + d[i] * r], [d[i], d[j], d[j], d[i]], [uv] * 4)
    if cap:
        soup.add([b + q * r for q in d], [t] * n, [uv] * n)
        soup.add([a + q * r for q in d[::-1]], [-t] * n, [uv] * n)


def arch_lips(soup, V, H, wheels, ra, hz, segs, wide, uv, proud=1.3, back=7.0):
    """The rolled edge of a wing: proud of the body, blended into it outside, returning inwards behind the edge."""
    for x0 in wheels:
        for s in (1, -1):
            rows = []
            a0 = math.asin(max(-0.95, (max(V.zsill(x0 - ra), V.zsill(x0), V.zsill(x0 + ra)) + 1.5 - hz) / (ra + 1)))
            for i in range(segs + 1):
                a = lerp(a0, math.pi - a0, i / segs)
                d = Vector((math.cos(a), 0, math.sin(a)))
                row = []
                for r, off in ((ra - 0.3, -back), (ra - 0.3, proud * 0.6), (ra + 1.0, proud), (ra + wide * 0.75, proud * 0.75), (ra + wide, 0.15)):
                    p = Vector((x0, 0, hz)) + d * r
                    y = H.side_y(p.x, max(p.z, V.zsill(p.x) + 3.0))
                    row.append((Vector((p.x, y + off, p.z)), d))
                rows.append(row)
            for i in range(segs):
                for k in range(4):
                    q = [rows[i][k], rows[i + 1][k], rows[i + 1][k + 1], rows[i][k + 1]]
                    ns = []
                    for p, d in q:
                        n = {0: -d, 1: Vector((0, 1, 0)) * 0.8 - d * 0.35, 2: Vector((0, 1, 0)), 3: Vector((0, 1, 0)) + d * 0.35}[k]
                        ns.append(n)
                    if k == 3:
                        ns = [ns[0], ns[1], H.normal(q[2][0]), H.normal(q[3][0])]
                    pts = [p.copy() for p, d in q]
                    if s < 0:
                        for p in pts:
                            p.y *= -1
                        ns = [Vector((n.x, -n.y, n.z)) for n in ns]
                    fn = (pts[1] - pts[0]).cross(pts[2] - pts[0])
                    if fn.dot(sum(ns, Vector())) < 0:
                        pts, ns = pts[::-1], ns[::-1]
                    soup.add(pts, ns, [V.swatch("liner") if k == 0 else uv(p) for p in pts])


def decal_quad(soup, V, H, x0, x1, z0, z1, rect, nx=6, nz=2, off=0.5):
    """Lettering for both flanks, drawn once: rect in the decal view (cm), reads the right way on either side. The grid has to be fine
    enough to follow the panel: where the panel bulges through, the livery is cut off along flat facets."""
    if BARE:
        return
    dv = V.views["decal"]
    for s in (1, -1):
        g = {}
        for i in range(nx + 1):
            for k in range(nz + 1):
                x, z = lerp(x0, x1, i / nx), lerp(z0, z1, k / nz)
                y = H.side_y(x, z)
                n = H.normal(Vector((x, y, z)))
                p = Vector((x, y, z)) + n * (off + PROUD)
                t = i / nx
                u = lerp(rect[0], rect[1], (1 - t) if s > 0 else t)       # seen from the left the nose points left
                px, py = dv.px(u, lerp(rect[2], rect[3], k / nz))
                g[i, k] = (Vector((p.x, p.y * s, p.z)), Vector((n.x, n.y * s, n.z)), (px / TS.ATLAS, 1 - py / TS.ATLAS))
        for i in range(nx):
            for k in range(nz):
                q = [g[i, k], g[i + 1, k], g[i + 1, k + 1], g[i, k + 1]]
                fn = (q[1][0] - q[0][0]).cross(q[2][0] - q[0][0])
                if fn.dot(q[0][1]) < 0:
                    q = q[::-1]
                soup.add([a[0] for a in q], [a[1] for a in q], [a[2] for a in q])


# ------------------------------------------------------------------------------------------------ vehicles

def spread(a, b, n):
    return [lerp(a, b, i / n) for i in range(1, n)]


def end_uv(V, side, front, rear, top, wide=0.55):
    """Picks the drawing by the way the face looks."""
    def f(face, loop, lay):
        c, p = face[lay], loop.vert.co
        if c == 5:
            return V.swatch("under")
        return V.views[{3: side, 1: front, 2: rear}.get(c, top)].uv(p)
    return f


def car_hulls(V, lod):
    L = V.lf + V.lr
    seg = (4, 2, 1)[lod]
    hx = V.hubx
    ra = V.wheel_r + V.arch
    xs = sorted(set([round(q, 1) for q in ([-V.lr + 30, -V.lr + 55, hx[1] - ra - 8, hx[1] - ra * .6, hx[1], hx[1] + ra * .6, hx[1] + ra + 8]
                + spread(hx[1] + ra + 8, hx[0] - ra - 8, 6) + [hx[0] - ra - 8, hx[0] - ra * .6, hx[0], hx[0] + ra * .6, hx[0] + ra + 8, V.lf - 45, V.lf - 26])]))
    if lod == 1:
        xs = xs[::2]
    if lod == 2:
        xs = xs[2::5]
    zs = {0: (8, 18, 34, 50, 60, 64, 70, 80, 90), 1: (18, 46, 62, 66, 84), 2: (62,)}[lod]      # in the nominal box 0..100
    ys = {0: (-60, -30, 0, 30, 60), 1: (-45, 0, 45), 2: ()}[lod]
    bm = round_box((-V.lr, -V.half, 0), (V.lf, V.half, 100), 13, 5.5, 5, 6, seg, (xs, ys, zs))

    def bend(x, y, z):
        b = y / V.half
        h = z / 100.0
        zt, zb = V.ztop(x), V.zsill(x)
        zz = zb + h * (zt - zb) - V.crown * b * b * ss((h - 0.75) / 0.25)
        # ends: the fascia profile, then the plan curve of the bumper
        ef = ss((x - (V.lf - 60)) / 60.0)
        er = ss((-V.lr + 50 - x) / 50.0)
        xx = x + ef * (V.nose(zz) - V.plan_f * abs(b) ** 2.6) + er * (V.tail(zz) + V.plan_r * abs(b) ** 3)
        # flank: tucked sill, a soft bulge, the shoulder line, tumble above it
        f = 1.0 - 0.055 * (1 - ss(h / 0.32)) - 0.045 * ss((h - 0.66) / 0.34) ** 1.4 + 0.012 * math.exp(-((h - 0.62) / 0.045) ** 2)
        yy = y * f
        # hips over the wheels
        for wx in V.hubx:
            yy += b * abs(b) * 2.4 * math.exp(-((x - wx) / (ra * 1.15)) ** 2) * (0.35 + 0.65 * ss(h / 0.5)) * (1 - 0.5 * ss((h - 0.8) / 0.2))
        # hood: two soft ribs
        if x > 95:
            zz += ss((h - 0.9) / 0.1) * 1.1 * math.exp(-((abs(b) - 0.62) / 0.10) ** 2) * ss((V.lf - 20 - x) / 40.0)
        return xx, yy, zz
    body = Hull(bm, bend)

    # greenhouse: a box whose ends are the screens
    z0, z1 = V.gh_z - 6, 100.0
    gz = {0: (15, 30, 50, 70, 85), 1: (30, 65), 2: ()}[lod]
    gx = {0: (12, 25, 40, 55, 70, 85), 1: (30, 65), 2: ()}[lod]
    gy = {0: (-55, -28, 0, 28, 55), 1: (-40, 0, 40), 2: ()}[lod]
    gm = round_box((0, -V.gh_base, 0), (100, V.gh_base, 100), 8.5, 9, 5, 1, seg, (gx, gy, gz))

    def cabin(x, y, z):
        b = y / V.gh_base
        h = z / 100.0
        zz = z0 + h * (V.gh_ztop - z0)
        xf, xr = V.ws(min(zz, V.gh_ztop - 1)), V.rw(min(zz, V.gh_ztop - 1))
        t = x / 100.0
        xx = lerp(xr, xf, t)
        xx += -9.0 * b * b * ss((t - 0.55) / 0.45) + 7.0 * b * b * ss((0.4 - t) / 0.4)
        zr = V.roof(xx)
        zz = z0 + h * (zr - z0) - 3.4 * b * b * ss((h - 0.8) / 0.2)
        hh = (zz - z0) / (V.gh_ztop - z0)
        w = lerp(V.gh_base, V.gh_top, hh ** 1.35)
        w *= 1.0 - 0.05 * ss((t - 0.6) / 0.4) - 0.07 * ss((0.35 - t) / 0.35)      # narrower at both ends in plan
        return xx, b * w, zz
    cab = Hull(gm, cabin)
    return body, cab, ra


def build_car(V, lod):
    S = Soup()
    body, cab, ra = car_hulls(V, lod)
    body.cut_arches(V.hubx, ra, V.wheel_r, V.half - 27.0, (48, 26, 14)[lod])
    fan(body.bm)
    pick = end_uv(V, "side", "front", "rear", "top")
    hz = V.wheel_r

    def in_pocket(f):
        c = f.calc_center_median()
        r = min(math.hypot(c.x - x, c.z - hz) for x in V.hubx)
        return r < ra * 1.02 and abs(c.y) > V.half - 32 and (abs(f.normal.y) < 0.35 or abs(c.y) < V.half - 26) and c.z > 14 and f.normal.z < 0.5

    pocket = {f.index: in_pocket(f) for f in body.bm.faces}
    S.bm(body.bm, lambda f, l: f.normal if pocket[f.index] else body.normal(l.vert.co),
         lambda f, l, y: V.swatch("liner") if pocket[f.index] else pick(f, l, y))
    gp = end_uv(V, "gside", "gfront", "grear", "roof", 0.6)
    for f in list(cab.bm.faces):
        if f.calc_center_median().z < V.gh_z - 4:
            cab.bm.faces.remove(f)
    S.bm(cab.bm, lambda f, l: cab.nv[l.vert.index], gp)
    if lod < 2:
        arch_lips(S, V, body, V.hubx, ra, hz, (28, 12)[lod], 5.0 if not V.cladding else 6.5, lambda p: V.views["side"].uv(p),
                  proud=1.5 if V.cladding else 1.1)
    side = lambda f, l: V.views["side"].uv(l.vert.co)
    trim = lambda f, l: V.swatch("trim")
    paint = lambda f, l: V.swatch("paint")
    # mirrors: a shell on a short arm, mirror glass at the back
    if lod < 2:
        mx = V.ws(V.gh_z + 6) - 15.0
        for s in (1, -1):
            my = cab.side_y(mx, V.gh_z + 12) + 21.0

            def mirror_uv(f, l):
                return V.swatch("chrome") if f.normal.x < -0.8 else (V.swatch("trim") if f.normal.z < -0.6 else V.swatch("paint"))
            part_box(S, V, (mx, s * my, V.gh_z + 14), (9.5, 19.0, 12.5), mirror_uv, r=3.4, segs=3 if lod == 0 else 1, rot=Matrix.Rotation(-s * 0.12, 3, "Z"))
            part_box(S, V, (mx + 1, s * (my - 14.5), V.gh_z + 9.5), (4.5, 21, 3.0), trim, r=1.0, segs=1)
    # plates stand proud of the bumpers
    fz, rz = 36.0, (52.0 if V.name != "Hatchback" else 62.0)
    fx = V.lf + V.nose(fz) + 0.3
    rx = -V.lr + V.tail(rz) - 0.3
    fr, rr = V.views["front"], V.views["rear"]
    if lod < 2:
        part_box(S, V, (fx, 0, fz), (1.6, 46, 10.5), lambda f, l: fr.uv(l.vert.co) if f.normal.x > 0.5 else V.swatch("trim"), r=0.5, segs=1)
        part_box(S, V, (rx, 0, rz), (1.6, 46, 10.5), lambda f, l: rr.uv(l.vert.co) if f.normal.x < -0.5 else V.swatch("trim"), r=0.5, segs=1)
    if lod == 0:
        # door handles: bow grips that throw a shadow
        for x in (V.doors[1] + 13.0, V.doors[2] + 14.0):
            z = V.ztop(x) - 17.0
            y = body.side_y(x, z)
            for s in (1, -1):
                part_box(S, V, (x, s * (y + 0.9), z), (18, 2.6, 2.6), paint if not V.cladding else trim, r=0.9, segs=2)
        # shark fin and wipers
        xa = V.roof.p[1][0] + 16
        part_box(S, V, (xa, 0, cab.top_z(xa, 0) + 1.6), (13, 2.6, 4.6), paint, r=1.2, segs=2, rot=Matrix.Rotation(0.18, 3, "Y"))
        for y0, y1 in ((46, -8), (2, -52)):
            z0 = V.gh_z + 3
            part_tube(S, (V.ws(z0) - 7.5 * (y0 / 80.0) ** 2 + 1.6, y0, z0 + 2.0), (V.ws(z0 + 6) - 7.5 * (y1 / 80.0) ** 2 + 1.6, y1, z0 + 7.0), 0.7, V.swatch("rubber"), n=5)
        # tail pipe
        part_tube(S, (-V.lr + 26, 52, 25.5), (-V.lr + 7.5, 52, 25.0), 3.4, V.swatch("chrome"), n=12)
    if V.spoiler == "roof" and lod < 2:
        x0 = V.rw(V.gh_ztop - 6)
        part_box(S, V, (x0 - 8, 0, cab.top_z(x0 + 5, 0) + 0.2), (34, 106, 3.4), paint, r=1.6, segs=2 if lod == 0 else 1, rot=Matrix.Rotation(-0.10, 3, "Y"))
    if V.spoiler == "deck" and lod < 2:
        part_box(S, V, (-V.lr + 15, 0, V.ztop(-V.lr + 16) + 3.0), (15, 150, 3.4), paint, r=1.5, segs=2 if lod == 0 else 1, rot=Matrix.Rotation(0.16, 3, "Y"))
    dv = V.views["decal"]
    if V.sign == "taxi":
        zc = V.roof(-22)

        def sign_uv(f, l):
            c = l.vert.co
            if abs(f.normal.x) > 0.7:
                u = lerp(0, 60, 0.5 + 0.5 * c.y / 27.0 * (1 if f.normal.x > 0 else -1))
                px, py = dv.px(u, lerp(0, 14, (c.z - zc) / 13.0))
                return px / TS.ATLAS, 1 - py / TS.ATLAS
            return V.swatch("amber") if abs(f.normal.y) < 0.7 and f.normal.z > 0.5 else V.swatch("trim")
        part_box(S, V, (-22, 0, zc + 6.5), (15, 54, 13), sign_uv, r=2.2 if lod < 2 else 0.1, segs=(3, 1, 0)[lod])
    if V.bar == "patrol":
        zc = V.roof(-22) + 1.0

        def bar_uv(f, l):
            c = l.vert.co
            px, py = dv.px(lerp(70, 180, 0.5 + 0.5 * c.y / 56.0), 4.0 if f.normal.z > -0.5 else 12.0)
            return px / TS.ATLAS, 1 - py / TS.ATLAS
        part_box(S, V, (-22, 0, zc + 5.0), (19, 112, 8.0), bar_uv, r=2.8 if lod < 2 else 0.1, segs=(3, 1, 0)[lod])
        if lod < 2:
            part_box(S, V, (-22, 0, zc + 0.6), (13, 96, 2.0), trim, r=0.5, segs=1)
            for s in (1, -1):         # push bar
                part_tube(S, (V.lf - 2, s * 26, 24), (V.lf + 3.5, s * 24, 62), 2.0, V.swatch("trim"), n=8)
            for z in (30, 48, 60):
                part_tube(S, (V.lf + 2.6, 32 - z * 0.05, z), (V.lf + 2.6, -32 + z * 0.05, z), 1.8, V.swatch("trim"), n=8)
    if V.name in ("Taxi", "Police") and lod < 2:
        decal_quad(S, V, body, -92, 58, 47, 77, (0, 150, 18, 48), nx=(14, 12, 6)[lod], nz=(5, 4, 2)[lod], off=(0.5, 0.6, 1.0)[lod])
    return S


def boxy_hull(V, lod, xs, ys, zs, z_of, half, r, seg):
    """Van, bus and truck cab: nominal box (x 0..1 between the rear and front profile, z 0..100)."""
    bm = round_box((0, -half, 0), (100, half, 100), r[0], r[1], r[2], r[3], seg, (xs, ys, zs))

    def f(x, y, z):
        b, t, h = y / half, x / 100.0, z / 100.0
        zz = z_of(0.0, h, b)
        xf, xr = V.xf(zz), V.xr(zz) if hasattr(V, "xr") else V.cab[0]
        xx = lerp(xr, xf, t)
        zz = z_of(xx, h, b)
        xf = V.xf(zz)
        xx = lerp(xr, xf, t) - V.plan_f * abs(b) ** 2.8 * ss((t - 0.7) / 0.3) + V.plan_r * abs(b) ** 3 * ss((0.2 - t) / 0.2)
        top = getattr(V, "top_half", half * 0.93)
        w = lerp(half, top, ss((zz - V.zmid) / (V.zhigh - V.zmid)) ** 1.2) * (1 - 0.02 * (1 - ss(h / 0.12)))
        return xx, b * w, zz
    return Hull(bm, f)


def wheel_pockets(S, V, H, ra, segs, depth, pick):
    H.cut_arches(V.hubx if V.kind != "truck" else V.hubx[:1], ra, V.wheel_r, V.half - depth, segs)
    fan(H.bm)
    hz = V.wheel_r

    def pocket(f):
        c = f.calc_center_median()
        r = min(math.hypot(c.x - x, c.z - hz) for x in V.hubx)
        return r < ra * 1.02 and (abs(f.normal.y) < 0.35 or abs(c.y) < V.half - depth + 1) and f.normal.z < 0.5 and c.z > 20 and abs(c.y) > V.half - depth - 4
    P = {f.index: pocket(f) for f in H.bm.faces}
    S.bm(H.bm, lambda f, l: f.normal if P[f.index] else H.normal(l.vert.co), lambda f, l, y: V.swatch("liner") if P[f.index] else pick(f, l, y))


def big_mirror(S, V, x, y, z, w, d, h, lod):
    uv = lambda f, l: V.swatch("chrome") if f.normal.x < -0.8 else V.swatch("trim")
    for s in (1, -1):
        part_box(S, V, (x, s * y, z), (d, w, h), uv, r=3, segs=2 if lod == 0 else 1)
        part_tube(S, (x - 4, s * (y - w * 0.4), z + h * 0.3), (x - 14, s * (V.half - 6), z + h * 0.35), 1.6, V.swatch("trim"), n=6)


def build_van(V, lod):
    S = Soup()
    V.zmid, V.zhigh = 110.0, 236.0
    seg = (4, 2, 1)[lod]
    xs = {0: spread(0, 100, 14), 1: spread(0, 100, 6), 2: ()}[lod]
    ys = {0: (-66, -33, 0, 33, 66), 1: (-50, 0, 50), 2: ()}[lod]
    zs = {0: (8, 16, 24, 30, 34, 38, 42, 48, 58, 70, 80, 90), 1: (16, 32, 40, 58, 82), 2: (32, 41)}[lod]
    zof = lambda x, h, b: lerp(V.zsill(x), V.zroof(x) - 5.0 * b * b, h)
    H = boxy_hull(V, lod, xs, ys, zs, zof, V.half, (2.2, 7.0, 4.0, 4.0), seg)
    ra = V.wheel_r + V.arch
    pick = end_uv(V, "side", "front", "rear", "top", 0.6)

    pk = pick                                              # bonnet and screen are one face of the box, drawn from the front
    wheel_pockets(S, V, H, ra, (44, 24, 14)[lod], 30.0, pk)
    if lod < 2:
        arch_lips(S, V, H, V.hubx, ra, V.wheel_r, (24, 12)[lod], 6.0, lambda p: V.views["side"].uv(p), proud=1.6)
        big_mirror(S, V, 122, V.half + 10, 132, 15, 10, 25, lod)
        trim = lambda f, l: V.swatch("trim")
        part_box(S, V, (-V.lr + 2, 0, 40), (13, 178, 9), trim, r=2, segs=2 if lod == 0 else 1)
        rr = V.views["rear"]
        fr = V.views["front"]
        part_box(S, V, (V.xf(46) + 0.6, 0, 46), (1.6, 46, 10.5), lambda f, l: fr.uv(l.vert.co) if f.normal.x > 0.5 else V.swatch("trim"), r=0.5, segs=1)
        for s in (1, -1):
            part_box(S, V, (-10, s * (V.half - 1.0), 92), (470, 2.6, 5), trim, r=1.0, segs=1)     # rubbing strip
        if lod == 0:
            for z in (78, 200):
                for s in (1, -1):
                    part_box(S, V, (-V.lr + 4.6, s * 90, z), (3, 4, 12), trim, r=0.8, segs=1)
            part_box(S, V, (112, V.half * 0.985, 118), (4, 3.0, 20), trim, r=1, segs=1)
            for s in (1, -1):
                part_box(S, V, (60, s * (V.half + 0.8), 112), (18, 2.2, 3.2), trim, r=1, segs=1)
            for y0, y1 in ((60, 2), (4, -54)):
                part_tube(S, (V.xf(112) + 1 - 16 * (y0 / 99) ** 2, y0, 113), (V.xf(122) + 1 - 16 * (y1 / 99) ** 2, y1, 122), 0.8, V.swatch("rubber"), n=5)
    decal_quad(S, V, H, -240, 0, 120, 180, (0, 240, 0, 60), nx=(20, 16, 8)[lod], nz=(6, 5, 3)[lod], off=(0.6, 0.6, 1.0)[lod])
    return S


def build_truck(V, lod):
    S = Soup()
    V.zmid, V.zhigh = 120.0, 250.0
    seg = (4, 2, 1)[lod]
    xs = {0: spread(0, 100, 6), 1: (50,), 2: ()}[lod]
    ys = {0: (-74, -37, 0, 37, 74), 1: (-55, 0, 55), 2: ()}[lod]
    zs = {0: (8, 18, 28, 38, 44, 50, 60, 72, 84), 1: (20, 42, 64), 2: (42,)}[lod]
    zof = lambda x, h, b: lerp(V.cab_z[0], V.cab_z[1] - 6 * b * b, h)
    V.zsill = lambda x: V.cab_z[0]
    H = boxy_hull(V, lod, xs, ys, zs, zof, V.half, (6.0, 7.0, 6.0, 3.0), seg)
    ra = V.wheel_r + V.arch
    pick = end_uv(V, "side", "front", "box", "top", 0.6)

    def pk(f, l, y):
        return V.swatch("trim") if f[y] == 2 else pick(f, l, y)
    wheel_pockets(S, V, H, ra, (44, 24, 14)[lod], 34.0, pk)
    trim = lambda f, l: V.swatch("trim")
    x0, x1, z0, z1, hw = V.box
    bv, br = V.views["box"], V.views["boxr"]

    def box_uv(f, l):
        n, p = f.normal, l.vert.co
        if abs(n.y) > 0.7:
            return bv.uv(p)
        if n.x < -0.7:
            return br.uv(p)
        if n.x > 0.7:
            return V.swatch("white")
        return V.views["top"].uv(p) if n.z > 0 else V.swatch("under")
    part_box(S, V, ((x0 + x1) / 2, 0, (z0 + z1) / 2), (x1 - x0, 2 * hw, z1 - z0), box_uv, r=3.0 if lod < 2 else 0.1, segs=(2, 1, 0)[lod])
    # frame, tank, side guards, under-run bar, mudguards
    part_box(S, V, (-50, 0, 78), (680, 84, 22), lambda f, l: V.swatch("under"), r=1, segs=0)
    if lod < 2:
        arch_lips(S, V, H, V.hubx[:1], ra, V.wheel_r, (24, 10)[lod], 6.0, lambda p: V.swatch("trim"), proud=1.8)
        big_mirror(S, V, 322, V.half + 16, 188, 18, 10, 36, lod)
        for s in (1, -1):
            part_box(S, V, (25, s * 98, 66), (150, 38, 34), lambda f, l: V.swatch("chrome") if s > 0 else V.swatch("trim"), r=9 if lod == 0 else 5, segs=3 if lod == 0 else 1)
            for z in (56, 76):
                part_box(S, V, (-105, s * 112, z), (100, 3, 9), lambda f, l: V.swatch("white"), r=0.8, segs=1)
            part_box(S, V, (-215, s * 101, 101), (124, 36, 3.2), trim, r=1.2, segs=1)
            part_box(S, V, (-278, s * 101, 62), (2.5, 34, 58), trim, r=0.6, segs=1)
        part_box(S, V, (x0 + 4, 0, 60), (8, 214, 14), lambda f, l: br.uv(l.vert.co) if f.normal.x < -0.7 else V.swatch("trim"), r=1.5, segs=1)
        for s in (1, -1):
            part_box(S, V, (x0 + 18, s * 60, 76), (6, 9, 30), trim, r=1, segs=1)
        # wind deflector over the cab and steps
        part_box(S, V, (212, 0, 262), (74, 176, 30), lambda f, l: V.swatch("paint"), r=10, segs=3 if lod == 0 else 1, rot=Matrix.Rotation(-0.42, 3, "Y"))
        fr = V.views["front"]
        part_box(S, V, (V.xf(58) + 0.6, 0, 58), (1.6, 46, 10.5), lambda f, l: fr.uv(l.vert.co) if f.normal.x > 0.5 else V.swatch("trim"), r=0.5, segs=1)
        if lod == 0:
            for s in (1, -1):
                part_box(S, V, (270, s * (V.half + 0.6), 128), (18, 2.4, 3.4), trim, r=1, segs=1)
            for y0, y1 in ((70, 14), (8, -48)):
                part_tube(S, (V.xf(146) + 1.2 - 10 * (y0 / 111) ** 2, y0, 147), (V.xf(152) + 1.2, y1, 153), 0.9, V.swatch("rubber"), n=5)
    HB = Hull(round_box((x0, -hw, z0), (x1, hw, z1), 3, 3, 3, 3, 1, ((), (), ())), lambda x, y, z: (x, y, z))
    decal_quad(S, V, HB, -385, -85, 205, 305, (0, 300, 0, 100), nx=2, nz=1, off=0.7)
    return S


def build_bus(V, lod):
    S = Soup()
    V.zmid, V.zhigh = 190.0, 312.0
    seg = (4, 2, 1)[lod]
    xs = {0: spread(0, 100, 20), 1: spread(0, 100, 8), 2: (50,)}[lod]
    ys = {0: (-84, -42, 0, 42, 84), 1: (-62, 0, 62), 2: ()}[lod]
    zs = {0: (6, 14, 24, 36, 50, 64, 78, 88), 1: (14, 36, 64, 86), 2: (50,)}[lod]
    zof = lambda x, h, b: lerp(V.zsill(x), V.zroof(x) - 6.0 * b * b, h)
    H = boxy_hull(V, lod, xs, ys, zs, zof, V.half, (1.3, 9.0, 1.2, 3.0), seg)
    ra = V.wheel_r + V.arch
    a = V.views["side"]
    b = V.views["sideb"]
    pick = end_uv(V, "side", "front", "rear", "top", 0.6)

    def pk(f, l, y):
        if f[y] == 3:
            return (a if f.calc_center_median().x > -4 else b).uv(l.vert.co)
        return pick(f, l, y)
    bmesh.ops.bisect_plane(H.bm, geom=H.bm.verts[:] + H.bm.edges[:] + H.bm.faces[:], plane_co=(-4, 0, 0), plane_no=(1, 0, 0), dist=0.02)
    wheel_pockets(S, V, H, ra, (44, 24, 14)[lod], 34.0, pk)
    if lod < 2:
        big_mirror(S, V, 602, V.half + 10, 232, 20, 12, 40, lod)
        part_box(S, V, (-190, 0, 323), (270, 176, 24), lambda f, l: V.swatch("white"), r=6, segs=2 if lod == 0 else 1)
        part_box(S, V, (210, 0, 320), (150, 150, 17), lambda f, l: V.swatch("white"), r=5, segs=2 if lod == 0 else 1)
        if lod == 0:
            for y0, y1 in ((86, 10), (6, -70)):
                part_tube(S, (V.xf(112) + 1.2 - 14 * (y0 / 125) ** 2, y0, 116), (V.xf(130) + 1.2, y1, 134), 1.0, V.swatch("rubber"), n=5)
    return S


# ------------------------------------------------------------------------------------------------ wheels

def lathe(S, prof, n, mat, uv=None):
    """prof: (radius, y, crease) from the inside of the tyre's face round; revolved about Y."""
    m = len(prof)
    nr = []
    for i in range(m):
        a = prof[max(i - 1, 0)] if not prof[i][2] else prof[i]
        c = prof[min(i + 1, m - 1)]
        nr.append((a, c))
    for i in range(m - 1):
        (r0, y0, _), (r1, y1, _) = prof[i], prof[i + 1]
        fn = Vector((-(y1 - y0), (r1 - r0))).normalized()

        def en(k, other):
            if prof[k][2] or k in (0, m - 1):
                return fn
            (ra, ya, _), (rb, yb, _), (rc, yc, _) = prof[k - 1], prof[k], prof[k + 1]
            q = Vector((-(yb - ya), rb - ra)).normalized() + Vector((-(yc - yb), rc - rb)).normalized()
            return q.normalized()
        n0, n1 = en(i, 0), en(i + 1, 1)
        for s in range(n):
            a0, a1 = 2 * math.pi * s / n, 2 * math.pi * (s + 1) / n
            P = lambda r, y, a: Vector((r * math.cos(a), y, r * math.sin(a)))
            N = lambda q, a: Vector((q.x * math.cos(a), q.y, q.x * math.sin(a)))
            pts = [P(r0, y0, a0), P(r0, y0, a1), P(r1, y1, a1), P(r1, y1, a0)]
            ns = [N(n0, a0), N(n0, a1), N(n1, a1), N(n1, a0)]
            if r0 < 0.02:
                pts, ns = [pts[0], pts[2], pts[3]], [ns[0], ns[2], ns[3]]
            if r1 < 0.02:
                pts, ns = pts[:3], ns[:3]
            f = (pts[1] - pts[0]).cross(pts[2] - pts[0])
            if f.dot(sum(ns, Vector())) < 0:
                pts, ns = pts[::-1], ns[::-1]
            S.add(pts, ns, [((math.atan2(p.z, p.x) / (2 * math.pi)) % 1.0, i / m) for p in pts], mat)


def build_wheel(V):
    """Left wheel, hub at the origin, outer face towards Blender +Y (UE -Y)."""
    S = Soup()
    R, w = V.wheel_r, V.wheel_w / 2
    heavy = V.kind in ("truck", "bus")
    rr = R * (0.665 if V.kind == "car" else 0.62 if V.kind == "van" else 0.60)
    n = 40
    # tyre: bead, bulged sidewall with a rim-guard ridge, rounded shoulder, tread, back
    q = lambda r, y, c=0: (r, y, c)
    side = [q(rr - 0.4, w - 2.2, 1), q(rr + 0.5, w - 1.2), q(rr + 1.3, w - 0.3), q(rr + 2.1, w - 0.7, 1), q(lerp(rr, R, .5), w + 0.35), q(lerp(rr, R, .72), w + 0.1),
            q(lerp(rr, R, .73), w - 0.35, 1), q(R - 2.4, w - 0.6), q(R - 0.9, w - 1.9), q(R, w - 3.6)]
    tread = []
    for k in range(4):                                     # circumferential grooves
        yc = lerp(w - 3.6, -w + 3.6, (k + 0.5) / 4)
        tread += [q(R, yc + 0.55, 1), q(R - 0.8, yc + 0.35, 1), q(R - 0.8, yc - 0.35, 1), q(R, yc - 0.55, 1)]
    back = [q(R, -w + 3.6), q(R - 0.9, -w + 1.9), q(R - 2.6, -w + 0.5), q(rr, -w + 1.0)]
    lathe(S, side + tread + back, n, "M_Tire")
    # barrel and lip (round, stays sharp when the wheel turns)
    face = w - (2.6 if not heavy else 9.0)
    lathe(S, [q(rr - 2.2, -w + 2, 1), q(rr - 2.0, face - 6), q(rr - 1.5, w - 3.4, 1), q(rr - 0.9, w - 1.0), q(rr + 0.4, w - 0.6, 1), q(rr + 0.9, w - 1.5)], n, "M_Rim")
    lathe(S, [q(0.0, face - 9.5, 1), q(rr - 1.8, face - 9.5, 1)], 24, "M_Trim")          # dark behind the spokes
    lathe(S, [q(0.01, face - 6.6, 1), q(rr * 0.56, face - 6.6, 1), q(rr * 0.60, face - 7.4, 1), q(rr * 0.60, face - 9.4, 1)], 32, "M_Trim")     # disc
    hubr = rr * (0.24 if not heavy else 0.36)
    lathe(S, [q(0.0, face + 0.6, 1), q(hubr * 0.42, face + 0.5), q(hubr * 0.5, face - 0.2, 1), q(hubr, face - 0.8, 1), q(hubr * 1.05, face - 4.5, 1)], 24, "M_Rim")

    def bar(a, r0, r1, w0, w1, y0, y1, d, mat="M_Rim", lean=0.0):
        """One spoke: tapered bar with a chamfered face."""
        def P(r, t, y, l):
            ang = a + l
            c, s = math.cos(ang), math.sin(ang)
            return Vector((r * c - t * s, y, r * s + t * c))
        ch = 0.7
        A = [P(r0, -w0, y0 - d, 0), P(r0, -w0, y0 - ch, 0), P(r0, -w0 + ch, y0, 0), P(r0, w0 - ch, y0, 0), P(r0, w0, y0 - ch, 0), P(r0, w0, y0 - d, 0)]
        B = [P(r1, -w1, y1 - d, lean), P(r1, -w1, y1 - ch, lean), P(r1, -w1 + ch, y1, lean), P(r1, w1 - ch, y1, lean), P(r1, w1, y1 - ch, lean), P(r1, w1, y1 - d, lean)]
        for k in range(5):
            pts = [A[k], A[k + 1], B[k + 1], B[k]]
            fn = (pts[1] - pts[0]).cross(pts[2] - pts[0]).normalized()
            mid = sum(pts, Vector()) / 4
            out = Vector((0, 1, 0)) if k == 2 else (mid - (A[0] + A[5] + B[0] + B[5]) / 4)
            if fn.dot(out) < 0:
                pts, fn = pts[::-1], -fn
            S.add(pts, [fn] * 4, [(0.5, 0.5)] * 4, mat)

    if V.kind == "car":
        style = {"Sedan": (5, "twin"), "Hatchback": (6, "wide"), "Taxi": (10, "thin"), "Police": (8, "steel")}[V.name]
        c, st = style
        for i in range(c):
            a = 2 * math.pi * i / c + math.pi / 2
            if st == "twin":
                for s in (-1, 1):
                    bar(a + s * 0.10, hubr * 0.9, rr - 1.3, 1.5, 1.15, face - 0.6, face - 0.2, 4.5, lean=s * 0.155)
            elif st == "wide":
                bar(a, hubr * 0.9, rr - 1.3, 2.4, 3.5, face - 0.6, face, 4.5, lean=0.06)
            elif st == "thin":
                bar(a, hubr * 0.9, rr - 1.3, 1.5, 1.3, face - 0.6, face - 0.2, 4.0, lean=0.05)
            else:
                bar(a, hubr * 0.9, rr - 1.3, 2.3, 3.4, face - 0.6, face - 1.8, 3.0)
    else:
        # pressed steel: a deep dish with round hand holes, drawn as wide bars between the holes
        c = 8 if heavy else 7
        for i in range(c):
            bar(2 * math.pi * i / c, hubr * 0.95, rr - 1.3, hubr * 0.40, rr * 0.30, face - 0.8, face - 3.6, 3.0)
    nuts = {"car": 5, "van": 5}.get(V.kind, 10)
    for i in range(nuts):
        a = 2 * math.pi * (i + 0.5) / nuts
        rn = hubr * 0.76
        p = Vector((rn * math.cos(a), face - 0.7, rn * math.sin(a)))
        r = 0.85 if not heavy else 1.5
        q6 = [p + Vector((r * math.cos(t), 0, r * math.sin(t))) for t in [k * math.pi / 3 for k in range(6)]]
        top = [v + Vector((0, 1.0 if not heavy else 2.4, 0)) for v in q6]
        for k in range(6):
            j = (k + 1) % 6
            pts = [q6[k], q6[j], top[j], top[k]]
            fn = (pts[1] - pts[0]).cross(pts[2] - pts[0]).normalized()
            if fn.dot((pts[0] + pts[1]) / 2 - p) < 0:
                pts, fn = pts[::-1], -fn
            S.add(pts, [fn] * 4, [(0.5, 0.5)] * 4, "M_Chrome")
        t = top if (top[1] - top[0]).cross(top[2] - top[0]).y > 0 else top[::-1]
        S.add(t, [Vector((0, 1, 0))] * 6, [(0.5, 0.5)] * 6, "M_Chrome")
    return S


# ------------------------------------------------------------------------------------------------ wreck

def wreck(S, V, seed=7):
    """Front crumpled, a flank pushed in, roof buckled: the same soup bent by a noise field and refaceted normals."""
    rnd = random.Random(seed)
    L = V.lf + V.lr
    keep = []
    out = Soup()
    off = Vector((rnd.random() * 50, rnd.random() * 50, rnd.random() * 50))

    def bend(p):
        q = p.copy()
        crush = ss((q.x - (V.lf - 0.30 * L)) / (0.30 * L))
        nz = noise.noise_vector(q * (0.022 if V.kind == "car" else 0.010) + off)
        n2 = noise.noise_vector(q * 0.06 + off)
        depth = (34.0 if V.kind == "car" else 24.0) * (1.0 + 0.35 * q.y / V.half)
        q.x -= crush * depth * (0.75 + 0.5 * abs(nz.x))
        q.z += crush * (6.0 * nz.z + 4.0 * n2.z) * ss(q.z / 60.0) + 5.0 * crush * ss((q.z - 60) / 30.0)
        q.y += crush * 7.0 * nz.y
        amp = 2.6 * ss((q.z - 20) / 40.0)
        q += (Vector((0.4 * nz.x, nz.y, nz.z)) * (1.0 - crush) + Vector((0.4 * n2.x, n2.y, n2.z)) * crush) * amp    # wide dents in the doors, crumples in the nose
        d = math.exp(-((q.x + 0.12 * L) / 55.0) ** 2 - ((q.z - 62) / 34.0) ** 2) * ss(-q.y / 40.0)
        q.y += d * 13.0
        return q
    # Lettering and rubbing strips lie a few millimetres off the panel and have corners of their own: bent only there, the dent came
    # through them as flat facets. On the flanks every face, the panel's and theirs alike, is split until its edges follow the bend.
    memo = {}

    def bent(c):
        if c not in memo:
            memo[c] = bend(Vector(c))
        return memo[c]

    def mid(a, b):
        return tuple(0.5 * (x + y) for x, y in zip(a, b))
    fine = Soup()
    for f, m in zip(S.faces, S.mat):
        for k in range(1, len(f) - 1):
            stack = [tuple((S.co[i], S.nrm[i], S.uv[i]) for i in (f[0], f[k], f[k + 1]))]
            while stack:
                t = stack.pop()
                A, B, C = (Vector(q[0]) for q in t)
                if (B - A).cross(C - A).length < 0.02:
                    continue                                   # corners in one line: nothing to see and no end to splitting it
                over, at = 1.0, -1
                for e in range(3):
                    a, b = t[e][0], t[(e + 1) % 3][0]
                    if (Vector(a) - Vector(b)).length < 6.0:
                        continue
                    h = mid(a, b) if a < b else mid(b, a)
                    err = (bent(h) - 0.5 * (bent(a) + bent(b))).length / ({"car": 0.13, "van": 0.22}[V.kind] if V.kind in ("car", "van") and abs(h[1]) > 0.86 * V.half and h[2] > 40 else (0.5 if V.kind == "truck" and abs(h[1]) > 0.86 * V.half and h[0] < 0.0 else 1.2))
                    if err > over:
                        over, at = err, e
                if at < 0:
                    fine.add([q[0] for q in t], [q[1] for q in t], [q[2] for q in t], m)
                    continue
                a, b, c = t[at], t[(at + 1) % 3], t[(at + 2) % 3]
                h = (mid(a[0], b[0]) if a[0] < b[0] else mid(b[0], a[0]), mid(a[1], b[1]), mid(a[2], b[2]))
                stack += [(a, h, c), (h, b, c)]
    print("split", V.name, S.tris(), fine.tris(), len(memo), flush=True)
    S = fine
    R = Matrix.Rotation(math.radians(1.6), 3, "Y") @ Matrix.Rotation(math.radians(-1.6), 3, "X")
    pts = [R @ bend(Vector(c)) for c in S.co]
    lo = min(p.z for p in pts)
    acc = {}
    fnl = []
    for f in S.faces:
        p = [pts[i] for i in f]
        n = Vector()
        for k in range(1, len(p) - 1):
            n += (p[k] - p[0]).cross(p[k + 1] - p[0])
        fnl.append(n)
        for i in f:
            acc.setdefault((tuple(round(c, 1) for c in S.co[i]), tuple(round(c, 1) for c in S.nrm[i])), Vector())
            acc[(tuple(round(c, 1) for c in S.co[i]), tuple(round(c, 1) for c in S.nrm[i]))] += n
    for f, m in zip(S.faces, S.mat):
        out.add([pts[i] for i in f], [acc[(tuple(round(c, 1) for c in S.co[i]), tuple(round(c, 1) for c in S.nrm[i]))] for i in f], [S.uv[i] for i in f], m)
    return out


# ------------------------------------------------------------------------------------------------ occlusion

def bake_ao(V, S, size=1024):
    reset()
    ob = S.object("ao")
    wb = build_wheel(V)
    for x in V.hubx:
        for s in (1, -1):
            w = wb.object("w")
            w.location = (x, s * V.huby, V.wheel_r)
            if s < 0:
                w.rotation_euler = (0, 0, math.pi)
    bpy.ops.mesh.primitive_plane_add(size=6000)
    sc = bpy.context.scene
    sc.render.engine = "CYCLES"
    sc.cycles.device = "CPU"
    sc.cycles.samples = 48
    wd = bpy.data.worlds.new("w")
    sc.world = wd
    wd.light_settings.distance = 120.0
    m = ob.data.materials[0]
    m.use_nodes = True
    img = bpy.data.images.new("ao", size, size)
    img.colorspace_settings.name = "Non-Color"
    img.generated_color = (1, 1, 1, 1)
    t = m.node_tree.nodes.new("ShaderNodeTexImage")
    t.image = img
    m.node_tree.nodes.active = t
    # only the left half and the ends: both flanks share one drawing
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    bmesh.ops.delete(bm, geom=[f for f in bm.faces if f.normal.y < -0.55], context="FACES")
    bm.to_mesh(ob.data)
    bpy.ops.object.select_all(action="DESELECT")
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.bake(type="AO", margin=6)
    img.filepath_raw = os.path.join(AO, V.name + ".png")
    img.file_format = "PNG"
    img.save()


BUILD = {"car": build_car, "van": build_van, "truck": build_truck, "bus": build_bus}


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    only = [a for a in argv if not a.startswith("--")]
    for name, V in TS.VEH.items():
        if only and name not in only:
            continue
        L0 = None
        tris = []
        for lod in (0, 1, 2):
            reset()
            if lod != 1 and "--wrecks" in argv:
                continue
            global PROUD
            PROUD = 1.2 if V.kind == "truck" and "--wrecks" in argv else 0.0
            S = BUILD[V.kind](V, lod)
            if "--wrecks" in argv:
                W = wreck(S, V)
                reset()
                export(W.object("SM_Traffic_%s_Wrecked" % name), "SM_Traffic_%s_Wrecked" % name)
                print("WRECK", name, "tris", S.tris(), "->", W.tris())
                continue
            ob = S.object("SM_Traffic_%s_LOD%d" % (name, lod))
            export(ob, "SM_Traffic_%s_LOD%d" % (name, lod))
            tris.append(S.tris())
            if lod == 0:
                L0 = S
                b = np.array(S.co)
                print("SIZE", name, b.min(0).round(1), b.max(0).round(1))
            if lod == 1:
                W = wreck(S, V)
                reset()
                export(W.object("SM_Traffic_%s_Wrecked" % name), "SM_Traffic_%s_Wrecked" % name)
        if "--wrecks" in argv:
            continue
        reset()
        WS = build_wheel(V)
        export(WS.object("SM_Traffic_%s_Wheel" % name), "SM_Traffic_%s_Wheel" % name)
        print("CAR", name, "tris", tris, "wheel", WS.tris())
        if "--no-ao" not in argv:
            global BARE
            BARE = True
            bake_ao(V, BUILD[V.kind](V, 0))
            BARE = False


main()
