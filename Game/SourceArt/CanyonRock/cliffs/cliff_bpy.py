"""bpy side of the cliff kit: turn a cliff_lib.Piece into Blender objects (render mesh per LOD, UCX hulls, sockets)."""
import bpy
import bmesh
import math
from mathutils import Vector, geometry
import cliff_lib as CL

LOD_RATIOS = [1.0, 0.5, 0.2, 0.07]


def rows_for(piece, lod):
    return CL.piece_rows(piece, lod)


def hull_mesh(pts):
    """convex hull of a point list -> (verts, tris) (angular talus block)."""
    bm = bmesh.new()
    for p in pts:
        bm.verts.new(p)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=0.01)
    bmesh.ops.convex_hull(bm, input=bm.verts)
    for v in [v for v in bm.verts if not v.link_faces]:
        bm.verts.remove(v)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bmesh.ops.triangulate(bm, faces=bm.faces)
    bm.verts.index_update()
    vs = [v.co.copy() for v in bm.verts]
    fs = [tuple(v.index for v in f.verts) for f in bm.faces]
    bm.free()
    return vs, fs


def _clean_poly(pts):
    """Drop collinear / duplicate points of a closed polygon."""
    out = list(pts)
    changed = True
    while changed and len(out) > 3:
        changed = False
        for i in range(len(out)):
            a, b, c = out[i - 1], out[i], out[(i + 1) % len(out)]
            cr = (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0])
            if abs(cr) < 1e-7 or math.hypot(b[0] - a[0], b[1] - a[1]) < 1e-6:
                out.pop(i)
                changed = True
                break
    return out


def cap_tris(piece, lod, which):
    cls = piece.cls_start if which == "start" else piece.cls_end
    poly = _clean_poly(CL.key_polyline(cls, lod))
    tris = geometry.tessellate_polygon([[Vector((y, z, 0)) for y, z in poly]])
    u = 0.0 if which == "start" else piece.L
    o, t, nrm = piece.frame(u)
    want = -t if which == "start" else t
    vs = [piece.to_world(u, y, z) for y, z in poly]
    out = []
    for a, b, c in tris:
        nn = (vs[b] - vs[a]).cross(vs[c] - vs[a])
        if nn.length < 1e-9:
            continue
        out.append((a, b, c) if nn.dot(want) > 0 else (a, c, b))
    return vs, out


def geometry_for(piece, lod, dx):
    """verts, tris, vertex colours (per vertex: (r, g)), stats. Coincident consecutive rows of a ring (collapsed
    transition tiers, padded plateau rows) share one vertex, so transition end rings are the class rings exactly."""
    rows = rows_for(piece, lod)
    info = piece.prepare(rows)
    us = piece.ring_us(lod, dx)
    n = len(rows)
    verts, vcol, idx = [], [], []
    for u in us:
        sec, attrs = piece.section(info, u)
        ring = []
        prev = None
        for (y, z), a in zip(sec, attrs):
            if prev is not None and abs(prev[0] - y) < 1e-6 and abs(prev[1] - z) < 1e-6:
                ring.append(ring[-1])
                continue
            verts.append(piece.to_world(u, y, z))
            vcol.append(a)
            ring.append(len(verts) - 1)
            prev = (y, z)
        idx.append(ring)
    tris = []
    for i in range(len(us) - 1):
        A, Bq = idx[i], idx[i + 1]
        for j in range(n - 1):
            q = (A[j], Bq[j], Bq[j + 1], A[j + 1])
            d02 = (verts[q[0]] - verts[q[2]]).length
            d13 = (verts[q[1]] - verts[q[3]]).length
            cand = [(q[0], q[1], q[2]), (q[0], q[2], q[3])] if d02 <= d13 else [(q[0], q[1], q[3]), (q[1], q[2], q[3])]
            for t in cand:
                if len(set(t)) < 3:
                    continue
                if (verts[t[1]] - verts[t[0]]).cross(verts[t[2]] - verts[t[0]]).length > 1e-7:
                    tris.append(t)
    sec_cache = {}

    def sec_fn(u):
        if u not in sec_cache:
            sec_cache[u] = piece.section(info, u)
        return sec_cache[u]
    foot = max(i for i, r in enumerate(rows) if r["cat"] == "talus")
    nb = 0
    ledges = [i for i, r in enumerate(rows) if r["role"] == "tread" and i > 0]
    for pts in piece.boulders(lod, sec_fn, foot, ledges):
        bv, bf = hull_mesh(pts)
        base = len(verts)
        verts += bv
        vcol += [(0.3, 0.35)] * len(bv)
        tris += [tuple(base + i for i in f) for f in bf]
        nb += 1
    for which in ("start", "end"):
        cv, ct = cap_tris(piece, lod, which)
        base = len(verts)
        verts += cv
        vcol += [(0.3, 0.0)] * len(cv)
        tris += [tuple(base + i for i in f) for f in ct]
    ring_counts = [len(set(r)) for r in idx]
    st = dict(rows=n, rings=len(us), dx=round(dx, 4), boulders=nb, tris=len(tris),
              start_ring_verts=ring_counts[0], end_ring_verts=ring_counts[-1])
    return verts, tris, vcol, st


