"""Spectators: 24 people modelled in poses, photographed from the front on to one sheet, and the meshes that carry them.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python build_crowd.py

  T_Crowd_BC.png  2048 x 2048: rows 0-2 are 8 people each (256 x 512 px = 1.15 x 2.3 m), rows 0-1 standing, row 2 seated;
                  the bottom 512 px are two 20 m rows of a full stand for the distance (2048 x 256 each, they tile). alpha = shape
  T_Crowd_N.png   normal (green down), blue = what glows (phone screens)
  SM_Crowd_Card             one standing person, 1.15 x 2.3 m, cell 0 (the material picks the cell from the instance)
  SM_Crowd_Stand_A/B_LOD0..1  people of one 20 m grandstand module (same pivot as SM_Roadside_Grandstand_20m); LOD1 is ten strips
  SM_Crowd_Plaza            the plaza's crowd cards, with the new people
Card meshes carry UV1 = (random 0..1, how much this one moves).
"""
import sys
sys.dont_write_bytecode = True
import bpy, bmesh, math, os, random
import numpy as np
from mathutils import Vector
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
TMP = os.environ.get("CROWD_TMP", "/Volumes/Codex Storage/Build Scratch/nitro-crowd")
for d in (TMP, os.path.join(HERE, "meshes"), os.path.join(HERE, "textures")):
    os.makedirs(d, exist_ok=True)
CW, CH, N = 256, 512, 2048
rnd = random.Random(5)

SKIN = [(0.42, 0.25, 0.17), (0.30, 0.165, 0.10), (0.50, 0.32, 0.23), (0.115, 0.058, 0.036), (0.20, 0.105, 0.065)]
HAIR = [(0.012, 0.009, 0.008), (0.03, 0.018, 0.012), (0.09, 0.05, 0.025), (0.22, 0.14, 0.06), (0.16, 0.155, 0.15)]
TOP = [(0.012, 0.014, 0.022), (0.02, 0.02, 0.021), (0.035, 0.038, 0.045), (0.045, 0.05, 0.03), (0.06, 0.035, 0.022), (0.10, 0.012, 0.016), (0.02, 0.045, 0.075),
       (0.13, 0.13, 0.135), (0.30, 0.29, 0.27), (0.03, 0.06, 0.055), (0.16, 0.06, 0.015), (0.022, 0.018, 0.04)]
LEG = [(0.012, 0.014, 0.02), (0.02, 0.032, 0.06), (0.03, 0.045, 0.085), (0.02, 0.02, 0.02), (0.08, 0.065, 0.045), (0.045, 0.045, 0.048)]


def mat(name, c, em=0.0):
    m = bpy.data.materials.get(name) or bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    nt.nodes.clear()
    o = nt.nodes.new("ShaderNodeOutputMaterial")
    if em:
        b = nt.nodes.new("ShaderNodeEmission")
        b.inputs[0].default_value, b.inputs[1].default_value = (*c, 1), em
    else:
        b = nt.nodes.new("ShaderNodeBsdfDiffuse")
        b.inputs[0].default_value = (*c, 1)
    nt.links.new(b.outputs[0], o.inputs[0])
    return m


def limb(name, pts, edges, m, sub=2):
    """Skin over a stick figure: pts are (x, y, z, rx, ry)."""
    me = bpy.data.meshes.new(name)
    me.from_pydata([p[:3] for p in pts], edges, [])
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    bpy.context.view_layer.objects.active = ob
    ob.modifiers.new("s", "SKIN").use_smooth_shade = True
    for v, p in zip(me.skin_vertices[0].data, pts):
        v.radius = (p[3], p[4])
    me.skin_vertices[0].data[0].use_root = True
    s = ob.modifiers.new("d", "SUBSURF")
    s.levels = s.render_levels = sub
    ob.data.materials.append(m)
    return ob


def ball(c, r, m, cut=None):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=24, ring_count=16, location=c)
    o = bpy.context.object
    o.scale = r
    if cut:
        bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
        bm = bmesh.new()
        bm.from_mesh(o.data)
        bmesh.ops.delete(bm, geom=[v for v in bm.verts if cut(v.co)], context="VERTS")
        bm.to_mesh(o.data)
    bpy.ops.object.shade_smooth()
    o.data.materials.append(m)
    return o


