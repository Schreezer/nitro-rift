"""NITRO RIFT VFX mesh + 3D logo materials (assets-src vfx/ and ui/ groups).

Called by apex_setup.main() after apex_world_materials (main() returns the number of errors). Safe to re-run.
Standalone: -run=pythonscript -script=<this file> -AllowCommandletRendering (borrows apex_setup's graph helpers through
apex_world_materials; it does not re-run the slot binder, the MI names never change).

Creates under /Game/NeonApex/Materials/World/ (names follow the binder contract MI_W_<group>__<slot>, so
apex_bind_slots.py and UApexAssetRegistry pick them up without code changes):

  M_Apex_VFXMeshAdd   unlit, additive, two-sided translucent master for the VFX meshes (vfx/README.md recipes):
                        uv   = lerp(UV0, UV1, UseUV1) * (TileU, TileV) + (PanU, PanV) * Time
                        heat = MaskTex(uv).r ^ MaskPower * lerp(1, VertexColor.A, UseVertexAlpha)
                        col  = lerp(Tint, Ramp(heat, RampRow) * Tint, UseRamp), white-hot above HotCore
                        Emissive = col * heat * Strength * Fade * fresnel(FresnelExp) * radial(RadialFade)
                      Fade (default 1) is the runtime knob (NitroAmount / BoostAmount / shockwave life) for MIDs.
  M_Apex_LogoSurface  lit opaque (Nanite-safe) master for SM_UI_Logo3D: Color -> ColorTop gradient over the local Z
                      cap height (0..100 cm), Metallic, Roughness, EmissiveColor x EmissiveStrength.

  MI_W_vfx__VFX_NitroOuter / __VFX_NitroCore   SM_VFX_NitroCone: noise streak panned along V, ramp row 0, vertex alpha,
                                               fresnel-softened outer shell (x8) and a hot core (x20).
  MI_W_vfx__VFX_Shockwave                      SM_VFX_ShockwaveRing: T_VFX_ShockwaveRing_M through UV1, magenta with a
                                               white-hot lip, strength 6.
  MI_W_vfx__VFX_SpeedLines                     SM_VFX_SpeedTunnel: T_VFX_SpeedLines_Tile_M tiled (3, 2), panned 4
                                               tiles/s along V, vertex alpha end fade, strength 2.
  MI_W_ui__Logo{Chrome,SideCyan,SideMagenta,RimEmissiveCyan,RimEmissiveMagenta,RiftEmissive,RiftEdgeEmissive}
                                               SM_UI_Logo3D slots with the ui manifest values (emissive scaled ~x1.5 for
                                               UE bloom at the title exposure).

The VFX meshes are not Nanite (< 5k tris), so additive MIs draw on them. The logo is Nanite (8k tris): its master is
opaque and carries bUsedWithNanite.
"""

import traceback

import unreal

PREFIX = "[apex_vfx]"
VFX_GROUP = "vfx"
UI_GROUP = "ui"
VFX_MASTER = "M_Apex_VFXMeshAdd"
LOGO_MASTER = "M_Apex_LogoSurface"

AWM = None   # apex_world_materials (graph adapter, texture lookups, MI builder)
ERRORS = []

VFX_UV_HLSL = r"""
float2 uv = lerp(UV0, UV1, saturate(UseUV1));
return uv * float2(TileU, TileV) + float2(PanU, PanV) * Time;
"""
VFX_HEAT_HLSL = r"""
float m = pow(saturate(M.r), max(MaskPower, 0.01));
float a = lerp(1.0, saturate(VA), saturate(UseVertexAlpha));
return saturate(m * a);
"""
VFX_RAMP_UV_HLSL = r"""
return float2(saturate(Heat * RampScale), (clamp(RampRow, 0.0, 3.0) + 0.5) * 0.25);
"""
VFX_EMISSIVE_HLSL = r"""
float3 c = lerp(Tint, Ramp.rgb * Tint, saturate(UseRamp));
// White-hot where the heat is highest (the nozzle core, the ring's leading lip).
c = lerp(c, float3(1.0, 1.0, 1.0) * max(max(c.r, c.g), c.b), saturate((Heat - HotCore) / max(1.0 - HotCore, 0.001)));
float f = 1.0;
if (FresnelExp > 0.0)
{
    f = pow(saturate(abs(dot(normalize(N), normalize(V)))), FresnelExp);
}
// Optional radial fade on UV0.V (ShockwaveRing polar V: 0 centre -> 1 rim; NitroCone V: 0 nozzle -> 1 tip).
float r = 1.0;
if (RadialFade > 0.0)
{
    r = pow(saturate(1.0 - UV0.y), RadialFade);
}
return c * Heat * Strength * Fade * f * r;
"""

