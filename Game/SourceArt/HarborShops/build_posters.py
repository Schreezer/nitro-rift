"""Eight tall advertising screens for the harbor (T_City_Posters_E.png, 4 x 2 cells of 512 x 1024). Invented products and names.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/HarborShops/build_posters.py
  python3 Game/SourceArt/HarborShops/build_posters.py          (lettering + atlas; ImageMagick, OFL fonts of assets-src/third_party)
"""
import math, os, sys, random, subprocess
HERE = os.path.dirname(os.path.abspath(__file__))
TMP = os.environ.get("POSTERS_TMP", "/Volumes/Codex Storage/Build Scratch/nitro-posters")
os.makedirs(TMP, exist_ok=True)
NAMES = ["cola", "scent", "sound", "watch", "rail", "bowl", "lens", "lamp"]

try:
    import bpy
except ImportError:
    bpy = None

if bpy:
    from mathutils import Vector
    sc = None

    def reset(bg0, bg1, strength=1.0):
        global sc
        bpy.ops.wm.read_factory_settings(use_empty=True)
        sc = bpy.context.scene
        w = bpy.data.worlds.new("w")
        sc.world = w
        w.use_nodes = True
        next(n for n in w.node_tree.nodes if n.type == "BACKGROUND").inputs[0].default_value = (0.02, 0.02, 0.03, 1)
        # backdrop with a vertical gradient that lights itself
        bpy.ops.mesh.primitive_plane_add(size=60, location=(0, 8, 0), rotation=(math.pi / 2, 0, 0))
        m = bpy.data.materials.new("bg")
        m.use_nodes = True
        nt = m.node_tree
        nt.nodes.clear()
        geo, sep = nt.nodes.new("ShaderNodeNewGeometry"), nt.nodes.new("ShaderNodeSeparateXYZ")
        rm, cr = nt.nodes.new("ShaderNodeMapRange"), nt.nodes.new("ShaderNodeValToRGB")
        em, out = nt.nodes.new("ShaderNodeEmission"), nt.nodes.new("ShaderNodeOutputMaterial")
        rm.inputs[1].default_value, rm.inputs[2].default_value = -4.5, 4.5
        cr.color_ramp.elements[0].color, cr.color_ramp.elements[1].color = (*bg0, 1), (*bg1, 1)
        em.inputs[1].default_value = strength
        L = nt.links.new
        L(geo.outputs["Position"], sep.inputs[0]); L(sep.outputs[2], rm.inputs[0]); L(rm.outputs[0], cr.inputs[0]); L(cr.outputs[0], em.inputs[0]); L(em.outputs[0], out.inputs[0])
        bpy.context.object.data.materials.append(m)

    def mat(c, rough=0.3, metal=0.0, em=0.0, trans=0.0):
        m = bpy.data.materials.new("m")
        m.use_nodes = True
        b = next(n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
        for k, v in (("Base Color", (*c, 1)), ("Roughness", rough), ("Metallic", metal), ("Emission Color", (*c, 1)), ("Emission Strength", em), ("Transmission Weight", trans)):
            b.inputs[k].default_value = v
        return m

    def add(o, m, smooth=True, bevel=0.0, parent=None):
        o.data.materials.append(m)
        if bevel:
            b = o.modifiers.new("b", "BEVEL"); b.width = bevel; b.segments = 4
        if smooth:
            for p in o.data.polygons:
                p.use_smooth = True
            o.modifiers.new("e", "EDGE_SPLIT").split_angle = math.radians(40)
        if parent:
            o.parent = parent
        return o

    def cyl(r, h, loc, m, rot=(0, 0, 0), bevel=0.0, v=96, **k):
        bpy.ops.mesh.primitive_cylinder_add(radius=r, depth=h, location=loc, rotation=rot, vertices=v)
        return add(bpy.context.object, m, True, bevel, **k)

    def box(s, loc, m, rot=(0, 0, 0), bevel=0.0, **k):
        bpy.ops.mesh.primitive_cube_add(size=1, location=loc, rotation=rot)
        o = bpy.context.object; o.scale = s
        bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
        return add(o, m, bevel > 0, bevel, **k)

    def ball(r, loc, m, s=(1, 1, 1), **k):
        bpy.ops.mesh.primitive_uv_sphere_add(radius=r, location=loc, segments=48, ring_count=24)
        o = bpy.context.object; o.scale = s
        return add(o, m, **k)

    def torus(R, r, loc, m, rot=(0, 0, 0), **k):
        bpy.ops.mesh.primitive_torus_add(major_radius=R, minor_radius=r, location=loc, rotation=rot, major_segments=96, minor_segments=24)
        return add(bpy.context.object, m, **k)

    def lathe(prof, loc, m, rot=(0, 0, 0), n=96, **k):
        v = [(r * math.cos(2 * math.pi * i / n), r * math.sin(2 * math.pi * i / n), z) for r, z in prof for i in range(n)]
        f = [(a * n + i, a * n + (i + 1) % n, (a + 1) * n + (i + 1) % n, (a + 1) * n + i) for a in range(len(prof) - 1) for i in range(n)]
        me = bpy.data.meshes.new("l"); me.from_pydata(v, [], f)
        o = bpy.data.objects.new("l", me); sc.collection.objects.link(o); o.location = loc; o.rotation_euler = rot
        return add(o, m, **k)

    def light(loc, power, size, col=(1, 1, 1), at=(0, 0, 0)):
        l = bpy.data.lights.new("a", "AREA"); l.energy, l.size, l.color = power, size, col
        o = bpy.data.objects.new("a", l); o.location = loc
        o.rotation_euler = (Vector(at) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
        sc.collection.objects.link(o)

    def shoot(name, cam=(0, -9, 0.3), at=(0, 0, 0), lens=42):
        c = bpy.data.cameras.new("c"); o = bpy.data.objects.new("c", c); sc.collection.objects.link(o); sc.camera = o
        c.lens, c.sensor_fit = lens, "HORIZONTAL"
        o.location = cam; o.rotation_euler = (Vector(at) - Vector(cam)).to_track_quat("-Z", "Y").to_euler()
        sc.render.engine = "CYCLES"; sc.cycles.samples = 96; sc.cycles.use_denoising = True
        sc.render.threads_mode, sc.render.threads = "FIXED", 4
        sc.render.resolution_x, sc.render.resolution_y = 512, 1024
        sc.view_settings.view_transform = "AgX"
        sc.view_settings.look = "AgX - Punchy"
        sc.render.filepath = os.path.join(TMP, name + ".png")
        bpy.ops.render.render(write_still=True)

    # ---- 1 soda can in a splash of beads
    reset((0.9, 0.18, 0.02), (1.0, 0.62, 0.05), 1.1)
    al = mat((0.9, 0.9, 0.92), 0.18, 1.0)
    tilt = (0.12, 0.28, 0)
    e = bpy.data.objects.new("e", None); sc.collection.objects.link(e)
    lathe([(0.0, -1.95), (0.78, -1.95), (0.9, -1.8), (1.0, -1.62), (1.0, 1.55), (0.86, 1.82), (0.84, 1.9), (0.88, 1.95), (0.82, 1.95), (0.78, 1.8), (0, 1.8)], (0, 0, 0), al, parent=e)
    cyl(1.005, 2.7, (0, 0, 0), mat((0.02, 0.10, 0.34), 0.22, 0.6), parent=e)
    for k in range(3):
        torus(1.0, 0.045, (0, 0, -1.0 + k * 0.17), mat((1.0, 0.78, 0.1), 0.3, 0.4), parent=e)
    e.rotation_euler = tilt
    random.seed(3)
    for i in range(130):
        a, r = random.random() * 6.28, 1.25 + random.random() ** 2 * 1.9
        ball(0.03 + random.random() ** 3 * 0.16, (r * math.cos(a), r * math.sin(a) * 0.7 - 0.2, random.uniform(-3, 2.6)), mat((1.0, 0.9, 0.75), 0.05, 0.0, 0.0, 0.7))
    light((-4, -5, 4), 900, 3); light((4, -3, 1), 500, 2, (1, 0.8, 0.5)); light((0, 4, 5), 500, 3, (1, 0.6, 0.3))
    shoot("cola", lens=58)

    # ---- 2 perfume bottle on black water
    reset((0.02, 0.0, 0.05), (0.32, 0.03, 0.30), 0.9)
    box((1.9, 0.75, 2.3), (0, 0, -0.35), mat((0.85, 0.35, 0.65), 0.04, 0, 0, 1.0), bevel=0.12)
    box((1.55, 0.45, 1.7), (0, 0, -0.5), mat((1.0, 0.42, 0.25), 0.1, 0, 0.35), bevel=0.08)
    cyl(0.34, 0.3, (0, 0, 0.95), mat((0.95, 0.7, 0.35), 0.15, 1.0), bevel=0.03)
    box((0.95, 0.75, 0.8), (0, 0, 1.5), mat((0.95, 0.72, 0.4), 0.12, 1.0), bevel=0.06)
    box((40, 20, 0.02), (0, 0, -1.52), mat((0.01, 0.01, 0.02), 0.06))
    light((-3, -4, 4), 500, 1.5, (1, 0.8, 0.9)); light((4, -1, 1), 700, 2.5, (0.6, 0.3, 1)); light((0, 3, 3), 600, 2, (1, 0.3, 0.6))
    shoot("scent", cam=(0, -9, 0.9), lens=64)

    # ---- 3 headphones
    reset((0.0, 0.16, 0.30), (0.02, 0.62, 0.62), 0.9)
    dk, ac = mat((0.02, 0.02, 0.025), 0.35), mat((0.95, 0.96, 0.98), 0.25)
    e = bpy.data.objects.new("e", None); sc.collection.objects.link(e)
    band = torus(1.35, 0.13, (0, 0, 0.15), ac, (math.pi / 2, 0, 0), parent=e); band.scale = (1, 1.12, 1.9)
    pad = torus(1.33, 0.12, (0, 0, 0.10), dk, (math.pi / 2, 0, 0), parent=e); pad.scale = (0.92, 1.03, 1.6)
    box((3.4, 1.2, 2.2), (0, 0, -1.55), mat((0.02, 0.62, 0.62), 1.0), parent=e).hide_render = True
    for s in (-1, 1):
        cyl(0.72, 0.42, (s * 1.36, 0, -0.55), ac, (0, math.pi / 2, 0), 0.12, parent=e)
        torus(0.5, 0.21, (s * 1.08, 0, -0.55), dk, (0, math.pi / 2, 0), parent=e)
        cyl(0.42, 0.04, (s * 1.59, 0, -0.55), mat((1.0, 0.25, 0.1), 0.3, 0, 1.2), (0, math.pi / 2, 0), parent=e)
    e.rotation_euler = (0.08, 0.0, 0.75)
    light((-4, -5, 4), 800, 3); light((4, -3, 0), 400, 2, (0.6, 0.9, 1)); light((0, 4, 4), 700, 2, (0.4, 1, 1))
    shoot("sound", at=(0, 0, -0.1), lens=66)

    # ---- 4 watch face
    reset((0.015, 0.015, 0.02), (0.07, 0.075, 0.09), 1.0)
    st, wh = mat((0.7, 0.68, 0.64), 0.2, 1.0), mat((0.9, 0.9, 0.86), 0.4, 0, 0.7)
    e = bpy.data.objects.new("e", None); sc.collection.objects.link(e)
    r90 = (math.pi / 2, 0, 0)
    cyl(1.7, 0.45, (0, 0.1, 0), st, r90, 0.08, parent=e)
    cyl(1.5, 0.05, (0, -0.14, 0), mat((0.01, 0.05, 0.09), 0.35, 0.5), r90, parent=e)
    torus(1.56, 0.09, (0, -0.15, 0), mat((0.95, 0.6, 0.2), 0.2, 1.0), r90, parent=e)
    for i in range(60):
        a = i * math.pi / 30
        w, h = (0.07, 0.24) if i % 5 == 0 else (0.018, 0.1)
        box((w, 0.03, h), (1.27 * math.sin(a), -0.19, 1.27 * math.cos(a)), wh, (0, a, 0), parent=e)
    for a, l, w in ((-0.95, 0.75, 0.08), (0.62, 1.1, 0.055)):
        box((w, 0.03, l), (l / 2 * math.sin(a), -0.24, l / 2 * math.cos(a)), wh, (0, a, 0), parent=e)
    box((0.02, 0.02, 1.35), (0.45 * math.sin(2.5), -0.28, 0.45 * math.cos(2.5)), mat((1, 0.25, 0.05), 0.4, 0, 2.0), (0, 2.5, 0), parent=e)
    cyl(0.09, 0.12, (0, -0.24, 0), st, r90, parent=e)
    cyl(0.17, 0.35, (1.88, 0.1, 0), st, (0, math.pi / 2, 0), 0.03, parent=e)
    for s in (-1, 1):
        for k in range(5):
            box((1.35 - 0.05 * k, 0.32, 0.42), (0, 0.22 + 0.06 * k * k, s * (1.85 + 0.46 * k)), st if k % 2 else mat((0.45, 0.44, 0.42), 0.35, 1.0), (s * -0.12 * k, 0, 0), 0.05, parent=e)
    e.rotation_euler = (0.1, 0.12, 0.28)
    light((-4, -5, 4), 500, 2.5); light((4, -4, -1), 250, 2, (1, 0.7, 0.4)); light((1, 3, 5), 500, 2, (0.5, 0.7, 1))
    shoot("watch", lens=50)

    # ---- 5 coast railway at dusk
    reset((1.0, 0.36, 0.12), (0.18, 0.09, 0.42), 1.0)
    ball(1.15, (0.5, 7, 0.4), mat((1.0, 0.75, 0.35), 1, 0, 3.0))
    for k, (y, h, c) in enumerate(((6, 0.1, (0.30, 0.10, 0.28)), (5, -0.7, (0.18, 0.06, 0.2)), (4, -1.6, (0.09, 0.03, 0.12)))):
        random.seed(20 + k)
        x, pts = -14.0, []
        while x < 14:
            pts.append((x, y, h + random.uniform(-0.1, 0.9))); x += random.uniform(0.4, 1.1)
        n = len(pts)
        me = bpy.data.meshes.new("r"); me.from_pydata(pts + [(p[0], y, -30) for p in pts], [], [(i, i + 1, n + i + 1, n + i) for i in range(n - 1)])
        o = bpy.data.objects.new("r", me); sc.collection.objects.link(o); add(o, mat(c, 1, 0, 0.6), False)
    e = bpy.data.objects.new("e", None); sc.collection.objects.link(e)
    for k in range(4):
        box((1.0, 3.1, 1.15), (0, k * 3.2, 0), mat((0.92, 0.93, 0.95), 0.25, 0.2), bevel=0.16, parent=e)
        box((1.03, 2.8, 0.34), (0, k * 3.2, 0.18), mat((1.0, 0.8, 0.45), 0.2, 0, 2.2), parent=e)
        box((1.04, 3.0, 0.1), (0, k * 3.2, -0.25), mat((0.9, 0.12, 0.08), 0.3), parent=e)
    box((0.8, 0.1, 0.42), (0, -1.56, 0.2), mat((0.02, 0.03, 0.05), 0.05), parent=e)
    for s in (-0.32, 0.32):
        cyl(0.08, 0.06, (s, -1.58, -0.28), mat((1, 0.95, 0.8), 0.2, 0, 14), r90, parent=e)
    e.rotation_euler = (0, 0, -0.42); e.location = (-0.5, -2.2, -1.75)
    box((2.0, 40, 0.3), (2.1, 6, -2.55), mat((0.12, 0.1, 0.14), 0.8), (0, 0, -0.42))
    light((-5, -6, 3), 700, 3, (1, 0.7, 0.5)); light((5, -2, 3), 300, 3, (0.6, 0.5, 1))
    shoot("rail", cam=(0, -9, 0.6), lens=36)

    # ---- 6 noodle bowl
    reset((0.55, 0.02, 0.02), (0.85, 0.07, 0.03), 0.9)
    lathe([(0, -0.95), (0.62, -0.95), (0.66, -0.75), (1.1, -0.5), (1.55, 0.05), (1.72, 0.55), (1.66, 0.55), (1.45, 0.1), (0, 0.1)], (0, 0, -0.6), mat((0.02, 0.05, 0.10), 0.15), rot=(0.5, 0, 0))
    e = bpy.data.objects.new("e", None); sc.collection.objects.link(e); e.location = (0, -0.18, -0.24); e.rotation_euler = (0.5, 0, 0)
    cyl(1.6, 0.04, (0, 0, 0), mat((0.75, 0.33, 0.08), 0.08), parent=e)
    random.seed(5)
    for i in range(46):
        torus(random.uniform(0.35, 0.8), 0.045, (random.uniform(-0.7, 0.35), random.uniform(-0.5, 0.5), 0.04 + random.random() * 0.1), mat((0.98, 0.82, 0.42), 0.35), (random.uniform(-0.12, 0.12), random.uniform(-0.12, 0.12), 0), parent=e)
    for x, y in ((0.75, 0.55), (0.95, 0.0)):
        ball(0.36, (x, y, 0.12), mat((0.97, 0.95, 0.9), 0.3), (1, 1.2, 0.5), parent=e); ball(0.19, (x, y - 0.02, 0.24), mat((1.0, 0.45, 0.04), 0.2), (1, 1, 0.5), parent=e)
    for i in range(3):
        cyl(0.42, 0.06, (-0.35 + i * 0.3, 0.75 - i * 0.1, 0.24 + i * 0.03), mat((0.72, 0.3, 0.2), 0.4), (0.25, 0.1, 0), parent=e)
    for i in range(40):
        torus(0.055, 0.02, (random.uniform(-0.9, 0.6), random.uniform(-0.9, 0.3), 0.22), mat((0.15, 0.55, 0.08), 0.4), (random.random(), random.random(), 0), parent=e)
    for s in (0, 0.16):
        cyl(0.035, 3.6, (0.5 + s, 0.2, 1.75), mat((0.05, 0.03, 0.03), 0.3), (0.35, 0.32, 0))
    light((-4, -5, 5), 900, 2.5, (1, 0.9, 0.8)); light((4, -2, 3), 400, 2, (1, 0.6, 0.3))
    shoot("bowl", at=(0, 0, 0.2), lens=66)

    # ---- 7 camera lens
    reset((0.03, 0.02, 0.12), (0.16, 0.10, 0.55), 1.0)
    e = bpy.data.objects.new("e", None); sc.collection.objects.link(e)
    bk = mat((0.015, 0.015, 0.018), 0.35, 0.3)
    for r, h, y in ((1.7, 1.0, 1.2), (1.55, 0.8, 0.35), (1.75, 0.7, -0.35)):
        cyl(r, h, (0, y, 0), bk, r90, 0.06, parent=e)
    for i in range(48):
        a = i * math.pi / 24
        box((0.12, 0.62, 0.08), (1.76 * math.sin(a), -0.35, 1.76 * math.cos(a)), bk, (0, a, 0), parent=e)
    torus(1.55, 0.05, (0, -0.72, 0), mat((1.0, 0.3, 0.08), 0.3, 0, 1.0), r90, parent=e)
    for r, y, c in ((1.45, -0.6, (0.05, 0.02, 0.2)), (1.1, -0.68, (0.25, 0.05, 0.4)), (0.7, -0.74, (0.02, 0.25, 0.4))):
        ball(r, (0, y + 0.35, 0), mat(c, 0.03, 0.6), (1, 0.32, 1), parent=e)
    e.rotation_euler = (0.12, 0, 0.5)
    light((-4, -6, 4), 1200, 1.2); light((3, -6, -1), 500, 0.8, (0.4, 0.8, 1)); light((3, 3, 4), 900, 2, (0.6, 0.4, 1))
    shoot("lens", lens=62)

    # ---- 8 a street lantern festival
    reset((0.015, 0.02, 0.07), (0.05, 0.10, 0.26), 1.0)
    random.seed(9)
    for i in range(34):
        y = random.uniform(-1, 7); k = 1.0 - 0.05 * y
        x, z, s = random.uniform(-0.23, 0.23) * (y + 9), random.uniform(-0.36, 0.30) * (y + 9), random.uniform(0.22, 0.42)
        c = random.choice([(1.0, 0.36, 0.06), (1.0, 0.55, 0.15), (1.0, 0.2, 0.08)])
        lathe([(0.0, -1.0), (0.55, -1.0), (0.95, 0.2), (1.0, 0.75), (0.8, 1.05), (0, 1.1)], (x, y, z), mat(c, 0.8, 0, 1.6), rot=(random.uniform(-0.15, 0.15), random.uniform(-0.15, 0.15), 0)).scale = (s, s, s * 1.15)
    light((0, -6, 0), 60, 4)
    shoot("lamp")
    print("POSTERS RENDERED")
else:
    FONTS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "assets-src", "third_party", "fonts"))
    F = {"b": "bungee/Bungee-Regular.ttf", "r": "righteous/Righteous-Regular.ttf", "c": "chakrapetch/ChakraPetch-Bold.ttf",
         "k": "kanit/Kanit-BlackItalic.ttf", "p": "pacifico/Pacifico-Regular.ttf"}
    # name -> [(text, font, size, colour, gravity, y)]
    T = {"cola": [("ZULVO", "k", 128, "#FFFFFF", "north", 40), ("COLD. LOUD. ORANGE.", "c", 36, "#5A1200", "south", 60)],
         "scent": [("Nuit Neuf", "p", 88, "#FFD9EC", "north", 70), ("EAU DE NEON", "c", 34, "#FF9FD0", "north", 200)],
         "sound": [("MUFFL", "b", 108, "#FFFFFF", "north", 60), ("hear less city", "r", 46, "#D8FFFB", "south", 64)],
         "watch": [("MERIDIEM", "c", 74, "#EFE6D6", "north", 54), ("LATE IS A STYLE", "c", 34, "#E2A152", "south", 56)],
         "rail": [("SALT COAST", "r", 76, "#FFF3E0", "north", 64), ("NIGHT TRAINS DAILY", "c", 38, "#FFD08A", "south", 60)],
         "bowl": [("TALL BOWL", "b", 70, "#FFE7B0", "north", 56), ("OPEN TILL SUNRISE", "k", 42, "#FFFFFF", "south", 60)],
         "lens": [("SEEN.", "k", 150, "#FFFFFF", "north", 40), ("ORRIN OPTICAL", "c", 42, "#B9A8FF", "south", 60)],
         "lamp": [("LANTERN", "r", 92, "#FFE2B8", "north", 60), ("WEEK ON THE QUAY", "c", 40, "#FFB46A", "south", 60)]}
    cells = []
    for n in NAMES:
        out = os.path.join(TMP, n + "_t.png")
        cmd = ["magick", os.path.join(TMP, n + ".png")]
        for text, f, size, col, grav, y in T[n]:
            cmd += ["-gravity", grav, "-font", os.path.join(FONTS, F[f]), "-pointsize", str(size), "-fill", col, "-annotate", "+0+%d" % y, text]
        subprocess.run(cmd + ["-depth", "8", out], check=True)
        cells.append(out)
    subprocess.run(["magick", "montage", *cells, "-tile", "4x2", "-geometry", "+0+0", "-depth", "8", "-define", "png:color-type=2", os.path.join(HERE, "T_City_Posters_E.png")], check=True)
    print("posters done")