def box(c, s, m, rx=0.0, ry=0.0):
    bpy.ops.mesh.primitive_cube_add(size=1, location=c, rotation=(rx, ry, 0))
    o = bpy.context.object
    o.scale = s
    o.data.materials.append(m)
    return o


# pose: hands (x, y, z) and elbows, seen from the front; -Y is towards the viewer
POSES = {
    "rest": (((-0.25, 0.02, 1.13), (-0.27, -0.04, 0.88)), ((0.25, 0.02, 1.13), (0.27, -0.04, 0.88))),
    "pockets": (((-0.30, 0.05, 1.14), (-0.20, -0.08, 0.96)), ((0.30, 0.05, 1.14), (0.20, -0.08, 0.96))),
    "cross": (((-0.27, -0.08, 1.16), (0.10, -0.19, 1.22)), ((0.27, -0.08, 1.16), (-0.10, -0.20, 1.19))),
    "phone": (((-0.24, 0.02, 1.13), (-0.26, -0.04, 0.89)), ((0.27, -0.12, 1.20), (0.17, -0.34, 1.50))),
    "phone2": (((-0.25, -0.14, 1.17), (-0.07, -0.33, 1.40)), ((0.25, -0.14, 1.17), (0.07, -0.33, 1.40))),
    "clap": (((-0.27, -0.10, 1.17), (-0.04, -0.28, 1.30)), ((0.27, -0.10, 1.17), (0.04, -0.28, 1.31))),
    "fist": (((-0.25, 0.02, 1.13), (-0.27, -0.04, 0.88)), ((0.31, -0.02, 1.63), (0.27, -0.06, 1.90))),
    "both": (((-0.33, -0.02, 1.62), (-0.30, -0.05, 1.89)), ((0.32, -0.02, 1.60), (0.35, -0.05, 1.86))),
    "point": (((-0.25, 0.02, 1.13), (-0.22, -0.10, 0.92)), ((0.37, -0.10, 1.34), (0.52, -0.25, 1.45))),
    "hips": (((-0.36, 0.05, 1.17), (-0.19, -0.05, 1.00)), ((0.25, 0.02, 1.13), (0.27, -0.04, 0.88))),
    "cup": (((-0.25, 0.02, 1.13), (-0.26, -0.05, 0.88)), ((0.28, -0.08, 1.15), (0.17, -0.30, 1.24))),
    "lap": (((-0.27, -0.06, 1.14), (-0.13, -0.32, 0.99)), ((0.27, -0.06, 1.14), (0.12, -0.34, 1.00))),
    "chin": (((-0.27, -0.06, 1.14), (-0.13, -0.32, 0.99)), ((0.22, -0.30, 1.08), (0.07, -0.20, 1.44))),
}


