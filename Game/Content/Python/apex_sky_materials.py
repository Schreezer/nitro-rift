"""NITRO RIFT Solar Canyon sky dome material (assets-src environment/canyon/sky group).

Called by apex_setup.main() with the other material scripts (main() returns the number of errors). Safe to re-run.
Standalone: -run=pythonscript -script=<this file> -AllowCommandletRendering (borrows apex_setup's graph helpers through
apex_world_materials, then re-binds the dome's slot with apex_bind_slots).

Recipe (assets-src/environment/canyon/sky/MANIFEST.part.md and sky.json):
  * T_Canyon_Sky_HDR: sRGB off, HDR compressed (BC6H), Skybox texture group, U wrap / V clamp, mips on.
  * T_Canyon_Sky_SunMask: linear grayscale (disc = 1, 1.5 deg glow peaking at 0.85), 4096 wide is plenty.
    The importer gives both its defaults (TC_HDR / sRGB colour); this script re-applies the manifest settings.

Creates under /Game/NeonApex/Materials/World/:
  M_Apex_CanyonSky   unlit, Is Sky, opaque, one-sided (the dome faces inward). UV0 = the equirect convention, with the
                     elevation stretched near the horizon so the painted sun stands 12 deg up (STRETCH_HLSL).
                       c       = SkyTex(UV0).rgb                              (HDR radiance, sun disc peaks ~5e4)
                       disc    = saturate((SunMask(UV0).r - 0.9) * 10)        (1 on the disc, 0 on the glow)
                       visible = c * lerp(1, SunDiscScale, disc), saturation, * Tint * Strength
                       capture = c * (1 - disc), same grade, clamped to CaptureClamp
                     ReflectionCapturePassSwitch picks "capture" for sky light / reflection captures, so the
                     captured sky light gets no second, sharp sun (the directional light is the sun).
  MI_W_environment_canyon_sky__Canyon_Sky   the dome slot M_Canyon_Sky (binder contract MI_W_<group>__<slot>).
                     Strength 8: the panorama's own sun / sky ratio (x12 at this exposure) lit the ground 5:1 from the sky, so
                     nothing cast a visible shadow. Darker sky, stronger sun. Tint takes some magenta out of the clouds.

AApexEnvironment shows the dome on the canyon (apex.World.DaySkyDome) yawed so its sun sits on the directional
light, hides the SkyAtmosphere (no second sun disc), cuts the height fog before the dome and captures it once.
"""

import traceback

import unreal

PREFIX = "[apex_sky]"
GROUP = "environment_canyon_sky"
MASTER = "M_Apex_CanyonSky"
HDR = "T_Canyon_Sky_HDR"
SUNMASK = "T_Canyon_Sky_SunMask"

AWM = None
ERRORS = []

SKY_HLSL = r"""
float3 c = max(T.rgb, 0.0);
float disc = saturate((M.r - 0.9) * 10.0);
float3 v = c * lerp(1.0, SunDiscScale, disc);
float l = dot(v, float3(0.2126, 0.7152, 0.0722));
v = lerp(float3(l, l, l), v, Saturation);
// The panorama is mauve from edge to edge. A real sunset is only warm round the sun: the higher sky and the far side go
// cool blue, which is also what fills the canyon's shade. Bright warm cloud rims keep their colour.
float e = saturate(((0.5 - UV.y) * 180.0 - 4.0) / 34.0);
float warm = saturate((v.r - v.b) / max(v.r, 1e-3) * 1.4);
float away = abs(frac(UV.x - 0.3944 + 0.5) - 0.5) * 2.0;      // 0 at the sun's azimuth (sky.json), 1 opposite it
v *= lerp(float3(1.0, 1.0, 1.0), ZenithTint, saturate(0.8 * e * (2.0 - e) + 0.55 * smoothstep(0.2, 0.85, away)) * (1.0 - 0.75 * warm));
return v * Tint * Strength;
"""
# The panorama's sun is painted 5 deg up; a key light that low leaves the road and every flat face in shadow. The lookup
# compresses elevation near the horizon (HorizonStretch at 0 deg, back to 1:1 at 40 deg), which lifts the painted sun to 12
# deg (the theme's SunElevationDeg) and widens the golden horizon band with it. Monotonic, so nothing folds.
STRETCH_HLSL = r"""
float e = (0.5 - UV.y) * 180.0;
float k = saturate(HorizonStretch);
float s = saturate(e / 40.0);
s = s * s * (3.0 - 2.0 * s);
return float2(UV.x, 0.5 - e * lerp(k, 1.0, s) / 180.0);
"""
CAPTURE_HLSL = r"""
float3 c = max(T.rgb, 0.0);
float disc = saturate((M.r - 0.9) * 10.0);
float3 v = c * (1.0 - disc);
float l = dot(v, float3(0.2126, 0.7152, 0.0722));
v = lerp(float3(l, l, l), v, Saturation);
// The panorama is mauve from edge to edge. A real sunset is only warm round the sun: the higher sky and the far side go
// cool blue, which is also what fills the canyon's shade. Bright warm cloud rims keep their colour.
float e = saturate(((0.5 - UV.y) * 180.0 - 4.0) / 34.0);
float warm = saturate((v.r - v.b) / max(v.r, 1e-3) * 1.4);
float away = abs(frac(UV.x - 0.3944 + 0.5) - 0.5) * 2.0;      // 0 at the sun's azimuth (sky.json), 1 opposite it
v *= lerp(float3(1.0, 1.0, 1.0), ZenithTint, saturate(0.8 * e * (2.0 - e) + 0.55 * smoothstep(0.2, 0.85, away)) * (1.0 - 0.75 * warm));
return min(v * Tint * Strength * CaptureScale, CaptureClamp);
"""


