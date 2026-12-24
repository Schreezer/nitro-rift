"""NITRO RIFT Solar Canyon sky dome material (assets-src environment/canyon/sky group).

Called by apex_setup.main() with the other material scripts (main() returns the number of errors). Safe to re-run.
Standalone: -run=pythonscript -script=<this file> -AllowCommandletRendering (borrows apex_setup's graph helpers through
apex_world_materials, then re-binds the dome's slot with apex_bind_slots).

The kit's 8K panorama (assets-src environment/canyon/sky) squeezed a flat altocumulus deck into hundreds of equal dashes at the
low angles a driver looks at, so the sky is baked again for those angles (Game/SourceArt/CanyonSky/bake_canyon_sky.py):
  T_Canyon_SkyClear    512 x 256 half float: the clear evening sky, no clouds, no sun.
  T_Canyon_SkyClouds   8192 x 2048 BC7: light, thickness and opacity of the clouds. 27 MB less than the panorama and its mask.

Creates under /Game/NeonApex/Materials/World/:
  M_Apex_CanyonSky   unlit, Is Sky, opaque, one-sided (the dome faces inward), two texture samples. Colours are mixed here, so
                     the light on the clouds is tuned without a new bake; the clouds turn slowly round the zenith (Drift, deg/s).
                     ReflectionCapturePassSwitch leaves the sun's disc out of sky light / reflection captures (the
                     directional light is the sun).
  MI_W_environment_canyon_sky__Canyon_Sky   the dome slot M_Canyon_Sky (binder contract MI_W_<group>__<slot>).

AApexEnvironment shows the dome on the canyon (apex.World.DaySkyDome) yawed so its sun sits on the directional
light, hides the SkyAtmosphere (no second sun disc), cuts the height fog before the dome and captures it once.
"""

import traceback

import unreal

PREFIX = "[apex_sky]"
GROUP = "environment_canyon_sky"
MASTER = "M_Apex_CanyonSky"
CLEAR = "T_Canyon_SkyClear"
CLOUDS = "T_Canyon_SkyClouds"
SKY_TEXTURES = {
    CLEAR: ("CanyonSky", False, "TC_HDR", "TEXTUREGROUP_SKYBOX", True),
    CLOUDS: ("CanyonSky", False, "TC_BC7", "TEXTUREGROUP_SKYBOX", True),
}

AWM = None
CANYON = None     # apex_canyon_materials: texture import and texture-object helpers
ERRORS = []

# Dome UV0: u = azimuth (the sun at SUN_U), v = 0.5 at the horizon, 0 at the zenith. Both textures are baked for the angles
# the player sees (SourceArt/CanyonSky/bake_canyon_sky.py): the sun stands at 12 degrees, the theme's SunElevationDeg.
SKY_COMMON_HLSL = r"""
float el = max((0.5 - UV.y) * 180.0, 0.0);
float row = 1.0 - pow(max(el, 1e-3) / 90.0, 1.0 / 1.35);
float az = (frac(UV.x - 0.394444 + 0.5) - 0.5) * 6.2831853;
float re = el * 0.01745329;
float cg = sin(re) * 0.2079117 + cos(re) * 0.9781476 * cos(az);
float g = acos(clamp(cg, -1.0, 1.0)) * 57.29578;             // degrees from the sun
float3 sky = Clear.Sample(ClearSampler, float2(UV.x, row)).rgb;
// The whole cloud field turns slowly round the zenith; its light was baked for where it starts, right for a few degrees.
float4 cl = Clouds.Sample(CloudsSampler, float2(UV.x + Time * Drift / 360.0, row));
float aw = 0.5 - 0.5 * cos(az);
float3 body = ShadeColor * (1.0 - 0.45 * cl.g) + sky * 0.28;
float3 c = body + SunColor * cl.r * ((0.62 + 0.38 * aw) * (0.62 - 0.25 * cl.g) + 2.6 * exp(-g / 16.0) * (1.0 - 0.75 * cl.g));
c = lerp(c, sky, exp(-el / 5.0) * 0.62);
float a = cl.a * (1.0 - 0.35 * exp(-el / 2.5)) * CloudAmount;
float3 v = lerp(sky, c, a);
float l = dot(v, float3(0.2126, 0.7152, 0.0722));
v = lerp(float3(l, l, l), v, Saturation) * Tint * Strength;
"""
SKY_HLSL = SKY_COMMON_HLSL + r"""
// The disc itself: half a degree across, dimmed by whatever cloud drifts over it.
return v + SunDisc * float3(1.0, 0.60, 0.26) * (1.0 - smoothstep(0.24, 0.32, g)) * (1.0 - 0.92 * a);
"""
# What the sky light sees. The new sky is bluer and brighter overhead than the mauve panorama the theme's exposure and sky-light
# tint were set for, so the capture is brought back to that fill level: neutral, a little cool, never mauve.
CAPTURE_HLSL = SKY_COMMON_HLSL + "return min(v * CaptureTint, CaptureClamp);"