def person(i, pose, seated, scale, build):
    r = random.Random(100 + i)
    skin, hair = mat("skin", r.choice(SKIN)), mat("hair", r.choice(HAIR))
    tc = r.choice(TOP)
    top, leg = mat("top", tc), mat("leg", r.choice(LEG))
    shoe = mat("shoe", r.choice(((0.015, 0.015, 0.015), (0.25, 0.25, 0.25), (0.03, 0.02, 0.012))))
    drop = 0.46 if seated else 0.0                       # the hip goes down to seat height
    b = build
    H = lambda p: (p[0] * b, p[1], p[2] - drop)
    (el, hl), (er, hr) = POSES[pose]
    lean = r.uniform(-0.035, 0.035)
    # jacket and arms are one skin, the hem flares over the hips
    P = [(0, 0, 0.80 - drop, 0.225 * b, 0.165), (lean * .3, 0, 1.02 - drop, 0.205 * b, 0.145), (lean, 0, 1.28 - drop, 0.250 * b, 0.155), (lean, 0.01, 1.42 - drop, 0.210 * b, 0.125),
         (lean, 0.01, 1.50 - drop, 0.080, 0.080)]
    E = [(0, 1), (1, 2), (2, 3), (3, 4)]
    if not seated:                                       # the hem is cut straight: a rounded end looks like an egg
        P[0] = (0, 0, 0.52, 0.400 * b, 0.200)
        P[1] = (*P[1][:3], 0.330 * b, 0.170)
        P[2] = (*P[2][:3], 0.335 * b, 0.165)
    ob = limb("torso", P, E, top)
    if not seated:
        dg = bpy.context.evaluated_depsgraph_get()
        me = bpy.data.meshes.new_from_object(ob.evaluated_get(dg))
        ob.modifiers.clear()
        ob.data = me
        bm = bmesh.new()
        bm.from_mesh(me)
        for z, keep in ((0.79, True), (0.75, False)):
            bmesh.ops.bisect_plane(bm, geom=bm.verts[:] + bm.edges[:] + bm.faces[:], plane_co=(0, 0, z), plane_no=(0.04 * r.uniform(-1, 1), 0, -1), clear_outer=not keep)
        me.materials.append(mat("welt", tuple(c * 0.5 for c in tc)))
        for f in bm.faces:
            f.material_index = 1 if f.calc_center_median().z < 0.788 else 0
        bm.to_mesh(me)
        for s in (-1, 1):
            box((s * 0.125 * b, -0.160, 0.93), (0.075, 0.012, 0.010), mat("welt", tuple(c * 0.5 for c in tc)), ry=s * 0.55)
    for s, e, h in ((-1, el, hl), (1, er, hr)):
        sh = (s * 0.195 * b + lean, 0.01, 1.41 - drop)
        eo, ho = H(e), H(h)
        w = Vector(ho) - Vector(eo)
        wrist = Vector(eo) + w * 0.86
        limb("arm", [(s * 0.05 * b + lean, 0.01, 1.38 - drop, 0.09, 0.09), (*sh, 0.090 * b, 0.090), (*eo, 0.068 * b, 0.068), (*wrist, 0.052, 0.052)], [(0, 1), (1, 2), (2, 3)], top)
        limb("hand", [(*wrist, 0.028, 0.028), (*ho, 0.036, 0.03), (*(Vector(ho) + w.normalized() * 0.05), 0.026, 0.02)], [(0, 1), (1, 2)], skin, 1)
    for s in (-1, 1):
        if seated:
            k = (s * r.uniform(0.11, 0.17), -0.43, 0.50)
            f = (s * r.uniform(0.09, 0.16), -0.36, 0.06)
            limb("leg", [(s * 0.09, 0.05, 0.47, 0.13 * b, 0.12), (*k, 0.092 * b, 0.095), (k[0], k[1] + 0.02, 0.28, 0.074 * b, 0.074), (*f, 0.058, 0.058)], [(0, 1), (1, 2), (2, 3)], leg)
        else:
            sp = r.uniform(0.09, 0.15)
            f = (s * sp, r.uniform(-0.06, 0.04), 0.07)
            limb("leg", [(s * 0.080, 0, 0.93, 0.110 * b, 0.12), (s * lerp(0.08, sp, .6), -0.02, 0.50, 0.088 * b, 0.090), (*f, 0.062, 0.062)], [(0, 1), (1, 2)], leg)
        limb("shoe", [(f[0], f[1] + 0.05, 0.045, 0.045, 0.040), (f[0] + s * 0.02, f[1] - 0.14, 0.035, 0.045, 0.034)], [(0, 1)], shoe, 1)
    # head: skull, jaw, nose, ears; it turns a little
    z = 1.655 - drop
    hx = lean * 1.4 + r.uniform(-0.02, 0.02)
    limb("neck", [(lean, 0.01, 1.45 - drop, 0.052, 0.052), (hx, 0.0, z - 0.08, 0.05, 0.05)], [(0, 1)], skin, 1)
    ball((hx, 0, z), (0.076, 0.096, 0.108), skin)
    ball((hx, -0.03, z - 0.055), (0.056, 0.066, 0.058), skin)
    ball((hx, -0.098, z - 0.015), (0.013, 0.018, 0.022), skin)
    dk = mat("face", tuple(c * 0.28 for c in (0.12, 0.07, 0.05)))
    for s in (-1, 1):
        ball((hx + s * 0.030, -0.086, z + 0.012), (0.013, 0.012, 0.007), dk)
        ball((hx + s * 0.077, 0.0, z - 0.005), (0.012, 0.02, 0.028), skin)
    ball((hx, -0.092, z - 0.052), (0.022, 0.010, 0.005), dk)
    style = r.choice(("short", "short", "cap", "long", "hood", "beanie", "bun"))
    if style in ("short", "bun"):
        ball((hx, 0.018, z + 0.022), (0.084, 0.098, 0.108), hair, lambda v: v.y < -0.045 and v.z < 0.055 or v.z < -0.045)
        if style == "bun":
            ball((hx, 0.06, z + 0.13), (0.04, 0.04, 0.04), hair)
    elif style == "long":
        ball((hx, 0.018, z + 0.02), (0.090, 0.10, 0.112), hair, lambda v: v.y < -0.045 and v.z < 0.05)
        for s in (-1, 1):
            limb("lock", [(hx + s * 0.075, 0.01, z + 0.03, 0.03, 0.05), (hx + s * 0.085, 0.0, z - 0.10, 0.034, 0.045), (hx + s * 0.09, -0.03, z - 0.22, 0.026, 0.03)], [(0, 1), (1, 2)], hair, 1)
    elif style == "cap":
        cm = mat("cap", r.choice(((0.10, 0.012, 0.016), (0.015, 0.018, 0.03), (0.25, 0.25, 0.24), (0.02, 0.05, 0.10))))
        ball((hx, 0.01, z + 0.028), (0.085, 0.102, 0.100), cm, lambda v: v.z < 0.012)
        ball((hx, -0.10, z + 0.050), (0.070, 0.085, 0.012), cm)
        ball((hx, 0.03, z - 0.01), (0.082, 0.085, 0.07), hair, lambda v: v.y < 0.0)
    elif style == "beanie":
        cm = mat("cap", r.choice(((0.05, 0.05, 0.055), (0.14, 0.05, 0.012), (0.02, 0.035, 0.03))))
        ball((hx, 0.01, z + 0.035), (0.087, 0.102, 0.112), cm, lambda v: v.z < 0.0)
    else:
        ball((hx, 0.03, z + 0.005), (0.105, 0.105, 0.135), top, lambda v: v.y < -0.045 and abs(v.x) < 0.078)
        limb("collar", [(hx - 0.09, -0.01, z - 0.15, 0.045, 0.05), (hx, -0.06, z - 0.185, 0.05, 0.05), (hx + 0.09, -0.01, z - 0.15, 0.045, 0.05)], [(0, 1), (1, 2)], top, 1)
    # what they wear on top: a zip, a shirt under it, a scarf, a bag strap
    ex = r.random()
    if ex < 0.35:
        box((lean * .6, -0.108, 1.20 - drop), (0.05, 0.030, 0.40), mat("shirt", r.choice(((0.34, 0.33, 0.31), (0.10, 0.10, 0.11), (0.16, 0.03, 0.03)))), rx=0.02)
    elif ex < 0.55:
        sc = mat("scarf", r.choice(((0.12, 0.014, 0.018), (0.02, 0.10, 0.11), (0.28, 0.17, 0.02))))
        limb("scarf", [(lean - 0.085, 0.0, 1.475 - drop, 0.045, 0.05), (lean, -0.085, 1.45 - drop, 0.05, 0.04), (lean + 0.085, 0.0, 1.475 - drop, 0.045, 0.05)], [(0, 1), (1, 2)], sc, 1)
        box((lean + 0.05, -0.125, 1.30 - drop), (0.07, 0.03, 0.26), sc, ry=0.06)
    elif ex < 0.7:
        box((lean * .7, -0.100, 1.18 - drop), (0.035, 0.05, 0.50), mat("strap", (0.03, 0.022, 0.015)), ry=0.62)
    ph = [h for nme, h in ((pose, hr),) if nme.startswith("phone")]
    for h in ph:
        c = Vector(H(h)) + Vector((0, -0.03, 0.07))
        box(c, (0.078, 0.010, 0.150), mat("case", (0.01, 0.01, 0.01)))
        PHONES.append((i, c.x, c.z, scale))
        if i % 2 == 0:                                    # a torch lit at the back of the phone, seen from the road
            box(c + Vector((0.018, -0.008, 0.05)), (0.016, 0.006, 0.016), mat("torch", (1, 0.95, 0.85), 1.0))
    if pose == "cup":
        c = Vector(H(hr)) + Vector((0, -0.045, 0.03))
        box(c, (0.07, 0.07, 0.11), mat("cup", (0.40, 0.38, 0.34)))
    if scale != 1.0:
        e = bpy.data.objects.new("e", None)
        bpy.context.scene.collection.objects.link(e)
        for o in list(bpy.data.objects):
            if o.type == "MESH":
                o.parent = e
        e.scale = (scale,) * 3


