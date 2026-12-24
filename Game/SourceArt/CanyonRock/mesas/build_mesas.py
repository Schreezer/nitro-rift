"""Build + export the Solar Canyon hero mesas / buttes (environment/canyon/mesas/meshes/).

Per mesa SM_Canyon_Mesa_<Name>:
  <Name>.fbx            LOD0 mesh (slots M_Canyon_Rock + M_Canyon_Sand), UCX_<Name>_NNN hulls at the root (cliff, talus, every block / pile),
                        SOCKET_Summit empty parented to the mesh (top centre of the highest column)
  <Name>_LOD1/2/3.fbx   ~50 / 20 / 7 % of LOD0 (collapse decimation of a rebuild with fewer small blocks; blocks that
                        define the bounds are always kept), same pivot, no UCX
  <Name>_LODGroup.fbx   Empty <Name> (fbx_type = "LodGroup") -> <Name>_LOD0..3 (socket under LOD0), UCX at the root
and work/build_report.json + ../mesas.json (UE-space metadata: cm, X fwd, Y right, Z up).
Run: Blender -b --factory-startup --python-exit-code 1 --python build_mesas.py [-- Name ...]
"""
import bpy
import bmesh
import os
import sys
import json
import math
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, "/Users/chirag13/development/racing-game/assets-src/tools")
sys.path.insert(0, "/Users/chirag13/development/racing-game/assets-src/environment/canyon/materials/src")
import common as C
import canyon_shader as CS
import mesa_defs as MD
import mesa_build as MB

ROOT = os.environ.get("CANYON_ROCK_OUT", "/Volumes/Codex Storage/Build Scratch/nitro-canyonrock/mesas")   # throwaway FBX
MESH_DIR = os.path.join(ROOT, "meshes")
WORK = os.path.join(ROOT, "work")
LOD_RATIOS = [0.5, 0.2, 0.07]
LOD_PIECE_DIRS = [14, 14, 14]            # directions for LOD piece hulls
LOD_BLOCK_MIN = [0.0, 2.2, 4.0]          # smallest fallen block kept per LOD1..3 (scree only in LOD0/LOD1)
SCREEN = [1.0, 0.45, 0.18, 0.06]


def O(n):
    return bpy.data.objects[n]


def tris(ob):
    return sum(len(p.vertices) - 2 for p in ob.data.polygons)


def mesh_bounds(ob):
    co = np.zeros(len(ob.data.vertices) * 3)
    ob.data.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3)
    return co.min(0), co.max(0)


def keep_extreme_blocks(m, mn, mx, tol=0.6):
    """Mark blocks that touch the LOD0 bounds so lower LODs never shrink the bounds."""
    for p in m.parts:
        if p["kind"] in ("block", "scree"):
            v = np.array(p["verts"])
            p["extreme"] = bool(((v[:, :2] <= mn[:2] + tol) | (v[:, :2] >= mx[:2] - tol)).any())


