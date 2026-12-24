"""Build + export the Solar Canyon cliff kit to environment/canyon/cliffs/meshes/.
Per piece:  <Name>.fbx (LOD0 + UCX_<Name>_NN hulls + SOCKET_Start / SOCKET_End parented to the mesh)
            <Name>_LOD1/2/3.fbx (one mesh each, same pivot, no UCX)
            <Name>_LODGroup.fbx (Empty <Name> with fbx_type = "LodGroup" -> <Name>_LOD0..3, UCX at the root,
                                 sockets under LOD0)
Also writes profiles.json (the P15 / P30 / P60 standard end cross-sections), cliffs.json (piece metadata in UE
space) and work/build_report.json.
Run: Blender -b --factory-startup --python-exit-code 1 --python build_cliffs.py [-- name_substring ...]
"""
import bpy
import os
import sys
import json
import math

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, "/Users/chirag13/development/racing-game/assets-src/tools")
import common as C
import cliff_lib as CL
import cliff_bpy as CB
import pieces as PC

ROOT = os.environ.get("CANYON_ROCK_OUT", "/Volumes/Codex Storage/Build Scratch/nitro-canyonrock/cliffs")   # throwaway FBX
MESH_DIR = os.path.join(ROOT, "meshes")
WORK = os.path.join(ROOT, "work")
REL = "environment/canyon/cliffs"
ONLY = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def O(n):
    return bpy.data.objects[n]


def rock():
    # plain material: only the slot name travels in the FBX (no image paths -> nothing copied next to the FBX)
    return C.mat_pbr("M_Canyon_Rock", (0.61, 0.29, 0.16), 0.0, 0.85)


def build_piece(p):
    rep = {"kind": p.kind, "length_m": round(p.L, 3), "class_start": p.cls_start, "class_end": p.cls_end,
           "height_m": p.H, "lods": []}
    C.reset_scene()
    mat = rock()
    # ---- LOD0
    dx0 = CB.tune_dx(p, 0, p.target, p.cap)
    v, t, c, st = CB.geometry_for(p, 0, dx0)
    ob = CB.make_object(p.name, v, t, c, mat)
    T0 = CB.tris_of(ob)
    rep["lods"].append(dict(st, tris=T0))
    ucx = [u.name for u in CB.ucx_objects(p, p.name, chunk_len=10.0 if p.kind != "corner" else 6.5)]
    CB.socket_objects(p, ob)
    rep["ucx"] = len(ucx)
    mn, mx = C.bounds([ob])
    rep["bounds_min_m"] = [round(x, 3) for x in mn]
    rep["bounds_max_m"] = [round(x, 3) for x in mx]
    rep["sockets"] = [dict(name=nm, loc_m=[round(o.x, 4), round(o.y, 4), 0.0], yaw_deg=round(math.degrees(yw), 4))
                      for nm, o, yw in p.socket_frames()]
    C.export_ue_fbx(os.path.join(MESH_DIR, f"{p.name}.fbx"), [O(p.name)] + [O(u) for u in ucx])
    # ---- LOD1..3
    for k in (1, 2, 3):
        dx = CB.tune_dx(p, k, CB.LOD_RATIOS[k] * T0, CB.LOD_RATIOS[k] * T0 * 1.15)
        v, t, c, st = CB.geometry_for(p, k, dx)
        lo = CB.make_object(f"{p.name}_LOD{k}", v, t, c, O(p.name).data.materials[0])
        rep["lods"].append(dict(st, tris=CB.tris_of(lo)))
        C.export_ue_fbx(os.path.join(MESH_DIR, f"{p.name}_LOD{k}.fbx"), [O(f"{p.name}_LOD{k}")])
    # ---- LodGroup
    O(p.name).name = f"{p.name}_LOD0"
    grp = bpy.data.objects.new(p.name, None)
    bpy.context.scene.collection.objects.link(grp)
    grp["fbx_type"] = "LodGroup"
    for k in range(4):
        O(f"{p.name}_LOD{k}").parent = grp
    C.export_ue_fbx(os.path.join(MESH_DIR, f"{p.name}_LODGroup.fbx"), [O(p.name)] + [O(u) for u in ucx])
    T = [l["tris"] for l in rep["lods"]]
    rep["tris"] = T
    rep["ratios"] = [round(x / T[0], 3) for x in T]
    print("PIECE", p.name, "tris", T, "ratios", rep["ratios"], "UCX", len(ucx), "bounds", rep["bounds_min_m"], rep["bounds_max_m"])
    return rep