def lerp(a, b, t):
    return a + (b - a) * t


PHONES = []
CAST = [("rest", 0), ("pockets", 0), ("cross", 0), ("phone", 0), ("clap", 0), ("fist", 0), ("both", 0), ("hips", 0),
        ("cup", 0), ("point", 0), ("phone2", 0), ("pockets", 0), ("rest", 0), ("cross", 0), ("phone", 0), ("clap", 0),
        ("lap", 1), ("chin", 1), ("cross", 1), ("cup", 1), ("lap", 1), ("phone", 1), ("clap", 1), ("lap", 1)]


def shoot(path, normal):
    sc = bpy.context.scene
    vl = bpy.context.view_layer
    if normal:
        m = bpy.data.materials.new("nrm")
        m.use_nodes = True
        nt = m.node_tree
        nt.nodes.clear()
        g = nt.nodes.new("ShaderNodeNewGeometry")
        v = nt.nodes.new("ShaderNodeVectorMath")
        v.operation = "MULTIPLY_ADD"
        # camera right is +X, up is +Z; the sheet's green points down
        v.inputs[1].default_value, v.inputs[2].default_value = (0.5, 0.5, -0.5), (0.5, 0.5, 0.5)
        e, o = nt.nodes.new("ShaderNodeEmission"), nt.nodes.new("ShaderNodeOutputMaterial")
        nt.links.new(g.outputs["Normal"], v.inputs[0])
        nt.links.new(v.outputs[0], e.inputs[0])
        nt.links.new(e.outputs[0], o.inputs[0])
        vl.material_override = m
    else:
        vl.material_override = None
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)


