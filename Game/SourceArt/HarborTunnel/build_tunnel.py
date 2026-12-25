"""Lining of the harbor's bay tunnel: walls and ceiling of one 25 m bay (light rib to light rib), with the tunnel's own light
baked in: the track's white ceiling strips, sodium ribs and the guide line at the kerb, plus a row of white luminaires under the cable tray.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/HarborTunnel/build_tunnel.py

  T_City_TunnelLiner.png        2048 x 2048: rows 0-639 wall A, 640-1279 wall B (25 x 7.8 m each), 1280-2047 half the ceiling
  SM_City_TunnelWall_A / _B / _C  A telephone and hose bay, B escape door, C plain (A without its furniture), local X along the wall, front toward local +Y (UE), z 0 at the road
  *_5m                          5 m of the same, for the mouths and where the road crests
  SM_City_TunnelCeiling         half the width (10 m), z 0 at the ceiling, local +Y (UE) from the crown to the wall
"""
import sys
sys.dont_write_bytecode = True
import bpy, math, os, random
from mathutils import Vector
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
TMP = os.environ.get("TUNNEL_TMP", "/Volumes/Codex Storage/Build Scratch/nitro-tunnel")
os.makedirs(TMP, exist_ok=True)
os.makedirs(os.path.join(HERE, "meshes"), exist_ok=True)
HW, H, BAY = 10.0, 7.6, 25.0
SAMPLES = int(os.environ.get("TUNNEL_SAMPLES", "128"))
CYAN, WHITE = (0.05, 0.75, 1.0), (1.0, 0.86, 0.66)
STRIP, SODIUM = (1.0, 0.93, 0.82), (1.0, 0.50, 0.16)      # ApexTrack.cpp: TunnelStripMID, TunnelRibMID
sc = None
mats = {}


def reset():
    global sc
    bpy.ops.wm.read_factory_settings(use_empty=True)
    mats.clear()
    sc = bpy.context.scene
    w = bpy.data.worlds.new("w")
    sc.world = w
    w.use_nodes = True
    next(n for n in w.node_tree.nodes if n.type == "BACKGROUND").inputs[0].default_value = (0.012, 0.012, 0.02, 1)


def paint(name, col, dirt=0.35, scale=0.7, streak=0.5, rough=0.8):
    """Matte paint with soot: large soft patches and streaks that run down."""
    if name in mats:
        return mats[name]
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    b = next(n for n in nt.nodes if n.type == "BSDF_PRINCIPLED")
    b.inputs["Roughness"].default_value = rough
    geo = nt.nodes.new("ShaderNodeNewGeometry")

    def noise(sv, detail):
        mp = nt.nodes.new("ShaderNodeMapping")
        mp.inputs["Scale"].default_value = sv
        nt.links.new(geo.outputs["Position"], mp.inputs[0])
        n = nt.nodes.new("ShaderNodeTexNoise")
        n.inputs["Detail"].default_value = detail
        nt.links.new(mp.outputs[0], n.inputs["Vector"])
        r = nt.nodes.new("ShaderNodeMapRange")
        r.inputs[1].default_value, r.inputs[2].default_value = 0.36, 0.86
        nt.links.new(n.outputs[0], r.inputs[0])
        return r
    big, run = noise((scale, scale, scale), 6), noise((5.0, 5.0, 0.35), 4)
    a = nt.nodes.new("ShaderNodeMath")
    a.operation = "MULTIPLY_ADD"
    nt.links.new(run.outputs[0], a.inputs[0])
    a.inputs[1].default_value = streak
    nt.links.new(big.outputs[0], a.inputs[2])
    f = nt.nodes.new("ShaderNodeMath")
    f.operation = "MULTIPLY"
    f.use_clamp = True
    f.inputs[1].default_value = dirt
    nt.links.new(a.outputs[0], f.inputs[0])
    mx = nt.nodes.new("ShaderNodeMix")
    mx.data_type = "RGBA"
    ca = [i for i in mx.inputs if i.type == "RGBA"]
    ca[0].default_value = (*col, 1)
    ca[1].default_value = (col[0] * 0.16, col[1] * 0.14, col[2] * 0.12, 1)
    nt.links.new(f.outputs[0], next(i for i in mx.inputs if i.type == "VALUE"))
    nt.links.new(next(o for o in mx.outputs if o.type == "RGBA"), b.inputs["Base Color"])
    mats[name] = m
    return m


