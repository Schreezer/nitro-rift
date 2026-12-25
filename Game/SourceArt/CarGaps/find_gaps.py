"""Finds the shut lines (5 mm grooves) in the ten car bodies and writes their centre lines to gaps.json, cm in the car's own space.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python find_gaps.py
bake_gaps.py turns them into T_CarGaps, which M_Apex_CarPaint draws as lines that never get thinner than a pixel.
"""
import bpy, bmesh, glob, json, os
from mathutils import Matrix
HERE = os.path.dirname(os.path.abspath(__file__))
CARS = os.path.abspath(os.path.join(HERE, "..", "..", "..", "assets-src", "cars"))
out = {}
for path in sorted(glob.glob(os.path.join(CARS, "*", "SM_*_Body.fbx"))):
    car = os.path.basename(os.path.dirname(path))
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.fbx(filepath=path)
    ob = [o for o in bpy.data.objects if o.type == "MESH"][0]
    names = [s.name for s in ob.material_slots]
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    bm.transform(Matrix.Scale(100, 4) @ ob.matrix_world)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=0.002)
    trim = {i for i, n in enumerate(names) if n.split(".")[0] == "M_Trim"}
    paint = {i for i, n in enumerate(names) if n.split(".")[0].startswith("M_Paint")}
    # A groove's wall: trim faces that share an edge with paint. The rim edge is one side of the gap.
    rims = []
    for e in bm.edges:
        if len(e.link_faces) != 2:
            continue
        a, b = e.link_faces
        if (a.material_index in trim) == (b.material_index in trim):
            continue
        t, p = (a, b) if a.material_index in trim else (b, a)
        if p.material_index not in paint:
            continue
        # wall, about square to the paint and 6 mm deep
        depth = max(abs((v.co - e.verts[0].co).dot(p.normal)) for v in t.verts)
        if abs(t.normal.dot(p.normal)) < 0.5 and 0.35 < depth < 0.95:
            rims.append((e.verts[0].co.copy(), e.verts[1].co.copy(), p.normal.copy(), t.normal.copy()))
    segs = []
    for a, b, n, tn in rims:
        mid = tn - n * tn.dot(n)          # the wall looks across the gap, towards its middle
        if mid.length < 1e-3:
            continue
        mid = mid.normalized() * 0.25
        segs.append([[round(c, 2) for c in (a + mid)], [round(c, 2) for c in (b + mid)], [round(c, 3) for c in n]])
    out[car] = segs
    L = sum((Matrix.Identity(3) @ (bm.verts and __import__("mathutils").Vector(s[1]) - __import__("mathutils").Vector(s[0]))).length for s in segs) / 2
    print("GAPS", car, len(segs), "segments, %.1f m of line" % (L / 100))
json.dump(out, open(os.path.join(HERE, "gaps.json"), "w"))
