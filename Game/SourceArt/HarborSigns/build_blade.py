"""SM_City_BladeSign: the facades' vertical sign. One lit word per face out of the 32 of T_City_BladeWords_E (picked per instance by
M_Apex_FacadeWords from where the sign hangs), in a steel case with a bracket. It replaces the kit's tube-letter blades, whose 2 cm
tubes fell apart into dashes at 60 m and cost 4000 triangles each.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/HarborSigns/build_blade.py
Pivot on the wall plane, bottom; the sign stands out along UE +Y, faces along +-X (as the kit's blades). Slots of environment_city.
"""
import sys
sys.dont_write_bytecode = True
import bpy, os
from mathutils import Vector
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "assets-src", "environment", "city", "src"))
import lib_city as L
import common as C
from lib_city import MeshBuilder
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "meshes")
W, H, D, GAP, Z0 = 1.18, 4.72, 0.34, 0.32, 0.12      # word face 1:4


def blade(name, lod):
    mb = MeshBuilder(name)
    y0, y1 = -GAP, -GAP - W - 0.12
    ym = (y0 + y1) / 2
    mb.box((0, ym, Z0 + H / 2 + 0.06), (D, W + 0.12, H + 0.12), "M_Bld_Frame", skip_bottom=False)
    for s in (-1, 1):                                  # the two word faces: planar UVs, column 0 of the atlas' word band
        x = s * (D / 2 + 0.012)
        near, far = y0 - 0.06, y1 + 0.06
        a, b = (near, far) if s < 0 else (far, near)   # reading direction left to right as seen from outside
        q = [Vector((x, a, Z0 + 0.06)), Vector((x, b, Z0 + 0.06)), Vector((x, b, Z0 + 0.06 + H)), Vector((x, a, Z0 + 0.06 + H))]
        uv = [(0.0, 0.25), (0.125, 0.25), (0.125, 0.5), (0.0, 0.5)]     # UE v = 1 - v: 0.75 at the foot, 0.5 at the top
        if (q[1] - q[0]).cross(q[2] - q[0]).x * s < 0:
            q.reverse()
            uv.reverse()
        mb.face(q, uv, "M_BladeWords")
    if lod == 0:
        for z in (Z0 + 0.7, Z0 + H - 0.6):             # brackets back to the wall
            mb.box((0, -GAP / 2, z), (0.10, GAP + 0.02, 0.10), "M_Bld_Metal", skip_bottom=False)
            mb.box((0, -0.03, z), (0.30, 0.06, 0.34), "M_Bld_Metal", skip_bottom=False)
        mb.box((0, ym, Z0 + H + 0.17), (D + 0.10, W + 0.24, 0.06), "M_Bld_Metal", skip_bottom=False)
    return mb.finish()


C.reset_scene()
os.makedirs(OUT, exist_ok=True)
for lod in range(2):
    ob = blade("SM_City_BladeSign" + ("" if lod == 0 else "_LOD1"), lod)
    L.triangulate(ob)
    mn, mx = C.bounds([ob])
    print("BLADE", ob.name, L.tris(ob), [round(v, 2) for v in mn], [round(v, 2) for v in mx], [m.name for m in ob.data.materials])
    for p in ob.data.polygons:
        if ob.data.materials[p.material_index].name == "M_BladeWords":
            print("  ", round(p.normal.x), [(tuple(round(c, 2) for c in ob.data.vertices[ob.data.loops[l].vertex_index].co), tuple(round(c, 3) for c in ob.data.uv_layers[0].data[l].uv)) for l in p.loop_indices])
    L.export(ob, os.path.join(OUT, ob.name + ".fbx"), [])
# SM_City_Bead: a lamp seen as a point (aviation beacons, the bridge's strings of bulbs). The engine sphere is 960 triangles each, and
# 280 of them were a seventh of all the triangles in view. Diameter 1 m, pivot in the middle.
bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=2, radius=0.5)
ob = bpy.context.object
ob.name = ob.data.name = "SM_City_Bead"
ob.data.materials.append(bpy.data.materials.new("M_Neon_White") if "M_Neon_White" not in bpy.data.materials else bpy.data.materials["M_Neon_White"])
for p in ob.data.polygons:
    p.use_smooth = True
if not ob.data.uv_layers:
    ob.data.uv_layers.new()
print("BLADE", ob.name, L.tris(ob))
L.export(ob, os.path.join(OUT, "SM_City_Bead.fbx"), [])
print("BLADE DONE")