def glow(name, col, power):
    if name in mats:
        return mats[name]
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    nt.nodes.clear()
    e, o = nt.nodes.new("ShaderNodeEmission"), nt.nodes.new("ShaderNodeOutputMaterial")
    e.inputs[0].default_value, e.inputs[1].default_value = (*col, 1), power
    nt.links.new(e.outputs[0], o.inputs[0])
    mats[name] = m
    return m


def box(c, s, m, bevel=0.0, hide=False):
    bpy.ops.mesh.primitive_cube_add(size=1, location=c)
    o = bpy.context.object
    o.scale = s
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    o.data.materials.append(m)
    if bevel:
        b = o.modifiers.new("b", "BEVEL")
        b.width, b.segments = bevel, 2
    if hide:
        o.visible_camera = False
    return o


def tube(a, b, r, m, hide=False):
    a, b = Vector(a), Vector(b)
    bpy.ops.mesh.primitive_cylinder_add(radius=r, depth=(b - a).length, location=(a + b) / 2, vertices=12)
    o = bpy.context.object
    o.rotation_euler = (b - a).to_track_quat("Z", "Y").to_euler()
    o.data.materials.append(m)
    bpy.ops.object.shade_smooth()
    return o


def text(s, loc, size, m):
    bpy.ops.object.text_add(location=loc, rotation=(math.pi / 2, 0, 0))
    o = bpy.context.object
    o.data.body, o.data.size, o.data.extrude = s, size, 0.004
    o.data.align_x, o.data.align_y = "CENTER", "CENTER"
    o.data.materials.append(m)


def tunnel_light():
    """What the track itself lights the tunnel with (seen only by the light, never by the camera)."""
    x0, x1 = -2 * BAY, 3 * BAY
    cx, L = (x0 + x1) / 2, x1 - x0
    w, o, c = glow("strip", STRIP, 6.0), glow("sodium", SODIUM, 7.0), glow("cyan", CYAN, 3.0)
    for s in (-1, 1):
        box((cx, s * (HW - 0.12), 0.365), (L, 0.02, 0.13), c, hide=True)          # the guide line at the kerb
        box((cx, s * 4.2, H - 0.03), (L, 0.5, 0.02), w, hide=True)
    box((cx, 0, H - 0.03), (L, 0.2, 0.02), o, hide=True)
    for k in range(-2, 4):
        for s in (-1, 1):
            box((k * BAY, s * (HW - 0.12), H / 2), (0.16, 0.18, H), o, hide=True)
        box((k * BAY, 0, H - 0.1), (0.16, 2 * HW, 0.18), o, hide=True)
    # road and far wall, for the bounce
    box((cx, 0, -0.1), (L, 2 * HW, 0.2), paint("road", (0.05, 0.05, 0.055)), hide=True)
    box((cx, -HW - 0.2, H / 2), (L, 0.4, H), paint("far", (0.3, 0.31, 0.32)), hide=True)


