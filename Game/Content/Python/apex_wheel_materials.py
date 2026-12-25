"""NITRO RIFT spinning wheels: imports the baked wheel art and builds its material (Unreal Editor Python).

Source: Game/SourceArt/WheelSpin (made by scripts/bake_wheel_spin.py from each car's own wheel mesh; see that file for
what the pictures hold). Creates, under /Game/NeonApex/Wheels:

  SM_<Wheel>_Base            the round parts of the wheel (tyre, barrel, lip, hub, brake disc), same slots as the wheel
  SM_<Wheel>_Rim             surface of revolution through the spoke faces, slot M_WheelBlur
  T_<Wheel>_Cov, T_<Wheel>_Nrm, T_TireSpin_{BC,N,ORM}
  M_Apex_WheelBlur           lit translucent rim, see below
  MI_WheelBlur_<Wheel>       one per baked wheel (textures only; the game copies the car's own rim / accent colours in)
  MI_TireSpin                MI_Car_Tire with the angle-averaged sidewall and tread

M_Apex_WheelBlur parameters
  CovTexture, NrmTexture                         the baked pictures
  Rim / Accent / Chrome {Color, Metallic, Roughness}, TrimColor
  RimOpacity   custom primitive data 0, default 1    fade against the modelled spokes
  BlurLevel    custom primitive data 1, default 7    0..7: band of the baked exposure (1.5, 3, 6 .. 96 degrees, full turn)
  Phase        custom primitive data 2, default 0    turns (0..1); the component itself never rotates
  Sweep        custom primitive data 3, default 1    0..1: how far past "spokes fully smeared" the wheel is
  GhostPhase   custom primitive data 4, default 0    turns; a faint spoke pattern that creeps round in the direction of
               travel, never faster than the eye can follow, so a fast wheel still reads as turning
  GhostBand, GhostAmount, Veil                       its softness, strength, and how much denser the fast disc looks
With no custom data (instanced side traffic) the wheel shows the fully turned disc.

Run by apex_setup.py; also on its own:  UnrealEditor-Cmd Game/NeonApex.uproject -run=pythonscript -script=<this file>
Meshes and textures are imported when missing or when their source is newer (APEX_WHEEL_REIMPORT=1 forces it).
"""
import json
import math
import os
import traceback

import unreal

import apex_car_materials as car

DIR = "/Game/NeonApex/Wheels"
EAL, MEL, MP = car.EAL, car.MEL, car.MP
ERRORS = []


def log(msg):
    unreal.log("[apex_wheel_materials] {}".format(msg))


def error(msg):
    ERRORS.append(msg)
    unreal.log_error("[apex_wheel_materials] ERROR: {}".format(msg))


def source_dir():
    return os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()), "SourceArt", "WheelSpin")


SAMPLE_UV_HLSL = r"""
// Row of the exposure band Level + Step (8 bands of 128 rows, 8 of padding each side). The mesh stores V = radius,
// which the FBX importer turns upside down.
float band = min(floor(clamp(Level, 0.0, 7.0)) + Step, 7.0);
return float2(UV.x + Phase, (band * 128.0 + 8.0 + saturate(1.0 - UV.y) * 112.0) / 1024.0);
"""

MIX_HLSL = "return lerp(A, B, frac(clamp(Level, 0.0, 6.9999)));"

COLOR_HLSL = r"""
float a = max(Cov.a, 1e-3);
float3 w = saturate(Cov.rgb / a);   // shares of the coverage: never above 1, whatever the compressor left at a = 0
float t = saturate(1.0 - w.r - w.g - w.b);
float shade = lerp(1.0, saturate(Nrm.b / a), 0.75);
return saturate((RimColor * w.r + AccentColor * w.g + ChromeColor * w.b + TrimColor * t) * shade);
"""

SCALAR_HLSL = r"""
float a = max(Cov.a, 1e-3);
float3 w = saturate(Cov.rgb / a);   // shares of the coverage: never above 1, whatever the compressor left at a = 0
return saturate(R * w.r + A * w.g + C * w.b + T * saturate(1.0 - w.r - w.g - w.b));
"""

ROUGH_HLSL = r"""
// Every facet that sweeps past during the exposure adds its own mirror direction: polished spokes turn satin.
float swept = saturate(Level / 4.0);
return clamp(max(Rough + 0.12 * swept, lerp(0.2, 0.42, swept)), 0.08, 1.0);
"""

