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


# Canyon rock: LOD2+ (screen size 0.2 and below, about 200 m out for a 40 m cliff piece) draws the 10-sample far
# material (materials.json M_Canyon_Rock_Far) through an extra material slot; the band colours match the near rock.
FAR_GROUPS = ("environment_canyon_cliffs", "environment_canyon_mesas", "environment_canyon_formations")
FAR_SLOT = "M_Canyon_Rock_Far"
NEAR_SLOT = "M_Canyon_Rock"
FAR_FIRST_LOD = 2


def bind_far_lods(mesh, sms):
    """Adds the far slot (once) and points the rock sections of LOD2+ at it. Returns True when something changed."""
    names = [str(m.material_slot_name) for m in mesh.get_editor_property("static_materials")]
    if NEAR_SLOT not in names or sms is None:
        return False
    near = names.index(NEAR_SLOT)
    changed = False
    if FAR_SLOT not in names:
        # AddMaterial names the slot after the material; rename it so the registry and this script look it up like the rest.
        added = [i for i, n in enumerate(names) if n.startswith("MI_W_Canyon_Rock_Far")]
        if not added:
            mesh.add_material(unreal.load_asset(W + "/MI_W_Canyon_Rock_Far"))
        mats = list(mesh.get_editor_property("static_materials"))
        mats[added[0] if added else -1].set_editor_property("material_slot_name", FAR_SLOT)
        mesh.set_editor_property("static_materials", mats)
        names = [str(m.material_slot_name) for m in mesh.get_editor_property("static_materials")]
        changed = True
        if FAR_SLOT not in names:
            unreal.log_error("[apex_bind_slots] {}: could not name the far slot ({})".format(mesh.get_name(), names))
            return False
    far = names.index(FAR_SLOT)
    for lod in range(FAR_FIRST_LOD, sms.get_lod_count(mesh)):
        for sec in range(mesh.get_num_sections(lod)):   # asking past the last section logs an engine error (commandlet rc 1)
            cur = sms.get_lod_material_slot(mesh, lod, sec)
            if cur < 0:
                break
            if cur == near:
                sms.set_lod_material_slot(mesh, far, lod, sec)
                changed = True
    return changed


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
    missing = {}
    bound = unbound = meshes = saved = far_lods = 0
    try:
        sms = unreal.new_object(unreal.StaticMeshEditorSubsystem)
    except Exception as exc:  # noqa: BLE001
        unreal.log_warning("[apex_bind_slots] no StaticMeshEditorSubsystem ({}); canyon LODs keep the near rock".format(exc))
        sms = None
    has_far = exists(W + "/MI_W_Canyon_Rock_Far")
    for a in reg.get_assets_by_path("/Game/NeonApex/Imported", recursive=True):
        if str(a.asset_class_path.asset_name) != "StaticMesh":
            continue
        pkg = str(a.package_name)
        mesh = a.get_asset()
        is_car = pkg.startswith("/Game/NeonApex/Imported/cars/")
        car = pkg.split("/")[5] if is_car else ""
        car_cap = "".join(w.capitalize() for w in re.split(r"[^A-Za-z0-9]+", car) if w)
        grp = group_of.get(pkg, "")
        changed = False
        if grp in FAR_GROUPS and has_far:
            try:
                changed = bind_far_lods(mesh, sms)
                far_lods += 1 if changed else 0
            except Exception as exc:  # noqa: BLE001
                unreal.log_error("[apex_bind_slots] {}: far LOD material: {}".format(mesh.get_name(), exc))
        mats = list(mesh.get_editor_property("static_materials"))
        for idx, sm in enumerate(mats):
            slot = str(sm.material_slot_name)
            base = slot[2:] if slot.startswith("M_") else slot
            cands = ([C + "/MI_Car_{}_{}".format(car_cap, base), C + "/MI_Car_" + base] if is_car
                     else [W + "/MI_W_{}__{}".format(grp, base), W + "/MI_W_" + base])
            if not is_car and "__" in base:      # a piece of another group's mesh (M_<group>__<Slot>): SM_City_StartGantry, the tunnel portals
                cands.append(W + "/MI_W_" + base.split("__", 1)[1])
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
                missing.setdefault("{}:{}".format(grp, slot), mesh.get_name())
                if not cur_path or not exists(cur_path):
                    mesh.set_material(idx, fallback)
                    changed = True
        if changed:
            unreal.EditorAssetLibrary.save_loaded_asset(mesh, False)
            saved += 1
        meshes += 1
    if far_lods:
        unreal.log("[apex_bind_slots] far rock material set on LOD{}+ of {} canyon meshes".format(FAR_FIRST_LOD, far_lods))
    if missing:
        unreal.log("[apex_bind_slots] no MI: " + ", ".join("{} ({})".format(k, v) for k, v in sorted(missing.items())))
    unreal.log("[apex_bind_slots] {} meshes ({} re-saved), {} slots bound, {} without an MI (engine fallback)".format(meshes, saved, bound, unbound))
    return 0


if __name__ == "__main__":
    run()