def wall(variant):
    """The wall at y = HW, bay x 0..25, repeated into the neighbours for the light."""
    enamel, enamel2 = paint("enamel", (0.62, 0.64, 0.62)), paint("enamel2", (0.55, 0.58, 0.58), 0.5)
    band = paint("band", (0.05, 0.16, 0.2), 0.3)
    acous, dark = paint("acous", (0.2, 0.21, 0.23), 0.4), paint("dark", (0.045, 0.045, 0.05), 0.2)
    conc, metal = paint("conc", (0.32, 0.3, 0.28), 0.7), paint("metal", (0.3, 0.31, 0.33), 0.5)
    hole = paint("hole", (0.01, 0.01, 0.012), 0.0)
    lamp = glow("lamp", WHITE, 60.0)
    rnd = random.Random(7 if variant == "A" else 21)
    box((BAY / 2, HW + 0.2, H / 2), (5 * BAY, 0.4, H + 1), conc)
    box((BAY / 2, HW - 0.1, 0.24), (5 * BAY, 0.24, 0.5), conc, 0.03)                       # kerb
    for k in range(-20, 30):
        x = k * 2.5 + 1.25
        inside = 0 <= k < 10
        door = variant == "B" and k == 4
        # two courses of enamel panels, a dark dado line between them
        for z0, z1, m in ((0.52, 1.62, enamel2), (1.66, 1.86, band), (1.9, 3.74, enamel)):
            if door and z1 > 0.6:
                continue
            o = box((x, HW - 0.05, (z0 + z1) / 2), (2.47, 0.06, z1 - z0), m, 0.012)
            if inside and m is not band and rnd.random() < 0.2:
                o.data.materials[0] = paint("enamel_new", (0.7, 0.71, 0.68), 0.12) if rnd.random() < 0.5 else paint("enamel_old", (0.44, 0.43, 0.38), 0.6)
            if inside:
                for ex in (-1.15, 1.15):
                    for ez in (z0 + 0.07, z1 - 0.07):
                        tube((x + ex, HW - 0.075, ez), (x + ex, HW - 0.1, ez), 0.018, metal)
        # sound-absorbing cassettes above, framed
        box((x, HW - 0.05, 5.2), (2.42, 0.05, 2.36), acous, 0.012)
        box((x, HW - 0.05, 7.08), (2.42, 0.05, 0.7), acous, 0.012)
        if inside:
            for i in range(1, 12):
                box((x, HW - 0.08, 4.02 + i * 0.196), (2.3, 0.012, 0.05), hole)
        for ex in (-1.25,):
            box((x + ex, HW - 0.07, 5.55), (0.07, 0.1, 3.2), metal, 0.01)
        # cable tray on brackets, cables, conduits below
        box((x - 1.25, HW - 0.2, 6.5), (0.06, 0.4, 0.05), metal)
        if k % 2 == 0:                                                                     # luminaires, every 5 m
            box((x, HW - 0.28, 6.33), (1.5, 0.2, 0.1), dark, 0.02)
            box((x, HW - 0.3, 6.27), (1.36, 0.14, 0.03), lamp)
    box((BAY / 2, HW - 0.2, 6.56), (5 * BAY, 0.36, 0.03), metal)
    box((BAY / 2, HW - 0.385, 6.62), (5 * BAY, 0.015, 0.14), metal)
    for i, r in enumerate((0.035, 0.028, 0.045, 0.03)):
        tube((-BAY, HW - 0.33 + i * 0.075, 6.62 + r + 0.05), (2 * BAY, HW - 0.33 + i * 0.075, 6.62 + r + 0.05), r, dark if i % 2 else paint("cable", (0.35, 0.09, 0.03), 0.3))
    for z, r in ((4.16, 0.03), (4.26, 0.03)):
        tube((-BAY, HW - 0.12, z), (2 * BAY, HW - 0.12, z), r, metal)
    if variant == "A":
        # emergency telephone and hose cabinets
        red, orange = paint("red", (0.55, 0.03, 0.02), 0.25), paint("orange", (0.8, 0.22, 0.02), 0.2)
        box((6.9, HW - 0.14, 1.55), (1.0, 0.18, 1.7), orange, 0.03)
        box((6.9, HW - 0.235, 1.75), (0.7, 0.02, 0.9), hole)
        box((6.9, HW - 0.3, 2.72), (1.0, 0.24, 0.42), glow("sosw", (1.0, 0.42, 0.06), 3.2), 0.02)
        text("SOS", (6.9, HW - 0.43, 2.72), 0.42, hole)
        box((8.3, HW - 0.14, 1.4), (1.1, 0.18, 1.3), red, 0.03)
        for z in (1.0, 1.4, 1.8):
            box((8.3, HW - 0.24, z), (0.9, 0.012, 0.03), hole)
        # junction boxes and a conduit drop
        for x in (13.1, 18.4):
            box((x, HW - 0.13, 4.75), (0.5, 0.16, 0.7), metal, 0.02)
            tube((x, HW - 0.13, 5.0), (x, HW - 0.13, 6.5), 0.025, metal)
    else:
        # escape door in a lit frame
        x = 11.25
        box((x, HW - 0.02, 1.9), (2.47, 0.05, 2.9), paint("green", (0.03, 0.24, 0.12), 0.25))
        for ex in (-1.17, 1.17):
            box((x + ex, HW - 0.09, 1.95), (0.12, 0.14, 2.9), glow("gr", (0.1, 1.0, 0.35), 2.2))
        box((x, HW - 0.09, 3.42), (2.46, 0.14, 0.12), glow("gr", (0.1, 1.0, 0.35), 2.2))
        box((x, HW - 0.07, 1.68), (1.5, 0.08, 2.3), paint("doorl", (0.5, 0.53, 0.5), 0.3), 0.02)
        box((x, HW - 0.12, 2.2), (0.5, 0.02, 0.6), glow("wind", (0.8, 1.0, 0.8), 1.3))
        box((x + 0.55, HW - 0.14, 1.5), (0.12, 0.05, 0.3), metal)
        box((x, HW - 0.16, 3.1), (1.7, 0.16, 0.46), glow("exit", (0.04, 0.62, 0.22), 1.6), 0.02)
        text("EXIT", (x, HW - 0.25, 3.1), 0.42, glow("exitw", (1, 1, 1), 2.6))
        # louvred vents
        for vx in (3.75, 21.25):
            box((vx, HW - 0.1, 5.2), (1.9, 0.08, 1.9), metal, 0.02)
            for i in range(9):
                o = box((vx, HW - 0.16, 4.4 + i * 0.2), (1.7, 0.02, 0.13), dark)
                o.rotation_euler[0] = 0.6
        red = paint("red", (0.55, 0.03, 0.02), 0.25)
        tube((-BAY, HW - 0.17, 4.5), (2 * BAY, HW - 0.17, 4.5), 0.07, red)                 # fire main
        for fx in (1.0, 8.0, 16.0, 23.5):
            box((fx, HW - 0.17, 4.5), (0.12, 0.2, 0.2), metal, 0.01)
        tube((17.5, HW - 0.17, 4.5), (17.5, HW - 0.17, 3.98), 0.05, red)