def load(path):
    im = bpy.data.images.load(path)
    im.colorspace_settings.name = "Non-Color"
    a = np.array(im.pixels[:], np.float32).reshape(im.size[1], im.size[0], 4)[::-1]
    bpy.data.images.remove(im)
    return a


def people():
    out = []
    for i, (pose, seated) in enumerate(CAST):
        if "--reuse" in sys.argv:                        # the photographs of the last run
            out.append(tuple(load(os.path.join(TMP, "%s%d.png" % (k, i))) for k in "cn"))
            continue
        bpy.ops.wm.read_factory_settings(use_empty=True)
        sc = bpy.context.scene
        r = random.Random(50 + i)
        person(i, pose, seated, r.uniform(0.93, 1.05), r.uniform(0.92, 1.12))
        w = bpy.data.worlds.new("w")
        sc.world = w
        w.use_nodes = True
        nt = w.node_tree
        bg = next(n for n in nt.nodes if n.type == "BACKGROUND")
        bg.inputs[0].default_value = (0.95, 0.97, 1.0, 1)
        # soft light, a little more from above: folds and arms shade the body, nothing else
        g, s, m = nt.nodes.new("ShaderNodeTexCoord"), nt.nodes.new("ShaderNodeSeparateXYZ"), nt.nodes.new("ShaderNodeMapRange")
        nt.links.new(g.outputs["Generated"], s.inputs[0])
        nt.links.new(s.outputs[2], m.inputs[0])
        m.inputs[1].default_value, m.inputs[2].default_value, m.inputs[3].default_value, m.inputs[4].default_value = -1, 1, 0.55, 1.45
        nt.links.new(m.outputs[0], bg.inputs[1])
        cd = bpy.data.cameras.new("c")
        cam = bpy.data.objects.new("c", cd)
        sc.collection.objects.link(cam)
        cd.type, cd.ortho_scale = "ORTHO", 2.3
        cam.location, cam.rotation_euler = (0, -5, 1.15), (math.pi / 2, 0, 0)
        sc.camera = cam
        sc.render.engine = "CYCLES"
        sc.cycles.device, sc.cycles.samples, sc.cycles.use_denoising = "CPU", 48, False
        sc.render.threads_mode, sc.render.threads = "FIXED", 6
        sc.render.resolution_x, sc.render.resolution_y = CW, CH
        sc.render.film_transparent = True
        sc.render.image_settings.file_format, sc.render.image_settings.color_mode = "PNG", "RGBA"
        sc.view_settings.view_transform = "Standard"
        a, b = os.path.join(TMP, "c%d.png" % i), os.path.join(TMP, "n%d.png" % i)
        shoot(a, False)
        sc.view_settings.view_transform = "Raw"
        shoot(b, True)
        out.append((load(a), load(b)))
        print("person", i, pose, flush=True)
    return out