def log(msg):
    unreal.log("{} {}".format(PREFIX, msg))


def warn(msg):
    unreal.log_warning("{} WARNING: {}".format(PREFIX, msg))


def error(msg):
    ERRORS.append(msg)
    unreal.log_error("{} ERROR: {}".format(PREFIX, msg))


def _bind_helpers():
    global AWM, CANYON
    import apex_world_materials as awm
    if getattr(awm, "S", None) is None:
        import apex_setup  # imported as a module: its main() does not run
        awm.S = apex_setup
    AWM = awm
    import apex_canyon_materials as acm
    acm._bind_helpers()
    CANYON = acm
    return AWM


def build_master(ctx, mat, w):
    S = AWM.S
    AWM.configure_world(mat, blend="opaque", shading="unlit", two_sided=False, nanite=False)
    S.set_prop(mat, "is_sky", True, required=False)  # UE-API-CHECK: UMaterial::bIsSky python name
    clear = CANYON.tex_object(w, "ClearTex", (CLEAR,), "/Engine/EngineResources/Black")
    clouds = CANYON.tex_object(w, "CloudTex", (CLOUDS,), "/Engine/EngineResources/Black")
    common = [("UV", w.uv(0)), ("Clear", clear), ("Clouds", clouds), ("Time", w.time()), ("Drift", w.scalar("Drift", 0.02)),
              ("ShadeColor", w.vector("ShadeColor", (1.48, 1.52, 1.95))), ("SunColor", w.vector("SunColor", (10.8, 6.3, 3.1))),
              ("CloudAmount", w.scalar("CloudAmount", 1.0)), ("Saturation", w.scalar("Saturation", 1.0)),
              ("Tint", w.vector("Tint", (1.0, 1.0, 1.0))), ("Strength", w.scalar("Strength", 1.0))]
    visible = w.custom("CanyonSkyVisible", SKY_HLSL, common + [("SunDisc", w.scalar("SunDisc", 6000.0))], 3, col=2)
    capture = w.custom("CanyonSkyCapture", CAPTURE_HLSL,
                       common + [("CaptureTint", w.vector("CaptureTint", (0.72, 0.55, 0.51))),
                                 ("CaptureClamp", w.scalar("CaptureClamp", 400.0))], 3, col=2)
    cls = getattr(unreal, "MaterialExpressionReflectionCapturePassSwitch", None)
    if cls is None:
        warn("ReflectionCapturePassSwitch missing; captures see the visible sky (sun disc softened by SunDiscScale)")
        w.out(visible, "MP_EMISSIVE_COLOR")
        return
    x, y = w.pos(1)
    switch = w.g.expr(cls, x, y)
    w.link_any(visible, switch, ("Default",))
    w.link_any(capture, switch, ("Reflection",))
    w.out(switch, "MP_EMISSIVE_COLOR")


def sky_mis():
    return [
        AWM.mi(AWM.slot_mi_name("M_Canyon_Sky", GROUP), MASTER,
               {"Strength": 1.0, "Saturation": 1.0, "SunDisc": 6000.0, "CloudAmount": 1.0, "Drift": 0.02, "CaptureClamp": 400.0},
               {"Tint": (1.0, 1.0, 1.0), "CaptureTint": (0.72, 0.55, 0.51)}, {"ClearTex": CLEAR, "CloudTex": CLOUDS}),
    ]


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
    log("canyon sky material starting")
    del CANYON.ERRORS[:]
    CANYON.import_own_textures(ctx, SKY_TEXTURES)
    ERRORS.extend(CANYON.ERRORS)
    if not awm.build_master(ctx, MASTER, build_master):
        error("{} did not build cleanly".format(MASTER))
    for spec in sky_mis():
        try:
            res = awm.build_mi(ctx, spec)
        except Exception as exc:  # noqa: BLE001
            error("{}: {}\n{}".format(spec["name"], exc, traceback.format_exc()))
            continue
        if res:
            log("  saved {}".format(spec["name"]))
        elif res is not None:
            error("{} failed".format(spec["name"]))
    unbound = []
    for grp, asset, slots in ctx.imported.mesh_slots():
        if grp != GROUP:
            continue
        for slot in slots:
            if not (awm.mi_exists(ctx, awm.slot_mi_name(slot, GROUP)) or awm.mi_exists(ctx, awm.slot_mi_name(slot))):
                unbound.append("{}:{}".format(asset, slot))
    log("coverage {}: {} unbound{}".format(GROUP, len(unbound), (" (" + ", ".join(unbound) + ")") if unbound else ""))
    return len(ERRORS)


if __name__ == "__main__":
    rc = main()
    if rc == 0:
        try:
            import apex_bind_slots
            apex_bind_slots.run()
        except Exception as exc:  # noqa: BLE001
            rc += 1
            unreal.log_error("{} bind slots: {}".format(PREFIX, exc))
    if rc:
        unreal.log_error("APEX_SKY: FAILED ({} errors)".format(rc))
    else:
        unreal.log("APEX_SKY: OK")