def ceiling():
    conc, metal, dark = paint("conc", (0.3, 0.29, 0.28), 0.6, 0.5, 0.0), paint("metal", (0.3, 0.31, 0.33), 0.5), paint("dark", (0.045, 0.045, 0.05), 0.2)
    box((BAY / 2, HW / 2, H + 0.3), (5 * BAY, 2 * HW, 0.4), conc)
    for k in range(-10, 15):
        for j in range(4):
            o = box((k * 5.0 + 2.5, 1.27 + j * 2.5, H + 0.05), (4.94, 2.44, 0.12), conc, 0.03)
            if (k * 3 + j) % 5 == 0:
                o.data.materials[0] = paint("conc2", (0.2, 0.195, 0.19), 0.7, 0.6, 0.0)
    for y, r in ((2.1, 0.05), (2.3, 0.03), (6.9, 0.06), (7.1, 0.035), (7.22, 0.035)):
        tube((-BAY, y, H - 0.08), (2 * BAY, y, H - 0.08), r, metal if r > 0.04 else dark)
        for k in range(-5, 10):
            box((k * 2.5 + 1.0, y, H - 0.05), (0.06, 0.2, 0.06), metal)
    red = paint("red", (0.5, 0.03, 0.02), 0.25)
    tube((-BAY, 5.6, H - 0.1), (2 * BAY, 5.6, H - 0.1), 0.055, red)
    for k in range(5):
        tube((k * 5.0 + 2.5, 5.6, H - 0.1), (k * 5.0 + 2.5, 5.6, H - 0.3), 0.035, metal)
    for k in range(-2, 5):                                                                 # beams with a joint
        box((k * 12.5 + 6.25, HW / 2, H - 0.02), (0.5, HW, 0.1), conc, 0.02)
    # the walls' own luminaires light the edge of it
    for k in range(-5, 10):
        box((k * 5.0 + 1.25, HW - 0.3, 6.27), (1.36, 0.14, 0.03), glow("lamp", WHITE, 60.0), hide=True)
    box((BAY / 2, HW + 0.2, H / 2), (5 * BAY, 0.4, H), paint("enamel", (0.5, 0.5, 0.5)), hide=True)


