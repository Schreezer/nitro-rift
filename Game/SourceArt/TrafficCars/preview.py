"""Contact sheet of the finished vehicles: Blender -b --factory-startup --python preview.py -- <out dir> <clay|paint> [Name ...]"""
import sys
sys.dont_write_bytecode = True
import bpy, math, os
from mathutils import Vector
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import traffic_spec as TS
a = sys.argv[sys.argv.index("--") + 1:]
OUT, MODE, ONLY = a[0], a[1], a[2:]
os.makedirs(OUT, exist_ok=True)
COL = {"Sedan": (0.33, 0.36, 0.40), "Hatchback": (0.32, 0.03, 0.03), "Taxi": (0.75, 0.33, 0.01), "Police": (0.02, 0.025, 0.05), "Van": (0.75, 0.76, 0.78),
       "BoxTruck": (0.6, 0.6, 0.62), "Bus": (0.02, 0.2, 0.22)}


def simple(m, c, r, me=0.0):
    m.use_nodes = True
    b = next(n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
    b.inputs["Base Color"].default_value = (*c, 1)
    b.inputs["Roughness"].default_value, b.inputs["Metallic"].default_value = r, me


def body(m, name):
    m.use_nodes = True
    nt = m.node_tree
    b = next(n for n in nt.nodes if n.type == "BSDF_PRINCIPLED")

    def tex(s, cs):
        t = nt.nodes.new("ShaderNodeTexImage")
        t.image = bpy.data.images.load(os.path.join(HERE, "textures", "T_Traffic_%s_%s.png" % (name, s)))
        t.image.colorspace_settings.name = cs
        return t
    c, n, k = tex("C", "sRGB"), tex("N", "Non-Color"), tex("M", "Non-Color")
    c.image.alpha_mode = "CHANNEL_PACKED"
    mx = nt.nodes.new("ShaderNodeMix")
    mx.data_type = "RGBA"
    ci = [i for i in mx.inputs if i.type == "RGBA"]
    nt.links.new(c.outputs[0], ci[0])
    ci[1].default_value = (*COL[name], 1)
    nt.links.new(c.outputs[1], next(i for i in mx.inputs if i.type == "VALUE"))
    sp = nt.nodes.new("ShaderNodeSeparateColor")
    nt.links.new(k.outputs[0], sp.inputs[0])
    ao = nt.nodes.new("ShaderNodeMix")
    ao.data_type, ao.blend_type = "RGBA", "MULTIPLY"
    ai = [i for i in ao.inputs if i.type == "RGBA"]
    next(i for i in ao.inputs if i.type == "VALUE").default_value = 1.0
    out = next(o for o in mx.outputs if o.type == "RGBA")
    nt.links.new(out, ai[0])
    nt.links.new(sp.outputs[0], ai[1])
    nt.links.new(next(o for o in ao.outputs if o.type == "RGBA"), b.inputs["Base Color"])
    nt.links.new(sp.outputs[1], b.inputs["Roughness"])
    nt.links.new(sp.outputs[2], b.inputs["Metallic"])
    fl = nt.nodes.new("ShaderNodeSeparateColor")          # the game's normals have green pointing down
    cb = nt.nodes.new("ShaderNodeCombineColor")
    iv = nt.nodes.new("ShaderNodeMath")
    iv.operation = "SUBTRACT"
    iv.inputs[0].default_value = 1.0
    nt.links.new(n.outputs[0], fl.inputs[0])
    nt.links.new(fl.outputs[1], iv.inputs[1])
    nt.links.new(fl.outputs[0], cb.inputs[0])
    nt.links.new(iv.outputs[0], cb.inputs[1])
    cb.inputs[2].default_value = 1.0
    nm = nt.nodes.new("ShaderNodeNormalMap")
    nt.links.new(cb.outputs[0], nm.inputs["Color"])
    nt.links.new(nm.outputs[0], b.inputs["Normal"])
    nt.links.new(c.outputs[0], b.inputs["Emission Color"])
    es = nt.nodes.new("ShaderNodeMath")
    es.operation = "MULTIPLY"
    es.inputs[1].default_value = 2.0
    nt.links.new(k.outputs[1], es.inputs[0])
    nt.links.new(es.outputs[0], b.inputs["Emission Strength"])
    k.image.alpha_mode = "CHANNEL_PACKED"


for name, V in TS.VEH.items():
    if ONLY and name not in ONLY:
        continue
    for lod in ((0,) if MODE != "lods" else (0, 1, 2)):
        bpy.ops.wm.read_factory_settings(use_empty=True)
        sc = bpy.context.scene
        bpy.ops.import_scene.fbx(filepath=os.path.join(HERE, "meshes", "SM_Traffic_%s_%s.fbx" % (name, "LOD%d" % lod if MODE != "wreck" else "Wrecked")))
        bpy.ops.import_scene.fbx(filepath=os.path.join(HERE, "meshes", "SM_Traffic_%s_Wheel.fbx" % name))
        w = [o for o in bpy.data.objects if o.name.endswith("_Wheel")][0]
        s = w.scale[0]
        for x in V.hubx:
            for q in (1, -1):
                o = w.copy()
                sc.collection.objects.link(o)
                o.location = Vector((x, q * V.huby, V.wheel_r)) * s
                if q < 0:
                    o.rotation_euler.z += math.pi
        w.hide_render = True
        for m in bpy.data.materials:
            n = m.name.split(".")[0]
            if n == "M_TrafficBody":
                body(m, name) if MODE != "clay" else simple(m, (0.35, 0.36, 0.38), 0.28, 0.2)
            else:
                simple(m, *{"M_Tire": ((0.012, 0.012, 0.012), 0.8), "M_Trim": ((0.012, 0.012, 0.014), 0.5), "M_Rim": ((0.55, 0.56, 0.58), 0.28, 1.0)}.get(n, ((0.7, 0.7, 0.72), 0.15, 1.0)))
        bpy.ops.mesh.primitive_plane_add(size=300)
        g = bpy.data.materials.new("g")
        simple(g, (0.09, 0.09, 0.095), 0.75)
        bpy.context.object.data.materials.append(g)
        wd = bpy.data.worlds.new("w")
        sc.world = wd
        wd.use_nodes = True
        nt = wd.node_tree
        bg = next(n for n in nt.nodes if n.type == "BACKGROUND")
        sky = nt.nodes.new("ShaderNodeTexGradient")
        geo = nt.nodes.new("ShaderNodeTexCoord")
        mp = nt.nodes.new("ShaderNodeSeparateXYZ")
        nt.links.new(geo.outputs["Generated"], mp.inputs[0])
        cr = nt.nodes.new("ShaderNodeValToRGB")
        cr.color_ramp.elements[0].position, cr.color_ramp.elements[0].color = 0.0, (0.06, 0.055, 0.05, 1)
        cr.color_ramp.elements[1].position, cr.color_ramp.elements[1].color = 0.9, (0.18, 0.30, 0.62, 1)
        e = cr.color_ramp.elements.new(0.02)
        e.color = (0.95, 0.80, 0.62, 1)
        e = cr.color_ramp.elements.new(0.3)
        e.color = (0.45, 0.55, 0.75, 1)
        nt.links.new(mp.outputs[2], cr.inputs[0])
        nt.links.new(cr.outputs[0], bg.inputs[0])
        bpy.ops.object.light_add(type="SUN", rotation=(math.radians(58), 0, math.radians(35)))
        bpy.context.object.data.energy, bpy.context.object.data.angle = 3.0, 0.02
        sc.render.engine = "CYCLES"
        sc.cycles.device, sc.cycles.samples, sc.cycles.use_denoising = "CPU", 24, True
        sc.render.threads_mode, sc.render.threads = "FIXED", 6
        sc.view_settings.view_transform = "Standard"
        L = (V.lf + V.lr) / 100.0
        shots = {"f": ((0.95 * L, 0.72 * L, 0.32 * L), 40), "r": ((-0.95 * L, 0.72 * L, 0.38 * L), 40), "s": ((0.05, 1.5 * L, 0.19 * L), 42),
                 "c": ((-0.62 * L, -0.40 * L, 0.30 * L), 32)}
        if MODE in ("lods", "wreck"):
            shots = {"r": shots["r"], "f": shots["f"]}
        for k, (p, lens) in shots.items():
            cd = bpy.data.cameras.new("c")
            cam = bpy.data.objects.new("c", cd)
            sc.collection.objects.link(cam)
            cam.location = p
            cam.rotation_euler = (Vector((0 if k != "c" else -0.12 * L, 0, 0.55 if V.kind == "car" else 1.1)) - Vector(p)).to_track_quat("-Z", "Y").to_euler()
            cd.lens = lens
            sc.camera = cam
            sc.render.resolution_x, sc.render.resolution_y = 1100, 620
            sc.render.filepath = os.path.join(OUT, "%s_%s%d_%s.png" % (name, MODE, lod, k))
            bpy.ops.render.render(write_still=True)