def bleed(rgb, a, n=12):
    """Grows the colours outwards so filtering never pulls in the background."""
    c, w = rgb * a[..., None], a.copy()
    for _ in range(n):
        s, t = c.copy(), w.copy()
        for dy, dx in ((0, 1), (0, -1), (1, 0), (-1, 0)):
            s += np.roll(c, (dy, dx), (0, 1))
            t += np.roll(w, (dy, dx), (0, 1))
        k = (w < 0.5) & (t > 0)
        c[k] = s[k] / t[k][..., None]
        w[k] = 1.0
    k = w < 0.5
    c[k] = (0.02, 0.02, 0.022)
    return np.where(a[..., None] > 0.5, rgb, c)


def png(path, a):
    im = bpy.data.images.new("o", a.shape[1], a.shape[0], alpha=a.shape[2] == 4)
    im.colorspace_settings.name = "Non-Color"
    im.alpha_mode = "CHANNEL_PACKED"
    p = np.ones((a.shape[0], a.shape[1], 4), np.float32)
    p[..., :a.shape[2]] = a[..., :]
    im.pixels.foreach_set(p[::-1].ravel())
    im.filepath_raw, im.file_format = path, "PNG"
    im.save()


def seats(seed, fill=0.80):
    """Who sits where in one module: rows, x, cell, scale, random, how much it moves. People come in groups with gaps."""
    r = random.Random(seed)
    out = []
    pitch = 0.55
    xs = [0.3 + k * pitch for k in range(37)]
    xs = [x for x in xs if not (9.2 < x < 10.8) and x < 19.7]
    for row in range(10):
        full = r.uniform(fill - 0.22, fill + 0.10)
        k = 0
        while k < len(xs):
            if r.random() < full:
                n = r.choice((1, 2, 2, 3, 4, 5))
                up = r.random() < 0.30                    # a group stands up together
                for q in range(min(n, len(xs) - k)):
                    st = up and r.random() < 0.85 or r.random() < 0.06
                    cell = r.randrange(16) if st else 16 + r.randrange(8)
                    out.append((row, xs[k + q] + r.uniform(-0.07, 0.07), cell, r.uniform(0.94, 1.05), r.random(), r.uniform(0.5, 1.0) if st else r.uniform(0.0, 0.18)))
                k += n
            else:
                k += r.choice((1, 1, 2, 3))
    return out


ROWS, RD, RR, Z0, Y0 = 10, 0.85, 0.42, 1.6, -0.3        # the stand's own steps (metres)


def mesh(name, quads):
    """quads: 4 points (cm, seen from +Y: lower right, lower left, upper left, upper right), uv, uv1"""
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.scene.unit_settings.scale_length = 0.01
    me = bpy.data.meshes.new(name)
    me.from_pydata([p for q in quads for p in q[0]], [], [tuple(range(i * 4, i * 4 + 4)) for i in range(len(quads))])
    me.materials.append(bpy.data.materials.new("M_Crowd"))
    a, b = me.uv_layers.new(name="UVMap"), me.uv_layers.new(name="Life")
    a.data.foreach_set("uv", [c for q in quads for t in q[1] for c in t])
    b.data.foreach_set("uv", [c for q in quads for k in range(4) for c in (q[2][0], q[2][1] + (2.0 if q[0][k][2] > min(p[2] for p in q[0]) + 20 else 0.0))])
    me.update()
    me.normals_split_custom_set([(0.0, 0.94, 0.34)] * len(me.loops))      # lit from the front and above, whatever the card's own tilt
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.export_scene.fbx(filepath=os.path.join(HERE, "meshes", name + ".fbx"), use_selection=True, apply_unit_scale=True, apply_scale_options="FBX_SCALE_NONE",
                             axis_forward="-Z", axis_up="Y", object_types={"MESH"}, mesh_smooth_type="FACE", use_tspace=True, add_leaf_bones=False,
                             bake_anim=False, path_mode="STRIP", embed_textures=False)
    print(name, len(quads) * 2, "tris")