NORMAL_HLSL = r"""
// Baked normal around the axle (radial, tangential) back to the mesh's local axes. U = angle / 360 from +X towards +Z;
// the outer face looks along -Y (left wheels; right wheels are mirrored by the component's scale).
float a = max(Cov.a, 1e-3);
float2 n = (saturate(Nrm.rg) * 2.0 - 1.0) / a;
n *= min(1.0, 0.95 / max(length(n), 1e-4));
float s, c;
sincos(UV.x * 6.28318531, s, c);
float3 radial = float3(c, 0.0, s);
float3 tangent = float3(-s, 0.0, c);
return normalize(radial * n.x + tangent * n.y + float3(0.0, -sqrt(saturate(1.0 - dot(n, n))), 0.0));
"""


ALPHA_HLSL = r"""
float s = saturate(Sweep);
float a = lerp(Cov.a, Ghost, GhostAmount * s);
// Black spokes averaged over an exposure all but vanish against a bright disc: the fast wheel gets a slightly denser veil.
a = 1.0 - pow(1.0 - saturate(a), 1.0 + Veil * s);
return saturate(a * Fade);
"""

CITY_HLSL = r"""
float f = 0.06 + 0.94 * pow(1.0 - nvN, 4.0);
float3 lamps = float3(0.52, 0.48, 0.44) * (0.10 + 0.75 * smoothstep(0.05, 0.75, nR.z) + 0.35 * exp(-pow((nR.z + 0.25) / 0.18, 2.0)));   // as painted_metal
return (City.Soft(nR, cP) * f * 0.35 + City.Soft(nR, cP) * (Color * 0.9 + 0.09) + lamps * (Color * 0.8 + 0.055 + 0.5 * f)) * NightEnv;
"""


def cpd(g, name, default, index, x, y):
    node = g.scalar(name, default, x, y, "Spin")
    node.set_editor_property("use_custom_primitive_data", True)
    node.set_editor_property("primitive_data_index", index)
    return node


def sampler(tex):
    # HDR (16-bit float) textures are plain linear colour.
    return car.sampler_for(tex)


