"""Bind every imported mesh's material slots to the authored MIs, persistently.

Cars:  /Game/NeonApex/Materials/Car/MI_Car_<Car>_<Slot>, then MI_Car_<Slot>.
World: /Game/NeonApex/Materials/World/MI_W_<group>__<Slot>, then MI_W_<Slot>  (same order as UApexAssetRegistry).
The importer leaves slots pointing at per-FBX materials it never keeps, which gives ~1100 load errors and breaks a
clean cook. Run after apex_import_assets.py and the material scripts (apex_setup.py calls it last).
"""
import json
import os
import re

import unreal

DATA = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir()),
                    "NeonApex", "Data", "imported_assets.json")
W = "/Game/NeonApex/Materials/World"
C = "/Game/NeonApex/Materials/Car"


def run():
    try:
        with open(DATA, "r", encoding="utf-8") as fh:
            doc = json.load(fh)
    except (OSError, ValueError):
        unreal.log_warning("[apex_bind_slots] no imported_assets.json; nothing to bind")
        return 0
    group_of = {v["path"].split(".")[0]: v.get("group", "") for v in doc.get("assets", {}).values() if v.get("path")}
    exists = unreal.EditorAssetLibrary.does_asset_exist
    reg = unreal.AssetRegistryHelpers.get_asset_registry()
    fallback = unreal.load_asset("/Engine/BasicShapes/BasicShapeMaterial")
    bound = unbound = meshes = saved = 0
    for a in reg.get_assets_by_path("/Game/NeonApex/Imported", recursive=True):
        if str(a.asset_class_path.asset_name) != "StaticMesh":
            continue
        pkg = str(a.package_name)
        mesh = a.get_asset()
        is_car = pkg.startswith("/Game/NeonApex/Imported/cars/")
        car = pkg.split("/")[5] if is_car else ""
        car_cap = "".join(w.capitalize() for w in re.split(r"[^A-Za-z0-9]+", car) if w)
        grp = group_of.get(pkg, "")
        mats = list(mesh.get_editor_property("static_materials"))
        changed = False
        for idx, sm in enumerate(mats):
            slot = str(sm.material_slot_name)
            base = slot[2:] if slot.startswith("M_") else slot
            cands = ([C + "/MI_Car_{}_{}".format(car_cap, base), C + "/MI_Car_" + base] if is_car
                     else [W + "/MI_W_{}__{}".format(grp, base), W + "/MI_W_" + base])
            hit = next((c for c in cands if exists(c)), None)
            cur = sm.material_interface
            cur_path = cur.get_path_name().split(".")[0] if cur else ""
            if hit:
                bound += 1
                if cur_path != hit:
                    # set_material writes the slot in place; editing the struct copies from
                    # get_editor_property silently changed nothing.
                    mesh.set_material(idx, unreal.load_asset(hit))
                    changed = True
            else:
                unbound += 1
                if not cur_path or not exists(cur_path):
                    mesh.set_material(idx, fallback)
                    changed = True
        if changed:
            unreal.EditorAssetLibrary.save_loaded_asset(mesh, False)
            saved += 1
        meshes += 1
    unreal.log("[apex_bind_slots] {} meshes ({} re-saved), {} slots bound, {} without an MI (engine fallback)".format(meshes, saved, bound, unbound))
    return 0


if __name__ == "__main__":
    run()