def card(x, y, z, w, h, cell, rn, mv, yaw=0.0, trim=(0.0, 1.0, 1.0)):
    """trim: left, right and top part of the cell that is used, to save empty pixels."""
    c, r = cell % 8, cell // 8
    u0, u1 = (c + trim[0]) / 8.0, (c + trim[1]) / 8.0
    v0, v1 = 1 - (r + 1) * 0.25, 1 - (r + 1) * 0.25 + 0.25 * trim[2]
    ca, sa = math.cos(yaw), math.sin(yaw)
    # a viewer at +Y sees +X on the left
    P = lambda t, zz: (x + t * ca, y + t * sa, z + zz)
    tr, tl = -(trim[1] - 0.5) * w, -(trim[0] - 0.5) * w
    return ([P(tr, 0), P(tl, 0), P(tl, h * trim[2]), P(tr, h * trim[2])], [(u1, v0), (u0, v0), (u0, v1), (u1, v1)], (rn, mv))


def plaza():
    # the plaza: same places, new people
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.fbx(filepath=os.path.join(ROOT, "assets-src", "environment", "setpieces", "plaza_arch", "SM_SP_Plaza_Crowd.fbx"))
    ob = [o for o in bpy.data.objects if o.type == "MESH"][0]
    me = ob.data
    bm = bmesh.new()
    bm.from_mesh(me)
    bmesh.ops.join_triangles(bm, faces=bm.faces[:], angle_face_threshold=0.05, angle_shape_threshold=3.2, cmp_uvs=True)
    bm.to_mesh(me)
    uv = me.uv_layers[0].data
    M = ob.matrix_world * 1.0
    k100 = 100.0 if max(abs(c) for v in me.vertices for c in (M @ v.co)) < 120 else 1.0
    quads, other = [], 0
    for p in me.polygons:
        if "Crowd" not in me.materials[p.material_index].name or len(p.vertices) != 4:
            other += 1
            continue
        co = [(M @ me.vertices[v].co) * k100 for v in p.vertices]
        u = [uv[i].uv.copy() for i in p.loop_indices]
        rn = rnd.random()
        cell = rnd.randrange(16)
        c, r = cell % 8, cell // 8
        us, vs = [q.x for q in u], [q.y for q in u]
        nu = [((c + (q.x - min(us)) / max(1e-6, max(us) - min(us))) / 8.0, 1 - (r + 1) * 0.25 + 0.25 * (q.y - min(vs)) / max(1e-6, max(vs) - min(vs))) for q in u]
        quads.append(([tuple(q) for q in co], nu, (rn, rnd.uniform(0.2, 0.8))))
    print("plaza cards", len(quads), "other faces", other)
    if quads:
        mesh("SM_Crowd_Plaza", quads)