def profiles_json():
    out = {
        "version": "1.0",
        "about": "Standard end cross-sections of the Solar Canyon cliff kit. Every straight cliff segment, transition "
                 "and corner ends in exactly one of these polylines, so pieces with the same profile at the touching "
                 "ends chain without gaps (built by environment/canyon/cliffs/src, checked by validate_fbx.py).",
        "space": "points_yz_m: Blender/FBX authoring space in metres, in the plane of the end socket: y = into the rock "
                 "(the face looks toward -Y = the road), z = up, z = 0 = ground. points_ue_cm: the same points in UE "
                 "space after the FBX import Y-mirror (y_ue = -100 y, z_ue = 100 z), i.e. the face looks toward +Y in UE "
                 "for an unmirrored piece.",
        "polyline_order": "talus front (ground) -> talus -> face (toe to lip) -> plateau -> back top -> back bottom. "
                          "The bottom edge (back bottom -> talus front) is open in the loft and closed by the end caps.",
        "y0_line": "y = 0 is the wall-foot reference line. The talus apron reaches y = -3.0 m at the ends and at most "
                   "y = -3.5 m mid-piece (boulders included). Place y = 0 at 12-40 m from the road centre line: at 12 m "
                   "nothing comes closer than 8.5 m to the centre line (1.0 m clear of a 15 m road's edge).",
        "strata": "Ledges / overhang undersides sit on the contract band boundaries (z = 3, 4, 7, 8, 11, 12 m + n*12): "
                  "hard beds (dark rust 3-4, ochre 7-8, cream cap 11-12) overhang the soft beds below by 0.55 / 0.35 / "
                  "0.85 m, their tops are 0.8 / 0.35 / 1.05 m treads. Setback 2.8 m per 12 m period.",
        "master_rule": "P15/P30/P60 = one master profile truncated at the first row with z = H (the lip), followed by "
                       "round-over row (lip + 1.2 m), mid plateau row, back top (18, H), back bottom (18, 0). So the "
                       "first 15 m of P30/P60 equal P15 and the first 30 m of P60 equal P30.",
        "sockets": "SOCKET_Start / SOCKET_End are children of the mesh at the open ends (z = 0 on the y = 0 line); their "
                   "+X axis points along the chaining direction (+u). Chain: World_B = World_A * End_A * inverse(Start_B). "
                   "A piece mirrored with scale X = -1 is still valid (profiles do not depend on x): for it, use "
                   "End * MirrorX as its start and Start * MirrorX as its end. Scale Y = -1 puts the wall on the other "
                   "road side.",
        "lods": "LOD0-LOD2 end rings lie exactly on points_yz_m (LOD0/LOD1 add collinear in-between vertices). LOD3 "
                "uses lod3_points_yz_m (a simplified subset), identical on every piece of the class.",
        "profiles": {},
    }
    for cls, H in CL.CLASSES.items():
        rows = CL.class_rows(H)
        lip = next(r for r in rows if r["tag"] == "lip")
        ledges = sorted({round(r["z"], 3) for r in rows if r["tag"] in ("tread", "step_out")})
        pts = [(round(r["y"], 4), round(r["z"], 4)) for r in rows]
        l3 = [(round(y, 4), round(z, 4)) for y, z in CL.key_polyline(cls, 3)]
        out["profiles"][cls] = {
            "height_m": H, "lip_y_m": round(lip["y"], 4), "back_y_m": CL.BACK_Y, "talus_front_y_m": -3.0,
            "ledge_z_m": ledges,
            "points_yz_m": pts,
            "tags": [r["tag"] for r in rows],
            "lod3_points_yz_m": l3,
            "points_ue_cm": [(round(-100 * y, 2), round(100 * z, 2)) for y, z in pts],
        }
    json.dump(out, open(os.path.join(ROOT, "profiles.json"), "w"), indent=1)
    # compact the point lists onto single lines
    s = open(os.path.join(ROOT, "profiles.json")).read()
    import re
    s = re.sub(r"\[\s*\n\s*(-?[\d.]+),\s*\n\s*(-?[\d.]+)\s*\n\s*\]", r"[\1, \2]", s)
    s = re.sub(r'\[\s*\n\s*("[a-z_]+",?\s*\n\s*)+\]', lambda m: "[" + ", ".join(re.findall(r'"[a-z_]+"', m.group(0))) + "]", s)
    open(os.path.join(ROOT, "profiles.json"), "w").write(s)