def tri_estimate(piece, lod, dx, rows_n, extra):
    return 2 * (rows_n - 1) * (len(piece.ring_us(lod, dx)) - 1) + extra


def tune_dx(piece, lod, target, cap):
    """ring spacing for a tri target: estimate (rows x rings + boulders/caps), then refine on the real count
    (transitions merge collapsed rows, so the estimate is high there)."""
    rows_n = len(rows_for(piece, lod))
    v, t, c, st = geometry_for(piece, lod, piece.L / 2)
    extra = st["tris"] - 2 * (rows_n - 1) * (st["rings"] - 1)
    best = None
    dx = 0.25
    while dx < piece.L:
        e = tri_estimate(piece, lod, dx, rows_n, extra)
        if e <= cap and (best is None or abs(e - target) < abs(best[1] - target)):
            best = (dx, e)
        dx *= 1.03
    dx = best[0] if best else piece.L
    for _ in range(4):
        real = geometry_for(piece, lod, dx)[3]["tris"]
        if real <= cap and abs(real - target) <= 0.04 * target:
            break
        f = (real - extra) / max(1.0, target - extra) if target > extra else 1.0
        ndx = dx * max(0.6, min(1.6, f))
        if real > cap:
            ndx = max(ndx, dx * 1.03)
        dx = ndx
    while geometry_for(piece, lod, dx)[3]["tris"] > cap:
        dx *= 1.03
    return dx


def box_uv(me, tile=4.0, name="UVMap"):
    bm = bmesh.new()
    bm.from_mesh(me)
    uv = bm.loops.layers.uv.get(name) or bm.loops.layers.uv.new(name)
    for f in bm.faces:
        nn = f.normal
        ax = max(range(3), key=lambda i: abs(nn[i]))
        for l in f.loops:
            c = l.vert.co
            l[uv].uv = (c.y / tile, c.z / tile) if ax == 0 else ((c.x / tile, c.z / tile) if ax == 1 else (c.x / tile, c.y / tile))
    bm.to_mesh(me)
    bm.free()


def lightmap_uv(obj):
    me = obj.data
    if len(me.uv_layers) < 2:
        me.uv_layers.new(name="UVLightmap")
    me.uv_layers.active_index = 1
    bpy.ops.object.select_all(action='DESELECT')
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.mode_set(mode='EDIT')
    bpy.ops.mesh.select_all(action='SELECT')
    bpy.ops.uv.smart_project(angle_limit=math.radians(60), island_margin=0.003)
    bpy.ops.object.mode_set(mode='OBJECT')
    me.uv_layers.active_index = 0
    me.uv_layers[0].active_render = True


def make_object(name, verts, tris, vcol, mat, lightmap=True):
    me = bpy.data.meshes.new(name)
    me.from_pydata([tuple(v) for v in verts], [], tris)
    me.validate(clean_customdata=False)
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    me.materials.append(mat)
    for p in me.polygons:
        p.use_smooth = True
    me.set_sharp_from_angle(angle=math.radians(52))
    ca = me.color_attributes.new("Col", 'BYTE_COLOR', 'CORNER')
    for p in me.polygons:
        for li in p.loop_indices:
            r, g = vcol[me.loops[li].vertex_index]
            ca.data[li].color_srgb = (r, g, 1.0, 1.0)
    box_uv(me)
    if lightmap:
        lightmap_uv(ob)
    return ob