def render(path, w, h, loc, rot, ortho, aspect):
    cam = bpy.data.cameras.new("c")
    cam.type = "ORTHO"
    cam.ortho_scale = ortho
    cam.clip_start = 0.01
    o = bpy.data.objects.new("c", cam)
    o.location, o.rotation_euler = loc, rot
    sc.collection.objects.link(o)
    sc.camera = o
    r = sc.render
    r.engine = "CYCLES"
    sc.cycles.device = "CPU"
    sc.cycles.samples = SAMPLES
    sc.cycles.use_denoising = True
    sc.cycles.max_bounces = 5
    sc.cycles.sample_clamp_indirect = 4.0
    r.threads_mode, r.threads = "FIXED", 5
    r.resolution_x, r.resolution_y, r.resolution_percentage = w, h, 100
    r.pixel_aspect_x, r.pixel_aspect_y = aspect
    sc.view_settings.view_transform = "Standard"
    sc.view_settings.exposure = float(os.environ.get("TUNNEL_EV", "0"))
    r.image_settings.file_format = "PNG"
    r.image_settings.color_mode = "RGB"
    r.filepath = path
    bpy.ops.render.render(write_still=True)


only = os.environ.get("TUNNEL_ONLY", "A,B,C,mesh").split(",")
for v in ("A", "B"):
    if v in only:
        reset()
        tunnel_light()
        wall(v)
        # 25 x 7.8 m; row height 640 of 2048 -> 25/2048 = 12.2 mm, 7.8125 m high
        render(os.path.join(TMP, "wall_%s.png" % v), 2048, 640, (BAY / 2, HW - 1.4, 7.8125 / 2), (math.pi / 2, 0, 0), BAY, (1, 1))
if "C" in only:
    reset()
    tunnel_light()
    ceiling()
    # looking up: image right = +x, the crown on top, the wall side at the bottom; 10 m over 768 rows
    render(os.path.join(TMP, "ceiling.png"), 2048, 768, (BAY / 2, HW / 2, H - 1.4), (math.pi, 0, 0), BAY, (1, (HW / 768) / (BAY / 2048)))


def quad(vs, fs, uvs, p, uv):
    i = len(vs)
    vs += p
    fs.append(tuple(range(i, i + 4)))
    uvs += uv


def v_wall(z, row):
    return 1.0 - (row * 640 + 640 * (1.0 - z / 7.8125)) / 2048.0


def build(name, vs, fs, uvs):
    me = bpy.data.meshes.new(name)
    me.from_pydata(vs, [], fs)
    ul = me.uv_layers.new(name="UVMap")
    for i, uv in enumerate(uvs):
        ul.data[i].uv = uv
    m = bpy.data.materials.get("M_City_TunnelLiner") or bpy.data.materials.new("M_City_TunnelLiner")   # never ".001"
    me.materials.append(m)
    o = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(o)
    return o