def cliffs_json(report):
    out = {"version": "1.0",
           "about": "Solar Canyon cliff kit metadata (UE space: cm, X forward, Y right, Z up; the FBX importer mirrors "
                    "Blender Y, so the rock face of an unmirrored piece looks toward UE +Y). See profiles.json.",
           "pieces": {}}
    for name, r in report.items():
        socks = {}
        for s in r["sockets"]:
            socks[s["name"]] = {"loc_cm": [round(100 * s["loc_m"][0], 2), round(-100 * s["loc_m"][1], 2), 0.0],
                                "yaw_deg": round(-s["yaw_deg"], 4)}
        out["pieces"][name] = {
            "kind": r["kind"], "length_m": r["length_m"], "height_m": r["height_m"],
            "profile_start": r["class_start"], "profile_end": r["class_end"],
            "files": {"lod0": f"{REL}/meshes/{name}.fbx", "lods": [f"{REL}/meshes/{name}_LOD{k}.fbx" for k in (1, 2, 3)],
                      "lodgroup": f"{REL}/meshes/{name}_LODGroup.fbx"},
            "tris": r["tris"], "ucx": r["ucx"], "sockets": socks,
            "bounds_cm": {"min": [round(100 * r["bounds_min_m"][0], 1), round(-100 * r["bounds_max_m"][1], 1), 0.0],
                          "max": [round(100 * r["bounds_max_m"][0], 1), round(-100 * r["bounds_min_m"][1], 1),
                                  round(100 * r["bounds_max_m"][2], 1)]},
            "material_slots": ["M_Canyon_Rock"],
            "vertex_color": "R = varnish multiplier, G = sand allowance (canyon materials contract; white = neutral)",
            "lod_screen_size": [1.0, 0.45, 0.2, 0.07],
        }
        if r["kind"] == "corner":
            out["pieces"][name]["corner"] = r["corner"]
    json.dump(out, open(os.path.join(ROOT, "cliffs.json"), "w"), indent=1)


def main():
    os.makedirs(MESH_DIR, exist_ok=True)
    os.makedirs(WORK, exist_ok=True)
    profiles_json()
    rpath = os.path.join(WORK, "build_report.json")
    report = json.load(open(rpath)) if (ONLY and os.path.exists(rpath)) else {}
    for p in PC.kit():
        if ONLY and not any(k in p.name for k in ONLY):
            continue
        r = build_piece(p)
        if p.kind == "corner":
            r["corner"] = {"angle_deg": p.angle_deg, "foot_radius_m": p.R,
                           "type": "concave (wall on the outside of the road bend; road turns right when driving +X "
                                   "with the wall on the left / Blender +Y)" if p.concave else
                                   "convex spur (wall on the inside of the road bend; road turns left when driving +X "
                                   "with the wall on the left / Blender +Y)"}
        report[p.name] = r
        json.dump(report, open(rpath, "w"), indent=1)
    cliffs_json(report)
    print("BUILD DONE", len(report), "pieces")


main()