def log(msg):
    unreal.log("{} {}".format(PREFIX, msg))


def warn(msg):
    unreal.log_warning("{} WARNING: {}".format(PREFIX, msg))


def error(msg):
    ERRORS.append(msg)
    unreal.log_error("{} ERROR: {}".format(PREFIX, msg))


def _bind_helpers():
    global AWM
    import apex_world_materials as awm
    if getattr(awm, "S", None) is None:
        import apex_setup  # imported as a module: its main() does not run
        awm.S = apex_setup
    AWM = awm
    return AWM


def _enum(enum_cls, *names):
    for n in names:
        if hasattr(enum_cls, n):
            return getattr(enum_cls, n)
    return None


def _set(tex, prop, value):
    if value is None:
        return False
    try:
        if tex.get_editor_property(prop) == value:
            return False
    except Exception:  # noqa: BLE001
        pass
    try:
        tex.set_editor_property(prop, value)
        return True
    except Exception as exc:  # noqa: BLE001
        warn("{}.{}: {}".format(tex.get_name(), prop, exc))
        return False


def fix_textures(ctx):
    """Manifest texture settings (the importer applies only its generic defaults to these files)."""
    tc = unreal.TextureCompressionSettings
    ta = unreal.TextureAddress
    groups = unreal.TextureGroup
    specs = (
        (HDR, {"compression_settings": _enum(tc, "TC_HDR_COMPRESSED"), "srgb": False,
               "lod_group": _enum(groups, "TEXTUREGROUP_SKYBOX"), "address_x": _enum(ta, "TA_WRAP"),
               "address_y": _enum(ta, "TA_CLAMP"), "max_texture_size": 8192}),
        (SUNMASK, {"compression_settings": _enum(tc, "TC_GRAYSCALE"), "srgb": False,
                   "lod_group": _enum(groups, "TEXTUREGROUP_SKYBOX"), "address_x": _enum(ta, "TA_WRAP"),
                   "address_y": _enum(ta, "TA_CLAMP"), "max_texture_size": 4096}),
    )
    for name, props in specs:
        tex = ctx.imported.texture(name)
        if tex is None:
            error("{} not imported (run the importer with APEX_IMPORT_ONLY=environment/canyon/sky)".format(name))
            continue
        changed = [p for p, v in props.items() if _set(tex, p, v)]
        if changed:
            path = tex.get_path_name().split(".")[0]
            if not unreal.EditorAssetLibrary.save_asset(path, only_if_is_dirty=False):
                error("save failed for {}".format(path))
            log("  {}: set {}".format(name, ", ".join(changed)))
        else:
            log("  {}: settings already match the manifest".format(name))


def build_master(ctx, mat, w):
    S = AWM.S
    AWM.configure_world(mat, blend="opaque", shading="unlit", two_sided=False, nanite=False)
    S.set_prop(mat, "is_sky", True, required=False)  # UE-API-CHECK: UMaterial::bIsSky python name
    uv = w.custom("CanyonSkyStretch", STRETCH_HLSL, [("UV", w.uv(0)), ("HorizonStretch", w.scalar("HorizonStretch", 0.256))],
                  2, col=5)
    sky = w.tex("SkyTex", (HDR,), uv, (0.3, 0.15, 0.2, 1.0))
    mask = w.tex("SunMaskTex", (SUNMASK,), uv, (0.0, 0.0, 0.0, 1.0))
    strength = w.scalar("Strength", 8.0)
    tint = w.vector("Tint", (1.0, 1.0, 1.0))
    sat = w.scalar("Saturation", 1.0)
    common = [("T", sky), ("M", mask), ("Strength", strength), ("Tint", tint), ("Saturation", sat),
              ("UV", w.uv(0)), ("ZenithTint", w.vector("ZenithTint", (1.0, 1.0, 1.0)))]
    visible = w.custom("CanyonSkyVisible", SKY_HLSL, common + [("SunDiscScale", w.scalar("SunDiscScale", 0.02))],
                       3, col=2)
    capture = w.custom("CanyonSkyCapture", CAPTURE_HLSL,
                       common + [("CaptureScale", w.scalar("CaptureScale", 1.0)),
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
               {"Strength": 8.0, "HorizonStretch": 0.256, "Saturation": 0.95, "SunDiscScale": 0.02, "CaptureScale": 1.0, "CaptureClamp": 400.0},
               {"Tint": (0.97, 1.08, 1.0), "ZenithTint": (0.60, 0.95, 1.30)}, {"SkyTex": HDR, "SunMaskTex": SUNMASK}),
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
    try:
        fix_textures(ctx)
    except Exception as exc:  # noqa: BLE001
        error("texture settings: {}\n{}".format(exc, traceback.format_exc()))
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