def main():
    if "--plaza" in sys.argv:
        return plaza()
    C, A, G = np.zeros((N, N, 3), np.float32), np.zeros((N, N), np.float32), np.zeros((N, N), np.float32)
    NR = np.zeros((N, N, 2), np.float32) + 0.5
    ppl = people()
    boxes = []
    for i, (c, n) in enumerate(ppl):
        y, x = (i // 8) * CH, (i % 8) * CW
        a = c[..., 3]
        s = np.s_[y:y + CH, x:x + CW]
        # straight colour, then grown past the edge
        C[s] = bleed(np.clip(c[..., :3], 0, 1), a)
        A[s] = a
        q = np.dstack([n[..., 0], n[..., 2]])
        NR[s] = np.where(a[..., None] > 0.5, q, 0.5)
        G[s] = (np.min(c[..., :3], -1) > 0.88) * a
        on = a > 0.4
        cols, rows = np.where(on.any(0))[0], np.where(on.any(1))[0]
        boxes.append((max(0, cols[0] - 4) / CW, min(CW, cols[-1] + 5) / CW, min(1.0, (CH - rows[0] + 5) / CH)))
    # one crop per row of the sheet: the game moves whole modules along the row so that no two show the same people
    boxes = [(min(b[0] for b in boxes[i // 8 * 8:i // 8 * 8 + 8]), max(b[1] for b in boxes[i // 8 * 8:i // 8 * 8 + 8]), max(b[2] for b in boxes[i // 8 * 8:i // 8 * 8 + 8]))
             for i in range(len(boxes))]
    # two rows of a full stand for the distance: 20 m on 2048 px, 2.3 m on 256 px
    px = N / 20.0
    for k in range(2):
        y0 = 1536 + k * 256
        img, al = np.zeros((256, N, 3), np.float32) + np.array((0.17, 0.18, 0.20), np.float32), np.zeros((256, N), np.float32)
        # knees, seats and feet are one dark band; gaps between people stay open above it
        for (row, x, cell, sc, rn, mv) in sorted([q for q in seats(40 + k, 0.86) if q[0] in (0, 1)], key=lambda q: -q[0]):
            c = ppl[cell][0]
            w, h = int(1.15 * sc * px), 256
            hh = min(256, int(2.3 * sc * 256 / 2.3))
            yi, xi = (np.arange(hh) * CH / hh).astype(int), (np.arange(w) * CW / w).astype(int)
            sm = np.stack([c[np.clip(yi + d, 0, CH - 1)][:, np.clip(xi + e, 0, CW - 1)] for d in (0, 1) for e in (0, 1)]).mean(0)
            ix = (np.arange(w) + int((20.0 - x) * px - w / 2)) % N
            aa = sm[..., 3:4]
            t = 0.85 + 0.30 * rn
            img[256 - hh:, ix] = img[256 - hh:, ix] * (1 - aa) + sm[..., :3] * aa * t
            al[256 - hh:, ix] = np.maximum(al[256 - hh:, ix], aa[..., 0])
        f = np.clip((np.arange(256) - 150) / 40.0, 0, 1)[:, None]
        al = np.maximum(al, f)
        C[y0:y0 + 256] = bleed(img, al, 6)
        A[y0:y0 + 256] = al
    png(os.path.join(HERE, "textures", "T_Crowd_BC.png"), np.dstack([C, A]))
    png(os.path.join(HERE, "textures", "T_Crowd_N.png"), np.dstack([NR, G]))

    mesh("SM_Crowd_Card", [card(0, 0, 0, 115, 230, 0, 0.5, 1.0)])
    for nm, sd in (("A", 11), ("B", 23)):
        Q = []
        for row, x, cell, sc, rn, mv in seats(sd):
            y, z = (Y0 - row * RD) * 100, (Z0 + row * RR) * 100
            seated = cell >= 16
            # seated: the hips are on the seat, 36 cm back from the step's edge
            q = card(x * 100, y - (30 if seated else 10) + 8 * (rn - 0.5), z, 115 * sc, 230 * sc, cell, rn, mv, yaw=(rn - 0.5) * 0.5, trim=boxes[cell])
            q = ([(min(2000.0, max(0.0, p[0])), p[1], p[2]) for p in q[0]], q[1], q[2])
            Q.append(q)
        mesh("SM_Crowd_Stand_%s_LOD0" % nm, Q)
        S = []
        r = random.Random(sd)
        for row in range(ROWS):
            y, z = (Y0 - row * RD) * 100 - 20, (Z0 + row * RR) * 100
            k = row % 2
            v0 = 1 - (1536 + 256 * (k + 1)) / N
            u = r.random()
            for x0, x1 in ((0, 920), (1080, 2000)):
                S.append(([(x0, y, z), (x1, y, z), (x1, y, z + 230), (x0, y, z + 230)], [(u - x0 / 2000 + 1, v0), (u - x1 / 2000 + 1, v0), (u - x1 / 2000 + 1, v0 + 0.125), (u - x0 / 2000 + 1, v0 + 0.125)], (r.random(), 0.0)))
        mesh("SM_Crowd_Stand_%s_LOD1" % nm, S)

    plaza()


main()