LOGO_HEIGHT_HLSL = r"""
return saturate(P.z / max(CapHeight, 1.0));
"""
LOGO_BASE_HLSL = r"""
float g = saturate(H * GradientAmount);
// Chrome: a soft horizon band just under the middle of the cap height reads as a reflected skyline.
float band = exp(-pow((H - 0.42) * 9.0, 2.0)) * BandAmount;
return lerp(Color, ColorTop, g) * (1.0 - band * 0.6);
"""
LOGO_EMIS_HLSL = r"""
return EmissiveColor * EmissiveStrength;
"""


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


# ----------------------------------------------------------------------------------------- masters

def build_vfx_master(ctx, mat, w):
    S = AWM.S
    AWM.configure_world(mat, blend="additive", shading="unlit", two_sided=True, nanite=False)
    S.set_prop(mat, "disable_depth_test", False, required=False)

    time = w.time()
    uv = w.custom("VFXUV", VFX_UV_HLSL,
                  [("UV0", w.uv(0)), ("UV1", w.uv(1)), ("Time", time),
                   ("UseUV1", w.scalar("UseUV1", 0.0)),
                   ("TileU", w.scalar("TileU", 2.0)), ("TileV", w.scalar("TileV", 1.2)),
                   ("PanU", w.scalar("PanU", 0.0)), ("PanV", w.scalar("PanV", -3.0))], 2, col=5)
    mask = w.tex("MaskTex", ("T_VFX_Noise_Streak_M",), uv, (0.5, 0.5, 0.5, 1.0))
    vc = w.vcolor()
    heat = w.custom("VFXHeat", VFX_HEAT_HLSL,
                    [("M", mask), ("VA", (vc, "A")),
                     ("MaskPower", w.scalar("MaskPower", 1.0)),
                     ("UseVertexAlpha", w.scalar("UseVertexAlpha", 1.0))], 1, col=3)
    ramp_uv = w.custom("VFXRampUV", VFX_RAMP_UV_HLSL,
                       [("Heat", heat), ("RampRow", w.scalar("RampRow", 0.0)),
                        ("RampScale", w.scalar("RampScale", 1.0))], 2, col=3)
    ramp = w.tex("RampTex", ("T_VFX_Ramps_E",), ramp_uv, (0.25, 0.55, 1.0, 1.0), col=2)
    cam = w.g.expr(unreal.MaterialExpressionCameraVectorWS, *w.pos(7))
    emis = w.custom("VFXEmissive", VFX_EMISSIVE_HLSL,
                    [("Ramp", ramp), ("Heat", heat), ("Tint", w.vector("Tint", (1.0, 1.0, 1.0))),
                     ("UseRamp", w.scalar("UseRamp", 1.0)), ("HotCore", w.scalar("HotCore", 0.85)),
                     ("N", w.vnormal()), ("V", cam), ("FresnelExp", w.scalar("FresnelExp", 0.0)),
                     ("UV0", w.uv(0)), ("RadialFade", w.scalar("RadialFade", 0.0)),
                     ("Strength", w.scalar("Strength", 8.0)), ("Fade", w.scalar("Fade", 1.0))], 3, col=1)
    w.out(emis, "MP_EMISSIVE_COLOR")


def local_position(w):
    cls = getattr(unreal, "MaterialExpressionLocalPosition", None)
    if cls is not None:
        return w.g.expr(cls, *w.pos(7))
    warn("MaterialExpressionLocalPosition missing; logo gradient uses world Z minus object Z")
    wp = w.wp()
    obj = w.g.expr(unreal.MaterialExpressionObjectPositionWS, *w.pos(7))
    return w.custom("LocalZ", "return W - O;", [("W", wp), ("O", obj)], 3, col=6)