def tris_of(ob):
    return sum(len(p.vertices) - 2 for p in ob.data.polygons)


# ------------------------------------------------------------------ collision
def hull_object(name, pts):
    bm = bmesh.new()
    for p in pts:
        bm.verts.new(p)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=0.02)
    bmesh.ops.convex_hull(bm, input=bm.verts)
    for v in [v for v in bm.verts if not v.link_faces]:
        bm.verts.remove(v)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bmesh.ops.triangulate(bm, faces=bm.faces)
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    ob.display_type = 'WIRE'
    return ob


def ucx_bands(H):
    b = [0.0, 4.0] + [z for z in range(12, int(H) + 1, 12)]
    if b[-1] < H:
        b.append(H)
    return list(zip(b[:-1], b[1:]))


def ucx_objects(piece, base_name, chunk_len=10.0):
    rows = rows_for(piece, 2)
    info = piece.prepare(rows)
    L = piece.L
    nch = max(1, int(math.ceil(L / chunk_len - 1e-9)))
    bounds = [L * k / nch for k in range(nch + 1)]
    lod2_us = piece.ring_us(2, max(1.5, chunk_len / 4))
    secs = {}

    def sec(u):
        if u not in secs:
            secs[u] = piece.section(info, u)[0]
        return secs[u]
    foot = max(i for i, r in enumerate(rows) if r["cat"] == "talus")
    bver = [p for pts in piece.boulders(1, lambda u: piece.section(info, u), foot) for p in pts]
    out = []
    k = 0
    for c in range(nch):
        u0, u1 = bounds[c], bounds[c + 1]
        us = [u0] + [u for u in lod2_us if u0 + 1e-6 < u < u1 - 1e-6] + [u1]
        for z0, z1 in ucx_bands(piece.H):
            if z1 >= piece.H - 1e-6:
                z1 = piece.H + 5.0          # plateau domes
            pts = []
            for u in us:
                s = sec(u)
                top = max(zz for _, zz in s[:-1])
                if z0 >= top - 0.05:
                    continue
                zz1 = min(z1, top)
                # front crossings at z0 / zz1 + rows inside the band (face side only, the back is added below)
                for zc in (z0, zz1):
                    for (ya, za), (yb, zb) in zip(s[:-2], s[1:-1]):
                        if za <= zc <= zb and zb > za:
                            pts.append(piece.to_world(u, ya + (yb - ya) * (zc - za) / (zb - za), zc))
                            break
                    else:
                        if zc <= 1e-6:
                            pts.append(piece.to_world(u, s[0][0], 0.0))
                for (y, z) in s[:-2]:
                    if z0 - 1e-6 <= z <= zz1 + 1e-6:
                        pts.append(piece.to_world(u, y, z))
                pts.append(piece.to_world(u, CL.BACK_Y, z0))
                pts.append(piece.to_world(u, CL.BACK_Y, min(zz1, s[-2][1])))
            if z0 < 1e-6:
                o0, _, _ = piece.frame(u0)
                for p in bver:
                    # boulders of this chunk (piece-space test via nearest foot point)
                    best = min(us, key=lambda uu: (piece.frame(uu)[0] - Vector((p.x, p.y, 0))).length)
                    if u0 <= best <= u1 and p.z <= z1:
                        pts.append(p)
            if len(pts) < 8:
                continue
            out.append(hull_object(f"UCX_{base_name}_{k:02d}", pts))
            k += 1
    return out


def socket_objects(piece, parent):
    obs = []
    for nm, o, yaw in piece.socket_frames():
        e = bpy.data.objects.new(nm, None)
        bpy.context.scene.collection.objects.link(e)
        e.empty_display_type = 'ARROWS'
        e.empty_display_size = 2.0
        e.parent = parent
        e.location = o
        e.rotation_euler = (0.0, 0.0, yaw)
        obs.append(e)
    return obs