if "mesh" in only:
    sys.path.insert(0, os.path.join(ROOT, "assets-src", "environment", "city", "src"))
    import lib_city as L
    import common as C
    C.reset_scene()
    half = BAY / 2

    def wall_mesh(name, row, src=(0, 1, 2, 3, 4), only=None):
        """src: which 5 m of the baked bay each 5 m of the mesh shows (panel joints and lamps repeat every 5 m)."""
        vs, fs, uvs = [], [], []

        def strip(y0, z0, y1, z1, vz0=None, vz1=None, xa=None, xb=None):
            """Quad over the bay from (y0, z0) up to (y1, z1); seen from -y. vz = the heights its texture comes from."""
            a, b = v_wall(z0 if vz0 is None else vz0, row), v_wall(z1 if vz1 is None else vz1, row)
            if only is not None:                                       # a 5 m piece: that part of the bay, centred
                a5, b5 = (only * 5.0 - half, only * 5.0 + 5.0 - half) if xa is None else (xa, xb)
                c5 = only * 5.0 + 2.5 - half
                quad(vs, fs, uvs, [(a5 - c5, y0, z0), (b5 - c5, y0, z0), (b5 - c5, y1, z1), (a5 - c5, y1, z1)],
                     [((a5 + half) / BAY, a), ((b5 + half) / BAY, a), ((b5 + half) / BAY, b), ((a5 + half) / BAY, b)])
                return
            if xa is None and src != (0, 1, 2, 3, 4):
                for k in range(5):
                    strip(y0, z0, y1, z1, vz0, vz1, k * 5.0 - half, k * 5.0 + 5.0 - half)
                return
            xa, xb = (-half, half) if xa is None else (xa, xb)
            k = min(4, int((xa + half) / 5.0 + 1e-4))
            du = (src[k] - k) * 5.0
            ua, ub = (xa + half + du) / BAY, (xb + half + du) / BAY
            quad(vs, fs, uvs, [(xa, y0, z0), (xb, y0, z0), (xb, y1, z1), (xa, y1, z1)], [(ua, a), (ub, a), (ub, b), (ua, b)])
        strip(0.0, 0.46, -0.07, 0.52)
        strip(-0.07, 0.52, -0.07, 3.72)
        strip(-0.07, 3.72, 0.0, 3.76)
        strip(0.0, 3.98, -0.07, 4.02)
        strip(-0.07, 4.02, -0.07, 6.5)
        strip(-0.07, 6.7, -0.07, 7.42)
        strip(-0.07, 7.42, 0.0, 7.46)
        strip(-0.07, 6.5, -0.38, 6.5, 6.41, 6.44)                      # tray: underside, front, top
        strip(-0.38, 6.5, -0.38, 6.7, 6.5, 6.72)
        strip(-0.38, 6.7, -0.07, 6.7, 6.72, 6.76)
        for k in range(5) if only is None else (only,):                # luminaires
            x = -half + 1.25 + k * 5.0
            strip(-0.17, 6.26, -0.37, 6.26, 6.262, 6.27, x - 0.66, x + 0.66)
            strip(-0.37, 6.26, -0.37, 6.38, 6.262, 6.36, x - 0.66, x + 0.66)
        return build(name, vs, fs, uvs)

    def ceil_mesh(name, half=half, u0=0.0, u1=1.0):
        vs, fs, uvs = [], [], []
        # Blender -y is UE +y: from the crown (0) to the wall (-10); seen from below. It hangs 14 cm under the slab and leaves
        # troughs where the track's two kinds of ceiling light run (crown +-10 cm, 0.42 of the half width +-25 cm).
        for y0, y1 in ((0.13, 3.92), (4.48, HW)):
            va, vb = (768 - 76.8 * y0) / 2048, (768 - 76.8 * y1) / 2048
            quad(vs, fs, uvs, [(-half, -y0, 0), (half, -y0, 0), (half, -y1, 0), (-half, -y1, 0)], [(u0, va), (u1, va), (u1, vb), (u0, vb)])
            for y in (y0, y1):                                         # the panel edges, seen at a slant
                e = [(-half, -y, 0), (half, -y, 0), (half, -y, 0.16), (-half, -y, 0.16)]
                quad(vs, fs, uvs, e if y == y1 else e[::-1], [(u0, va), (u1, va), (u1, va), (u0, va)])
        return build(name, vs, fs, uvs)
    # one at a time: the exporter clears the scene
    for make in (lambda: wall_mesh("SM_City_TunnelWall_A", 0), lambda: wall_mesh("SM_City_TunnelWall_B", 1),
                 lambda: wall_mesh("SM_City_TunnelWall_C", 0, (0, 3, 2, 3, 4)), lambda: ceil_mesh("SM_City_TunnelCeiling"),
                 lambda: wall_mesh("SM_City_TunnelWall_5m", 0, only=2),
                 lambda: ceil_mesh("SM_City_TunnelCeiling_5m", 2.5, 0.4, 0.6)):
        ob = make()
        for p in ob.data.polygons:
            print("TUN n", ob.name, [round(v, 2) for v in p.normal]) if p.index < 2 else None
        L.triangulate(ob)
        print("TUN", ob.name, L.tris(ob))
        L.export(ob, os.path.join(HERE, "meshes", ob.name + ".fbx"), [])
print("TUN DONE")

import subprocess
if "atlas" in only or len(only) == 4:
    f = [os.path.join(TMP, n + ".png") for n in ("wall_A", "wall_B", "ceiling")]
    subprocess.check_call(["magick", *f, "-append", "+repage", "-depth", "8", os.path.join(HERE, "T_City_TunnelLiner.png")])
