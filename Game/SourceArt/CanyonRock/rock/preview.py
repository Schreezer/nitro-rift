"""Look at one piece: Blender -b --factory-startup --python preview.py -- <name part> --preview <dir> [--fast]"""
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_rock as B
import bpy, math
from mathutils import Vector


def node_mat(p, d, full=False):
    m = bpy.data.materials.new("pv")
    m.use_nodes = True
    t = m.node_tree
    n = t.nodes
    bs = next(x for x in n if x.type == "BSDF_PRINCIPLED")
    im = []
    for s in ("N", "M"):
        i = n.new("ShaderNodeTexImage")
        i.image = bpy.data.images.load("{}/T_CanyonR_{}_{}.png".format(d, p.name, s))
        i.image.colorspace_settings.name = "Non-Color"
        i.extension = "EXTEND"
        im.append(i)
    # object normal: x = 2R-1, z = 2G-1, y = -sqrt(1-x2-z2)
    sep = n.new("ShaderNodeSeparateColor")
    t.links.new(im[0].outputs[0], sep.inputs[0])
    def mth(op, a, b=None):
        x = n.new("ShaderNodeMath"); x.operation = op
        for k, v in enumerate((a, b)):
            if v is None: continue
            if isinstance(v, (int, float)): x.inputs[k].default_value = v
            else: t.links.new(v, x.inputs[k])
        return x.outputs[0]
    nx = mth("SUBTRACT", mth("MULTIPLY", sep.outputs[0], 2), 1)
    nz = mth("SUBTRACT", mth("MULTIPLY", sep.outputs[1], 2), 1)
    ny = mth("MULTIPLY", mth("SQRT", mth("MAXIMUM", mth("SUBTRACT", 1, mth("ADD", mth("MULTIPLY", nx, nx), mth("MULTIPLY", nz, nz))), 0)), -1)
    if full:
        ny = mth("SUBTRACT", 1, mth("MULTIPLY", sep.outputs[1], 2))
        nz = mth("SUBTRACT", mth("MULTIPLY", sep.outputs[2], 2), 1)
    if not full:                                   # the back: mirrored (vertex green = 0)
        at = n.new("ShaderNodeVertexColor")
        at.layer_name = "Col"
        sg = n.new("ShaderNodeSeparateColor")
        t.links.new(at.outputs[0], sg.inputs[0])
        ny = mth("MULTIPLY", ny, mth("SUBTRACT", mth("MULTIPLY", sg.outputs[1], 2), 1))
    com = n.new("ShaderNodeCombineXYZ")
    for k, v in enumerate((nx, ny, nz)): t.links.new(v, com.inputs[k])
    if B.PREVIEW and "--geo" not in sys.argv:
        t.links.new(com.outputs[0], bs.inputs["Normal"])
    s2 = n.new("ShaderNodeSeparateColor"); t.links.new(im[1].outputs[0], s2.inputs[0])
    ao, crack, var = s2.outputs[0], s2.outputs[1], s2.outputs[2]
    tone = im[1].outputs[1]
    ramp = n.new("ShaderNodeMix"); ramp.data_type = "RGBA"
    rs = [i for i in ramp.inputs if i.type == "RGBA"]; fs = [i for i in ramp.inputs if i.type == "VALUE"]
    rs[0].default_value = (0.36, 0.125, 0.06, 1); rs[1].default_value = (0.62, 0.33, 0.18, 1)
    t.links.new(tone, fs[0])
    def mulc(c, f):
        x = n.new("ShaderNodeVectorMath"); x.operation = "SCALE"
        t.links.new(c, x.inputs[0]); t.links.new(f, next(i for i in x.inputs if i.type == "VALUE"))
        return x.outputs[0]
    c = next(o for o in ramp.outputs if o.type == "RGBA")
    c = mulc(c, mth("SUBTRACT", 1, mth("MULTIPLY", var, 0.75)))
    c = mulc(c, mth("SUBTRACT", 1, mth("MULTIPLY", crack, 0.75)))
    c = mulc(c, mth("ADD", 0.35, mth("MULTIPLY", ao, 0.65)))
    t.links.new(c, bs.inputs["Base Color"])
    bs.inputs["Roughness"].default_value = 0.9
    return m


def render(path, cam, look, fov=60, res=(1500, 940), sun=(math.radians(68), 0, math.radians(-50))):
    sc = bpy.context.scene
    c = bpy.data.cameras.new("c"); co = bpy.data.objects.new("c", c); sc.collection.objects.link(co)
    co.location = cam
    co.rotation_euler = (Vector(look) - Vector(cam)).to_track_quat("-Z", "Y").to_euler()
    c.angle = math.radians(fov)
    c.clip_end = 5000
    sc.camera = co
    if "sun" not in bpy.data.objects:
        l = bpy.data.lights.new("sun", "SUN"); l.energy = 5.0; l.color = (1, 0.80, 0.58); l.angle = 0.01
        o = bpy.data.objects.new("sun", l); sc.collection.objects.link(o)
        w = bpy.data.worlds.new("w"); sc.world = w; w.use_nodes = True
        bg = next(x for x in w.node_tree.nodes if x.type == "BACKGROUND")
        bg.inputs[0].default_value = (0.32, 0.48, 0.80, 1); bg.inputs[1].default_value = 0.75
        g = bpy.data.meshes.new("g"); g.from_pydata([(-400, -400, 0), (400, -400, 0), (400, 400, 0), (-400, 400, 0)], [], [(0, 1, 2, 3)])
        go = bpy.data.objects.new("g", g); sc.collection.objects.link(go)
        gm = bpy.data.materials.new("gm"); gm.diffuse_color = (.4, .27, .17, 1); gm.use_nodes = True
        next(x for x in gm.node_tree.nodes if x.type == "BSDF_PRINCIPLED").inputs["Base Color"].default_value = (.36, .23, .14, 1)
        g.materials.append(gm)
    bpy.data.objects["sun"].rotation_euler = sun
    sc.render.engine = "CYCLES"
    sc.cycles.samples = 10
    sc.cycles.use_denoising = False
    sc.cycles.max_bounces = 2
    sc.render.resolution_x, sc.render.resolution_y = res
    sc.render.filepath = path
    sc.view_settings.view_transform = "AgX"
    bpy.ops.render.render(write_still=True)


if __name__ == "__main__":
    for p in B.kit():
        if any(k in p.name for k in B.ONLY):
            ob, p, tr = B.build_piece(p)
            print("PV", p.name, tr, flush=True)
            m = node_mat(p, B.PREVIEW)
            ob.data.materials.clear(); ob.data.materials.append(m)
            H = max(p.h0, p.h1)
            render("{}/{}_far.png".format(B.PREVIEW, p.name), (-10, -H * 1.25 - 14, 6), (0, 6, H * 0.45), 62)
            render("{}/{}_back.png".format(B.PREVIEW, p.name), (-34, 20 + H * 1.1 + 12, H * 0.9), (4, 14, H * 0.42), 62, sun=(math.radians(68), 0, math.radians(130)))
            render("{}/{}_near.png".format(B.PREVIEW, p.name), (-14, -13, 1.6), (2, 4, 8), 70)