def build_blur(mat, g, tex):
    car.configure(mat, blend="translucent", shading="lit")
    car.set_prop(mat, "translucency_lighting_mode",
                 car.enum_value(unreal.TranslucencyLightingMode, "TLM_SURFACE_PER_PIXEL_LIGHTING", "TLM_SURFACE"))
    # No screen-space reflections: on a cone of averaged normals they come out as hard-edged blotches.
    car.set_prop(mat, "screen_space_reflections", False, required=False)
    car.set_prop(mat, "output_translucent_velocity", True, required=False)
    car.set_prop(mat, "tangent_space_normal", False)
    opacity = cpd(g, "RimOpacity", 1.0, 0, -1700, 500)
    level = cpd(g, "BlurLevel", 7.0, 1, -1700, 0)
    phase = cpd(g, "Phase", 0.0, 2, -1700, 100)
    uv = g.texcoord(0, -1700, -100)
    maps = {}
    cov_obj = []
    for i, name in enumerate(("CovTexture", "NrmTexture")):
        obj = g.expr(unreal.MaterialExpressionTextureObjectParameter, -1300, -200 + i * 500, parameter_name=name,
                     group="Textures", texture=tex[i], sampler_type=sampler(tex[i]))
        cov_obj.append(obj)
        taps = []
        for step in (0, 1):
            y = -200 + i * 500 + step * 200
            suv = g.custom("BandUV{}".format(step), SAMPLE_UV_HLSL.replace("Step", str(float(step))),
                           [("UV", uv), ("Level", level), ("Phase", phase)], 2, -1300, y + 80)
            node = g.expr(unreal.MaterialExpressionTextureSample, -1000, y, texture=tex[i],
                          sampler_type=sampler(tex[i]))
            g.link_any(suv, "", node, ("UVs", "Coordinates"))
            g.link_any(obj, "", node, ("Tex", "TextureObject"))
            taps.append(node)
        maps[name] = g.custom("Mix" + name, MIX_HLSL, [("A", taps[0], "RGBA"), ("B", taps[1], "RGBA"), ("Level", level)], 4, -700,
                              -200 + i * 500)
    cov, nrm = maps["CovTexture"], maps["NrmTexture"]
    cols, metals, roughs = [], [], []
    for i, (n, c, m, r) in enumerate((("Rim", (0.3, 0.31, 0.33), 0.95, 0.25), ("Accent", (0.01, 0.8, 1.0), 0.4, 0.3),
                                      ("Chrome", (0.79, 0.81, 0.86), 1.0, 0.07))):
        cols.append((n + "Color", g.vector(n + "Color", c, -900, 900 + i * 250, n)))
        metals.append(("RAC"[i], g.scalar(n + "Metallic", m, -900, 1000 + i * 250, n)))
        roughs.append(("RAC"[i], g.scalar(n + "Roughness", r, -900, 1050 + i * 250, n)))
    cols.append(("TrimColor", g.vector("TrimColor", (0.0022, 0.0024, 0.003), -900, 1700, "Trim")))
    base = g.custom("RimColor", COLOR_HLSL, [("Cov", cov), ("Nrm", nrm)] + cols, 3, -350, -300)
    metal = g.custom("RimMetal", SCALAR_HLSL, [("Cov", cov)] + metals + [("T", g.const(0.0, -900, 1800))], 1, -350, -100)
    rough = g.custom("RimRough", SCALAR_HLSL, [("Cov", cov)] + roughs + [("T", g.const(0.55, -900, 1900))], 1, -350, 50)
    rough = g.custom("SweptRough", ROUGH_HLSL, [("Rough", rough), ("Level", level)], 1, -150, 50)
    local_n = g.custom("AxleNormal", NORMAL_HLSL, [("Cov", cov), ("Nrm", nrm), ("UV", uv)], 3, -350, 250)
    world_n = g.expr(unreal.MaterialExpressionTransform, -150, 250,
                     transform_source_type=car.enum_value(unreal.MaterialVectorCoordTransformSource, "TRANSFORMSOURCE_LOCAL"),
                     transform_type=car.enum_value(unreal.MaterialVectorCoordTransform, "TRANSFORM_WORLD"))
    g.link_any(local_n, "", world_n, ("Input", "", "VectorInput"))
    unit_n = g.custom("UnitNormal", "return normalize(N);", [("N", world_n)], 3, 50, 250)
    sweep = cpd(g, "Sweep", 1.0, 3, -1700, 700)
    ghost_phase = cpd(g, "GhostPhase", 0.0, 4, -1700, 800)
    g.scalar("Spokes", 10.0, -1700, 1000, "Spin")  # read by the game (UApexWheelMotionComponent)
    ghost_band = g.scalar("GhostBand", 3.0, -1700, 900, "Spin")
    guv = g.custom("GhostUV", SAMPLE_UV_HLSL.replace("Step", "0.0"), [("UV", uv), ("Level", ghost_band), ("Phase", ghost_phase)],
                   2, -1300, 900)
    ghost = g.expr(unreal.MaterialExpressionTextureSample, -1000, 900, texture=tex[0], sampler_type=sampler(tex[0]))
    g.link_any(guv, "", ghost, ("UVs", "Coordinates"))
    g.link_any(cov_obj[0], "", ghost, ("Tex", "TextureObject"))
    op = g.custom("RimAlpha", ALPHA_HLSL,
                  [("Cov", cov), ("Ghost", ghost, "A"), ("Fade", opacity), ("Sweep", sweep),
                   ("GhostAmount", g.scalar("GhostAmount", 0.22, -900, 2000, "Spin")),
                   ("Veil", g.scalar("Veil", 0.5, -900, 2100, "Spin"))], 1, -350, 500)
    g.out(base, MP.MP_BASE_COLOR)
    g.out(metal, MP.MP_METALLIC)
    g.out(rough, MP.MP_ROUGHNESS)
    g.out(unit_n, MP.MP_NORMAL)
    g.out(op, MP.MP_OPACITY)
    # Night tracks: the same city sheen the modelled rim wears (apex_car_materials.painted_metal), so the swap to the
    # spinning rim does not change its brightness.
    if hasattr(car, "night_env"):
        city = car.night_env(g, "SweptCityReflection", CITY_HLSL, [("Color", base)], g.camera_vector(-150, 700), unit_n, 100, 700)
        g.out(city, MP.MP_EMISSIVE_COLOR)


# -------------------------------------------------------------------------------------------------- import

