"""NITRO RIFT road detail materials (environment/road_detail): the mesh-decal master and its slot MIs.

Called by apex_setup.main() after apex_world_materials (main() returns the number of errors). Safe to re-run.
Standalone: -run=pythonscript -script=<this file> (borrows apex_setup's graph helpers through apex_world_materials).

Creates under /Game/NeonApex/Materials/World/:
  M_Apex_RoadDecal                     mesh decal master (Deferred Decal domain, translucent -> DBuffer colour, normal,
                                       roughness/metallic). Works on instanced static meshes, so AApexTrack's road decals
                                       (ApexRoadDecals.cpp) are one ISM per decal mesh. Opacity = BC.a x Opacity.
                                       Puddle mode (IsPuddle 1): opacity follows MPC Wetness, rain ripples inside _M.r.
  MI_W_environment_road_detail__Decal_{Damage,Puddles,Markings,Skids,Metal}
                                       one MI per decals.json atlas (the slot names of SM_RoadDetail_Decal_*), so the
                                       registry and apex_bind_slots.py bind every mesh decal.

The ribbon itself lives in M_Apex_Road (apex_world_materials.py, UseRibbon branch); the furniture slot
(M_RoadDetail_Metal) is bound to MI_W_RoadDetail_Metal by apex_world_materials' MI table.

DECAL_MODE = "masked" swaps the master to a lit masked surface material (opaque pass, dithered edges) in case mesh
decals on ISMs ever misbehave on a platform; the C++ side does not care which one it gets.
"""

import os
import traceback

import unreal

PREFIX = "[apex_road_detail]"
GROUP = "environment_road_detail"
MASTER = "M_Apex_RoadDecal"
DECAL_MODE = "dbuffer"   # "dbuffer" (mesh decal, preferred) or "masked" (lit masked surface fallback)
# APEX_DECAL_DEBUG=1 in the environment: every decal draws flat magenta (full where BC.a > 0.02, 35 % over the rest of
# its quad), to prove on screen that the decal pass renders. Never leave it on for a real setup.
DEBUG = os.environ.get("APEX_DECAL_DEBUG", "") == "1"

# One MI per atlas: slot name -> (texture prefix, scalar overrides).
ATLASES = (
    ("M_Decal_Damage", "T_Decal_Damage", {"Opacity": 0.95, "RoughnessScale": 1.0}),
    # The water's alpha is authored at ~0.6 (so the ribbon shows through), but a DBuffer decal blends roughness with the
    # same opacity: at 0.6 the road's ~0.2 stayed in and the puddle blurred. x1.7 makes the water core opaque (BC ~0.11
    # sRGB is the wet ribbon's own darkness, so the colour barely moves) and keeps the feathered shoreline.
    ("M_Decal_Puddles", "T_Decal_Puddles", {"Opacity": 1.7, "IsPuddle": 1.0, "RoughnessScale": 1.0}),
    ("M_Decal_Markings", "T_Decal_Markings", {"Opacity": 0.92, "RoughnessScale": 1.0}),
    ("M_Decal_Skids", "T_Decal_Skids", {"Opacity": 1.0, "RoughnessScale": 1.0}),
    ("M_Decal_Metal", "T_RoadDetail_Metal", {"Opacity": 1.0, "RoughnessScale": 1.0}),
)

DECAL_BASE_HLSL = "return BC.rgb * Tint;"
DECAL_OPACITY_HLSL = r"""
float a = saturate(BC.a * Opacity);
// Puddles dry out with the street: full at Wetness >= 1 / WetGain, gone on a dry road.
a *= lerp(1.0, saturate(Wet * WetGain), saturate(IsPuddle));
return a;
"""
DECAL_ROUGH_HLSL = "return saturate(ORM.g * RoughnessScale);"
DECAL_METAL_HLSL = "return saturate(ORM.b * MetallicScale);"
DECAL_NORMAL_HLSL = r"""
float3 n = N.xyz;
n.xy *= NormalStrength;
n.xy += R.xy * (RippleStrength * Rain * PM.r * saturate(IsPuddle));
return normalize(n);
"""
DECAL_MASK_HLSL = "return A;"

