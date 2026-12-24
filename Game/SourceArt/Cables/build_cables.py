"""Overhead wires with round, welded tubes: M_Apex_Cable widens a wire along its vertex normals, and the kits' hard-edged tubes
would fall apart into ribbons. Reads the kit FBX files (assets-src, read only), welds, smooths, writes ./meshes under the same names.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/Cables/build_cables.py
"""
import sys
sys.dont_write_bytecode = True
import bpy, bmesh, glob, os
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "assets-src", "tools"))
import common as C
OUT = os.path.join(HERE, "meshes")
os.makedirs(OUT, exist_ok=True)
E = os.path.join(ROOT, "assets-src", "environment")
FILES = glob.glob(os.path.join(E, "rooftops", "meshes", "overhead", "SM_Ovh_CableSpan_*.fbx")) + \
    glob.glob(os.path.join(E, "canyon", "solar", "meshes", "SM_Canyon_CableSpan_*.fbx")) + \
    glob.glob(os.path.join(E, "canyon", "outpost", "meshes", "SM_Canyon_Outpost_Wire_*.fbx"))
for f in sorted(FILES):
    if "LODGroup" in f:
        continue
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.fbx(filepath=f)
    obs = [o for o in bpy.data.objects if o.type == "MESH" and not o.name.startswith("UCX")]
    ob = obs[0]
    if ob.parent is not None:
        m = ob.matrix_world.copy(); ob.parent = None; ob.matrix_world = m
    for o in list(bpy.data.objects):
        if o is not ob:
            bpy.data.objects.remove(o)
    bpy.context.view_layer.objects.active = ob
    ob.select_set(True)
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    n0 = len(bm.verts)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=0.0008)
    for fc in bm.faces:
        fc.smooth = True
    for e in bm.edges:
        e.smooth = True
    bm.to_mesh(ob.data)
    # how thick is a wire? distance of a vertex from the centre of its ring neighbours
    bm.free()
    if ob.data.has_custom_normals:
        bpy.ops.mesh.customdata_custom_splitnormals_clear()
    name = os.path.splitext(os.path.basename(f))[0]
    ob.name = name
    ob.data.name = name
    C.export_ue_fbx(os.path.join(OUT, name + ".fbx"), [ob])
    ob = bpy.data.objects[name]
    area = sum(p.area for p in ob.data.polygons)
    seg = min((ob.data.vertices[e.vertices[0]].co - ob.data.vertices[e.vertices[1]].co).length for e in ob.data.edges)
    print("CABLE", name, n0, len(ob.data.vertices), "tris", sum(len(p.vertices) - 2 for p in ob.data.polygons), "shortest edge cm %.2f" % (seg * 100), "dims", [round(v, 2) for v in ob.dimensions])
print("CABLES DONE")