def make_lod(m, name, k, T0, mats, zmax):
    for p in m.parts:
        if p["kind"] in ("block", "scree"):
            p["_size"] = p["size"]
            if p.get("extreme"):
                p["size"] = 1e9
    hold = {}
    if k >= 2:      # drop scree except bound-defining pieces
        for p in m.parts:
            if p["kind"] == "scree" and not p.get("extreme"):
                hold[id(p)] = p["kind"]
                p["kind"] = "_dropped"
    # pieces (blocks / scree) as clean closed low-poly hulls; only the column + talus get decimated
    pieces = m.to_object(f"{name}_LOD{k}_pieces", mats, block_min=LOD_BLOCK_MIN[k - 1], scree=True,
                         kinds=("block", "scree"), piece_dirs={"block": MB.piece_directions(LOD_PIECE_DIRS[k - 1]),
                                                 "scree": MB.piece_directions(6)})
    ob = m.to_object(f"{name}_LOD{k}", mats, kinds=("column", "talus"))
    for p in m.parts:
        if "_size" in p:
            p["size"] = p.pop("_size")
        if id(p) in hold:
            p["kind"] = hold[id(p)]
    target = LOD_RATIOS[k - 1] * T0
    t_now, t_pc = tris(ob), tris(pieces)
    goal = target - t_pc
    if goal < 0.5 * target:
        print(f"  WARN {name} LOD{k}: pieces {t_pc} tris leave only {goal:.0f} for the body")
    if t_now > goal:
        mod = ob.modifiers.new("Decimate", 'DECIMATE')
        mod.ratio = max(goal, 200.0) / t_now
        mod.use_collapse_triangulate = True
        C.apply_modifiers(ob)
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    bm.from_mesh(pieces.data)
    bm.to_mesh(ob.data)
    bm.free()
    pme = pieces.data
    bpy.data.objects.remove(pieces)
    bpy.data.meshes.remove(pme)
    me = ob.data
    co = np.zeros(len(me.vertices) * 3)
    me.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3)
    co[:, 2] = np.clip(co[:, 2], 0.0, zmax)
    me.vertices.foreach_set("co", co.ravel())
    me.update()
    fl, dl = MB.fix_inverted_islands(ob)
    if fl or dl:
        print(f"  {ob.name}: flipped {fl} inverted islands, deleted {dl} collapsed faces")
    MB.finish_mesh(ob, sharp_deg=35.0)
    return ob


def build(defn):
    name = MD.PREFIX + defn["name"]
    C.reset_scene()
    mats_all = CS.make_canyon_materials()
    mats = [mats_all["M_Canyon_Rock"], mats_all["M_Canyon_Sand"]]
    m = MB.fit(defn)
    ob = m.to_object(name, mats)
    # UV1 (lightmap) deliberately not shipped: keeps the FBX lean; UE "Generate Lightmap UVs" (default) builds it
    T0 = tris(ob)
    mn, mx = mesh_bounds(ob)
    zmax = float(mx[2])
    keep_extreme_blocks(m, mn, mx)
    ucx = [u.name for u in m.hulls(name)]
    # socket: summit of the highest column
    top_col = max(m.cols, key=lambda c: c.top)
    _, tc = top_col.cap_rings()
    so = bpy.data.objects.new("SOCKET_Summit", None)
    bpy.context.scene.collection.objects.link(so)
    so.empty_display_size = 2.0
    so.location = (float(tc[0]), float(tc[1]), float(tc[2]))      # the cap centre vertex (mesh top there)
    so.parent = O(name)
    os.makedirs(MESH_DIR, exist_ok=True)
    C.export_ue_fbx(os.path.join(MESH_DIR, f"{name}.fbx"), [O(name)] + [O(u) for u in ucx])
    T = [T0]
    for k in (1, 2, 3):
        # export_ue_fbx reloads the .blend: re-fetch datablocks by name
        lo = make_lod(m, name, k, T0, [bpy.data.materials["M_Canyon_Rock"], bpy.data.materials["M_Canyon_Sand"]], zmax)
        T.append(tris(lo))
        C.export_ue_fbx(os.path.join(MESH_DIR, f"{name}_LOD{k}.fbx"), [O(f"{name}_LOD{k}")])
    # LodGroup file
    O(name).name = f"{name}_LOD0"
    grp = bpy.data.objects.new(name, None)
    bpy.context.scene.collection.objects.link(grp)
    grp["fbx_type"] = "LodGroup"
    for k in range(4):
        O(f"{name}_LOD{k}").parent = grp
    C.export_ue_fbx(os.path.join(MESH_DIR, f"{name}_LODGroup.fbx"), [O(name)] + [O(u) for u in ucx])
    parts = {}
    for p in m.parts:
        parts[p["kind"]] = parts.get(p["kind"], 0) + 1
    rep = {
        "name": name, "title": defn["title"], "tris": T, "ratios": [round(t / T0, 4) for t in T],
        "budget": defn["budget"], "spacing_scale": round(m.scale, 4),
        "bounds_min_m": [round(float(v), 3) for v in mn], "bounds_max_m": [round(float(v), 3) for v in mx],
        "size_m": [round(float(b - a), 1) for a, b in zip(mn, mx)], "height_m": round(zmax, 2),
        "columns": [{"center_m": [c.cx, c.cy], "z0": c.z0, "top": c.top,
                     "talus_h_range_m": [round(float(c.Ht.min()), 1), round(float(c.Ht.max()), 1)] if c.sp.get("talus") else None}
                    for c in m.cols],
        "parts": parts, "ucx": len(ucx), "ucx_toe_tol_m": m.hull_tol, "sockets": ["SOCKET_Summit"],
        "summit_m": [round(float(tc[0]), 2), round(float(tc[1]), 2), round(float(tc[2]), 3)],
        "ucx_piece_hulls": getattr(m, "piece_hulls", 0), "settle_max_m": round(max(m.settle_moves or [0]), 2),
        "selfcheck": {str(k): v for k, v in m.check.items()},
    }
    print("BUILT", name, "tris", T, "ratios", rep["ratios"], "UCX", len(ucx), "size", rep["size_m"], "parts", parts,
          "selfcheck", m.check)
    return rep