AWM = None   # apex_world_materials (graph adapter, texture lookups, MI builder)
ERRORS = []


def log(msg):
    unreal.log("{} {}".format(PREFIX, msg))


def warn(msg):
    unreal.log_warning("{} WARNING: {}".format(PREFIX, msg))


def error(msg):
    ERRORS.append(msg)
    unreal.log_error("{} ERROR: {}".format(PREFIX, msg))


def _bind_helpers():
    """apex_world_materials with its S (apex_setup) set; standalone runs import apex_setup as a plain module."""
    global AWM
    import apex_world_materials as awm
    if getattr(awm, "S", None) is None:
        import apex_setup  # imported as a module: its main() does not run
        awm.S = apex_setup
    AWM = awm
    return AWM


def build_decal_master(ctx, mat, w):
    S = AWM.S
    uv = w.uv(0)
    if DECAL_MODE == "dbuffer":
        S.configure(mat, blend="translucent", shading="lit")
        S.set_prop(mat, "material_domain", S.enum_value(unreal.MaterialDomain, "MD_DEFERRED_DECAL"))
        S.set_prop(mat, "used_with_instanced_static_meshes", True, required=False)
    else:
        AWM.configure_world(mat, blend="masked", shading="lit", two_sided=False, nanite=False)
        S.set_prop(mat, "dithered_lod_transition", False, required=False)

    bc = w.tex("DecalBC", ("T_Decal_Damage_BC",), uv, (0.1, 0.1, 0.1, 0.0))
    nrm = w.tex("DecalN", ("T_Decal_Damage_N",), uv, (0.0, 0.0, 1.0, 1.0))
    orm = w.tex("DecalORM", ("T_Decal_Damage_ORM",), uv, (1.0, 0.6, 0.0, 1.0))
    pm = w.tex("DecalM", ("T_Decal_Puddles_M",), uv, (0.0, 0.0, 0.0, 0.0))
    ripple_uv = w.custom("RippleUV", AWM.RIPPLE_UV_HLSL, [("WP", w.wp()), ("Time", w.time())], 2, col=5)
    ripple = w.tex("RippleN", AWM.RIPPLE, ripple_uv, (0.0, 0.0, 1.0, 1.0))
    is_puddle = w.scalar("IsPuddle", 0.0)

    base = w.custom("DecalBase", DECAL_BASE_HLSL, [("BC", bc), ("Tint", w.vector("Tint", (1.0, 1.0, 1.0)))], 3, col=1)
    opacity = w.custom("DecalOpacity", DECAL_OPACITY_HLSL,
                       [("BC", bc), ("Opacity", w.scalar("Opacity", 1.0)), ("Wet", w.mpc("Wetness")),
                        ("WetGain", w.scalar("WetGain", 1.6)), ("IsPuddle", is_puddle)], 1, col=1)
    rough = w.custom("DecalRoughness", DECAL_ROUGH_HLSL,
                     [("ORM", orm), ("RoughnessScale", w.scalar("RoughnessScale", 1.0))], 1, col=1)
    metal = w.custom("DecalMetallic", DECAL_METAL_HLSL,
                     [("ORM", orm), ("MetallicScale", w.scalar("MetallicScale", 1.0))], 1, col=1)
    normal = w.custom("DecalNormal", DECAL_NORMAL_HLSL,
                      [("N", nrm), ("R", ripple), ("PM", pm), ("Rain", w.mpc("RainAmount")), ("IsPuddle", is_puddle),
                       ("NormalStrength", w.scalar("NormalStrength", 1.0)),
                       ("RippleStrength", w.scalar("RippleStrength", 1.2))], 3, col=1)
    if DEBUG:
        warn("APEX_DECAL_DEBUG: {} draws flat magenta".format(MASTER))
        base = w.custom("DecalDebugBase", "return float3(1.0, 0.0, 1.0);", [("BC", bc)], 3, col=1)
        opacity = w.custom("DecalDebugOpacity", "return BC.a > 0.02 ? 1.0 : 0.35;", [("BC", bc)], 1, col=1)
    w.out(base, "MP_BASE_COLOR")
    w.out(rough, "MP_ROUGHNESS")
    w.out(metal, "MP_METALLIC")
    w.out(normal, "MP_NORMAL")
    if DECAL_MODE == "dbuffer":
        w.out(opacity, "MP_OPACITY")
    else:
        w.out(opacity, "MP_OPACITY_MASK")