def build_logo_master(ctx, mat, w):
    AWM.configure_world(mat, blend="opaque", shading="lit", two_sided=False, nanite=True)
    height = w.custom("LogoHeight", LOGO_HEIGHT_HLSL,
                      [("P", local_position(w)), ("CapHeight", w.scalar("CapHeight", 100.0))], 1, col=4)
    base = w.custom("LogoBase", LOGO_BASE_HLSL,
                    [("H", height), ("Color", w.vector("Color", (0.5, 0.5, 0.5))),
                     ("ColorTop", w.vector("ColorTop", (0.5, 0.5, 0.5))),
                     ("GradientAmount", w.scalar("GradientAmount", 1.0)),
                     ("BandAmount", w.scalar("BandAmount", 0.0))], 3, col=2)
    emis = w.custom("LogoEmissive", LOGO_EMIS_HLSL,
                    [("EmissiveColor", w.vector("EmissiveColor", (0.0, 0.0, 0.0))),
                     ("EmissiveStrength", w.scalar("EmissiveStrength", 0.0))], 3, col=2)
    w.out(base, "MP_BASE_COLOR")
    w.out(w.scalar("Metallic", 0.0), "MP_METALLIC")
    w.out(w.scalar("Roughness", 0.5), "MP_ROUGHNESS")
    w.out(emis, "MP_EMISSIVE_COLOR")


# ----------------------------------------------------------------------------------------- MI table

def vfx_mis():
    mi = AWM.mi
    name = AWM.slot_mi_name
    return [
        # vfx/README.md: heat = Noise_Streak(UV * (2, 1.2) + (0, -Time * 3)) * VertexColor.A; Ramps row 0; x8 / x20.
        mi(name("M_VFX_NitroOuter", VFX_GROUP), VFX_MASTER,
           {"TileU": 2.0, "TileV": 1.2, "PanV": -3.0, "RampRow": 0.0, "UseRamp": 1.0, "Strength": 8.0,
            "FresnelExp": 2.0, "HotCore": 0.92, "RadialFade": 0.6},
           {"Tint": (1.0, 1.0, 1.0)}, {"MaskTex": "T_VFX_Noise_Streak_M", "RampTex": "T_VFX_Ramps_E"}),
        mi(name("M_VFX_NitroCore", VFX_GROUP), VFX_MASTER,
           {"TileU": 2.0, "TileV": 1.2, "PanV": -3.6, "RampRow": 0.0, "UseRamp": 1.0, "Strength": 20.0,
            "MaskPower": 0.7, "HotCore": 0.6, "RadialFade": 1.2},
           {"Tint": (1.0, 1.0, 1.0)}, {"MaskTex": "T_VFX_Noise_Streak_M", "RampTex": "T_VFX_Ramps_E"}),
        # UV1 maps T_VFX_ShockwaveRing_M directly; magenta (nitro tier 3 / shockwave colour) with a white-hot lip.
        mi(name("M_VFX_Shockwave", VFX_GROUP), VFX_MASTER,
           {"UseUV1": 1.0, "TileU": 1.0, "TileV": 1.0, "PanU": 0.0, "PanV": 0.0, "UseRamp": 0.0,
            "UseVertexAlpha": 0.0, "Strength": 6.0, "HotCore": 0.7},
           {"Tint": "#FF2BD6"}, {"MaskTex": "T_VFX_ShockwaveRing_M", "RampTex": "T_VFX_Ramps_E"}),
        # Speed tunnel: tiling (3, 2), 2..6 tiles/s along V, faded by vertex alpha at both ends; strength 1..3.
        mi(name("M_VFX_SpeedLines", VFX_GROUP), VFX_MASTER,
           {"TileU": 3.0, "TileV": 2.0, "PanV": -4.0, "UseRamp": 0.0, "UseVertexAlpha": 1.0, "Strength": 2.0,
            "HotCore": 0.95},
           {"Tint": "#BFEFFF"}, {"MaskTex": "T_VFX_SpeedLines_Tile_M", "RampTex": "T_VFX_Ramps_E"}),
    ]