def main():
    only = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    os.makedirs(WORK, exist_ok=True)
    rp = os.path.join(WORK, "build_report.json")
    report = json.load(open(rp)) if (only and os.path.exists(rp)) else {}
    for d in MD.MESAS:
        if only and d["name"] not in only:
            continue
        report[MD.PREFIX + d["name"]] = build(d)
    json.dump(report, open(rp, "w"), indent=1)
    # UE-space metadata (cm, Y mirrored)
    meta = {"about": "Solar Canyon hero mesas. UE space: cm, X forward, Y right (Blender Y mirrored), Z up. "
                     "Pivot = base centre, z 0 = ground. Slots: M_Canyon_Rock (cliffs, ledges, blocks, scree), "
                     "M_Canyon_Sand (talus aprons). Not drivable; UCX hulls cover cliff, talus and every fallen block / scree pile >= 0.9 m.",
            "strata": "ledges / treads / soffits on the 12 m world-Z period boundaries 3/4/7/8/11/12 m: place at z = 0 "
                      "or on 4 m steps", "lod_screen_sizes": SCREEN, "mesas": []}
    for name in sorted(report):
        r = report[name]
        mn, mx = r["bounds_min_m"], r["bounds_max_m"]
        meta["mesas"].append({
            "name": name, "title": r["title"],
            "files": {"lod0": f"environment/canyon/mesas/meshes/{name}.fbx",
                      "lods": [f"environment/canyon/mesas/meshes/{name}_LOD{k}.fbx" for k in (1, 2, 3)],
                      "lodgroup": f"environment/canyon/mesas/meshes/{name}_LODGroup.fbx"},
            "tris": r["tris"], "height_cm": round(r["height_m"] * 100),
            "bounds_cm": {"min": [round(mn[0] * 100), round(-mx[1] * 100), round(mn[2] * 100)],
                          "max": [round(mx[0] * 100), round(-mn[1] * 100), round(mx[2] * 100)]},
            "footprint_radius_cm": round(100 * max(abs(mn[0]), abs(mx[0]), abs(mn[1]), abs(mx[1]))),
            "summit_socket_cm": [round(r["summit_m"][0] * 100), round(-r["summit_m"][1] * 100), round(r["summit_m"][2] * 100)],
            "ucx_hulls": r["ucx"], "drivable": False, "materials": ["M_Canyon_Rock", "M_Canyon_Sand"]})
    C.write_json(os.path.join(ROOT, "mesas.json"), meta)
    print("BUILD DONE", len(report))


main()