def report_textures(ctx):
    """Log the import settings the decals and the ribbon depend on (normal maps must be green-flipped)."""
    for name in ("T_Road_Ribbon_N", "T_Road_RibbonNeon_N", "T_Decal_Damage_N", "T_Decal_Puddles_N",
                 "T_Road_Ribbon_WetMask", "T_Road_Ribbon2L_WetMask", "T_Decal_Puddles_M"):
        tex = ctx.imported.texture(name)
        if tex is None:
            log("  {}: not imported".format(name))
            continue
        try:
            log("  {}: srgb={} flip_green={} compression={}".format(
                name, tex.get_editor_property("srgb"), tex.get_editor_property("flip_green_channel"),
                tex.get_editor_property("compression_settings")))
        except Exception as exc:  # noqa: BLE001
            log("  {}: {}".format(name, exc))


def report_meshes(ctx):
    """Bounds of the meshes ApexRoadDecals.cpp places (it reads sizes from the bounds, X = along the road)."""
    for name in ("SM_RoadDetail_Decal_Skid_Straight_Tile", "SM_RoadDetail_Decal_Text_SLOW_Long",
                 "SM_RoadDetail_Decal_Puddle_F", "SM_RoadDetail_Drain_Curb_A", "SM_RoadDetail_TrenchDrain_2m",
                 "SM_RoadDetail_Manhole_Round_A"):
        e = ctx.imported.entry(name)
        if not e or not e.get("path"):
            continue
        mesh = unreal.EditorAssetLibrary.load_asset(e["path"])
        if mesh is None:
            warn("{} did not load".format(name))
            continue
        try:
            box = mesh.get_bounding_box()
            log("  {}: min {} max {}".format(name, box.min, box.max))
        except Exception as exc:  # noqa: BLE001
            log("  {}: bounds unavailable ({})".format(name, exc))


def main():
    del ERRORS[:]
    try:
        awm = _bind_helpers()
    except Exception as exc:  # noqa: BLE001
        error("helpers: {}\n{}".format(exc, traceback.format_exc()))
        return len(ERRORS)
    ctx = awm.Ctx()
    if not ctx.imported.has_group(GROUP):
        log("{} not imported; nothing to do".format(GROUP))
        return 0
    log("road detail materials starting (decal mode {})".format(DECAL_MODE))
    try:
        ctx.mpc = unreal.EditorAssetLibrary.load_asset("{}/{}".format(awm.WORLD_DIR, awm.MPC_NAME))
    except Exception:  # noqa: BLE001
        ctx.mpc = None
    if not awm.build_master(ctx, MASTER, build_decal_master):
        error("{} did not build cleanly".format(MASTER))

    made = 0
    for slot, prefix, scalars in ATLASES:
        name = awm.slot_mi_name(slot, GROUP)
        textures = {"DecalBC": prefix + "_BC", "DecalN": prefix + "_N", "DecalORM": prefix + "_ORM"}
        if ctx.imported.texture(prefix + "_M") is not None:
            textures["DecalM"] = prefix + "_M"
        spec = awm.mi(name, MASTER, scalars, None, textures, None, req="tex:{}_BC".format(prefix))
        try:
            res = awm.build_mi(ctx, spec)
        except Exception as exc:  # noqa: BLE001
            error("{}: {}\n{}".format(name, exc, traceback.format_exc()))
            res = False
        if res is None:
            continue
        if res:
            made += 1
            log("  saved {}".format(name))
        else:
            error("{} failed".format(name))
    log("decal MIs: {}/{} saved".format(made, len(ATLASES)))
    report_textures(ctx)
    report_meshes(ctx)
    # Errors raised inside the shared helpers also land in apex_setup's own list (so the setup summary sees them).
    return len(ERRORS)


if __name__ == "__main__":
    rc = main()
    if rc:
        unreal.log_error("APEX_ROAD_DETAIL: FAILED ({} errors)".format(rc))
    else:
        unreal.log("APEX_ROAD_DETAIL: OK")