def stale(path, src):
    """Missing asset, or the source file changed since the asset was written."""
    if os.environ.get("APEX_WHEEL_REIMPORT") == "1" or not EAL.does_asset_exist(path):
        return True
    disk = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir()),
                        path[len("/Game/"):] + ".uasset")
    return not os.path.isfile(disk) or os.path.getmtime(disk) < os.path.getmtime(src)


def run_task(src, name, options=None):
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", src)
    task.set_editor_property("destination_path", DIR)
    task.set_editor_property("destination_name", name)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    if options is not None:
        task.set_editor_property("options", options)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    asset = EAL.load_asset("{}/{}".format(DIR, name))
    if asset is None:
        error("import of {} failed".format(src))
    return asset


def import_texture(src, name, comp, srgb, flip_green=False, mips=True):
    path = "{}/{}".format(DIR, name)
    if not stale(path, src):
        return EAL.load_asset(path)
    tex = run_task(src, name)
    if tex is None:
        return None
    car.set_prop(tex, "compression_settings", car.enum_value(unreal.TextureCompressionSettings, comp))
    car.set_prop(tex, "srgb", srgb)
    car.set_prop(tex, "flip_green_channel", flip_green)
    car.set_prop(tex, "address_y", car.enum_value(unreal.TextureAddress, "TA_CLAMP"))
    # Always resident: the spinning rim appears within a frame or two, and a low streamed mip looks like extra blur.
    car.set_prop(tex, "never_stream", True, required=False)
    if not mips:
        car.set_prop(tex, "mip_gen_settings", car.enum_value(unreal.TextureMipGenSettings, "TMGS_NO_MIPMAPS"))
    EAL.save_loaded_asset(tex, only_if_is_dirty=False)
    return tex