def logo_mis():
    mi = AWM.mi
    name = AWM.slot_mi_name
    cyan, magenta = "#19E6FF", "#FF2BD6"
    return [
        mi(name("M_LogoChrome", UI_GROUP), LOGO_MASTER,
           {"Metallic": 1.0, "Roughness": 0.1, "GradientAmount": 1.0, "BandAmount": 1.0},
           {"Color": "#5E6678", "ColorTop": "#F2F6FF"}),
        mi(name("M_LogoSideCyan", UI_GROUP), LOGO_MASTER,
           {"Metallic": 0.9, "Roughness": 0.22, "GradientAmount": 0.0, "EmissiveStrength": 0.9},
           {"Color": cyan, "ColorTop": cyan, "EmissiveColor": cyan}),
        mi(name("M_LogoSideMagenta", UI_GROUP), LOGO_MASTER,
           {"Metallic": 0.9, "Roughness": 0.22, "GradientAmount": 0.0, "EmissiveStrength": 0.9},
           {"Color": magenta, "ColorTop": magenta, "EmissiveColor": magenta}),
        mi(name("M_LogoRimEmissiveCyan", UI_GROUP), LOGO_MASTER,
           {"Metallic": 0.0, "Roughness": 0.4, "GradientAmount": 0.0, "EmissiveStrength": 9.0},
           {"Color": cyan, "ColorTop": cyan, "EmissiveColor": cyan}),
        mi(name("M_LogoRimEmissiveMagenta", UI_GROUP), LOGO_MASTER,
           {"Metallic": 0.0, "Roughness": 0.4, "GradientAmount": 0.0, "EmissiveStrength": 9.0},
           {"Color": magenta, "ColorTop": magenta, "EmissiveColor": magenta}),
        mi(name("M_LogoRiftEmissive", UI_GROUP), LOGO_MASTER,
           {"Metallic": 0.0, "Roughness": 0.3, "GradientAmount": 0.0, "EmissiveStrength": 6.0},
           {"Color": "#FFFFFF", "ColorTop": "#FFFFFF", "EmissiveColor": "#E8F6FF"}),
        mi(name("M_LogoRiftEdgeEmissive", UI_GROUP), LOGO_MASTER,
           {"Metallic": 0.0, "Roughness": 0.3, "GradientAmount": 0.0, "EmissiveStrength": 6.0},
           {"Color": "#9A4DFF", "ColorTop": "#9A4DFF", "EmissiveColor": "#9A4DFF"}),
    ]


def build_mis(ctx, specs):
    made = 0
    for spec in specs:
        try:
            res = AWM.build_mi(ctx, spec)
        except Exception as exc:  # noqa: BLE001
            error("{}: {}\n{}".format(spec["name"], exc, traceback.format_exc()))
            continue
        if res is None:
            continue
        if res:
            made += 1
            log("  saved {}".format(spec["name"]))
        else:
            error("{} failed".format(spec["name"]))
    return made


def coverage(ctx, group):
    """Slots of this group's meshes that still have no MI (the binder would leave them on the engine fallback)."""
    unbound = []
    total = 0
    for grp, asset, slots in ctx.imported.mesh_slots():
        if grp != group:
            continue
        for slot in slots:
            total += 1
            if not (AWM.mi_exists(ctx, AWM.slot_mi_name(slot, group)) or AWM.mi_exists(ctx, AWM.slot_mi_name(slot))):
                unbound.append("{}:{}".format(asset, slot))
    log("coverage {}: {} slots, {} unbound{}".format(group, total, len(unbound),
                                                      (" (" + ", ".join(unbound) + ")") if unbound else ""))
    return unbound


def main():
    del ERRORS[:]
    try:
        awm = _bind_helpers()
    except Exception as exc:  # noqa: BLE001
        error("helpers: {}\n{}".format(exc, traceback.format_exc()))
        return len(ERRORS)
    ctx = awm.Ctx()
    groups = [g for g in (VFX_GROUP, UI_GROUP) if ctx.imported.has_group(g)]
    if not groups:
        log("vfx / ui not imported; nothing to do")
        return 0
    log("vfx + logo materials starting ({})".format(", ".join(groups)))

    if VFX_GROUP in groups:
        if not awm.build_master(ctx, VFX_MASTER, build_vfx_master):
            error("{} did not build cleanly".format(VFX_MASTER))
        specs = vfx_mis()
        log("vfx MIs: {}/{} saved".format(build_mis(ctx, specs), len(specs)))
        coverage(ctx, VFX_GROUP)
    if UI_GROUP in groups:
        if not awm.build_master(ctx, LOGO_MASTER, build_logo_master):
            error("{} did not build cleanly".format(LOGO_MASTER))
        specs = logo_mis()
        log("logo MIs: {}/{} saved".format(build_mis(ctx, specs), len(specs)))
        coverage(ctx, UI_GROUP)
    # Errors raised inside the shared helpers also land in apex_setup's own list (so the setup summary sees them).
    return len(ERRORS)


if __name__ == "__main__":
    rc = main()
    if rc:
        unreal.log_error("APEX_VFX: FAILED ({} errors)".format(rc))
    else:
        unreal.log("APEX_VFX: OK")