def import_mesh(src, name, percents):
    path = "{}/{}".format(DIR, name)
    if not stale(path, src):
        return EAL.load_asset(path)
    import apex_import_assets as imp
    ui = unreal.FbxImportUI()
    for k, v in (("import_mesh", True), ("import_as_skeletal", False), ("import_materials", False),
                 ("import_textures", False), ("import_animations", False), ("automated_import_should_detect_type", False)):
        car.set_prop(ui, k, v)
    car.set_prop(ui, "mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
    sm = ui.get_editor_property("static_mesh_import_data")
    for k, v in (("combine_meshes", True), ("auto_generate_collision", False), ("generate_lightmap_u_vs", False),
                 ("remove_degenerates", True), ("convert_scene_unit", False), ("import_uniform_scale", 1.0)):
        car.set_prop(sm, k, v, required=False)
    car.set_prop(sm, "normal_import_method", unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS)
    mesh = run_task(src, name, ui)
    if mesh is None:
        return None
    # Reduced LODs from the mesh itself (the round parts simplify cleanly).
    done = False
    for lib in imp.lod_libraries():
        if done or not hasattr(lib, "set_lods"):
            continue
        opts = unreal.StaticMeshReductionOptions() if hasattr(unreal, "StaticMeshReductionOptions") else unreal.EditorScriptingMeshReductionOptions()
        opts.set_editor_property("auto_compute_lod_screen_size", False)
        cls = unreal.StaticMeshReductionSettings if hasattr(unreal, "StaticMeshReductionSettings") else unreal.EditorScriptingMeshReductionSettings
        opts.set_editor_property("reduction_settings", [cls(percent_triangles=p, screen_size=s) for p, s in percents])
        try:
            done = lib.set_lods(mesh, opts) == len(percents)
        except Exception as exc:  # noqa: BLE001
            log("{}: set_lods via {}: {}".format(name, type(lib).__name__, exc))
    if not done:
        log("{}: no reduced LODs (kept LOD0)".format(name))
    EAL.save_loaded_asset(mesh, only_if_is_dirty=False)
    return mesh


def instance(name, parent, textures, scalars=None):
    path = "{}/{}".format(DIR, name)
    if EAL.does_asset_exist(path):
        mi = EAL.load_asset(path)
    else:
        mi = unreal.AssetToolsHelpers.get_asset_tools().create_asset(name, DIR, unreal.MaterialInstanceConstant,
                                                                      unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, parent)
    for key, tex in textures.items():
        if tex is None or not MEL.set_material_instance_texture_parameter_value(mi, key, tex):
            got = MEL.get_material_instance_texture_parameter_value(mi, key) if tex is not None else None
            if got != tex or tex is None:
                error("{}: texture parameter {} not set".format(name, key))
    for key, value in (scalars or {}).items():
        MEL.set_material_instance_scalar_parameter_value(mi, key, value)
    MEL.update_material_instance(mi)
    EAL.save_asset(path, only_if_is_dirty=False)
    return mi


def main():
    del ERRORS[:]
    src = source_dir()
    jpath = os.path.join(src, "wheel_spin.json")
    if not os.path.isfile(jpath):
        error("{} is missing: run scripts/bake_wheel_spin.py with Blender".format(jpath))
        return len(ERRORS)
    if not EAL.does_directory_exist(DIR):
        EAL.make_directory(DIR)
    wheels = json.load(open(jpath))["wheels"]
    import apex_import_assets as imp
    prev = imp.force_legacy_fbx()
    arts = {}
    try:
        for name in sorted(wheels):
            cov = import_texture(os.path.join(src, "T_{}_Cov.png".format(name)), "T_{}_Cov".format(name), "TC_BC7", False)
            nrm = import_texture(os.path.join(src, "T_{}_Nrm.png".format(name)), "T_{}_Nrm".format(name), "TC_HDR", False)
            base = import_mesh(os.path.join(src, "SM_{}_Base.fbx".format(name)), "SM_{}_Base".format(name),
                               [(1.0, 1.0), (0.45, 0.12), (0.2, 0.05), (0.08, 0.02)])
            rim = import_mesh(os.path.join(src, "SM_{}_Rim.fbx".format(name)), "SM_{}_Rim".format(name),
                              [(1.0, 1.0), (0.4, 0.08), (0.15, 0.03)])
            if cov and nrm and base and rim:
                arts[name] = (cov, nrm, rim)
        tire = {k: import_texture(os.path.join(src, "T_TireSpin_{}.png".format(k)), "T_TireSpin_{}".format(k), c, s, f, False)
                for k, c, s, f in (("BC", "TC_DEFAULT", True, False), ("N", "TC_NORMALMAP", False, True), ("ORM", "TC_MASKS", False, False))}
    finally:
        imp.restore_fbx(prev)
    if not arts:
        error("no wheel art imported")
        return len(ERRORS)

    first = arts[sorted(arts)[0]]
    path = "{}/M_Apex_WheelBlur".format(DIR)
    if EAL.does_asset_exist(path):
        mat = EAL.load_asset(path)
        MEL.delete_all_material_expressions(mat)
    else:
        mat = unreal.AssetToolsHelpers.get_asset_tools().create_asset("M_Apex_WheelBlur", DIR, unreal.Material, unreal.MaterialFactoryNew())
    try:
        build_blur(mat, car.Graph(mat), first)
    except Exception as exc:  # noqa: BLE001
        error("M_Apex_WheelBlur graph: {}\n{}".format(exc, traceback.format_exc()))
    MEL.recompile_material(mat)
    EAL.save_asset(path, only_if_is_dirty=False)

    for name, (cov, nrm, rim) in arts.items():
        mi = instance("MI_WheelBlur_{}".format(name), mat, {"CovTexture": cov, "NrmTexture": nrm},
                      {"GhostBand": float(max(0, min(6, round(math.log(0.4 * 360.0 / wheels[name]["spokes"] / 1.5, 2))))),
                       "Spokes": float(wheels[name]["spokes"])})
        rim.set_material(0, mi)
        EAL.save_loaded_asset(rim, only_if_is_dirty=False)
    tyre = EAL.load_asset(car.asset_path("MI_Car_Tire")) if EAL.does_asset_exist(car.asset_path("MI_Car_Tire")) else None
    if tyre is None:
        error("MI_Car_Tire is missing (run apex_car_materials first)")
    else:
        instance("MI_TireSpin", tyre, {"BaseColorTexture": tire["BC"], "NormalTexture": tire["N"], "ORMTexture": tire["ORM"]})
    log("{} wheels, {} error(s)".format(len(arts), len(ERRORS)))
    unreal.log("APEX_WHEEL_MATERIALS: {}".format("OK" if not ERRORS else "FAILED ({} errors)".format(len(ERRORS))))
    return len(ERRORS)


if __name__ == "__main__":
    if main():
        raise RuntimeError("apex_wheel_materials failed")
