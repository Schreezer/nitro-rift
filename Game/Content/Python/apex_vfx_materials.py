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
  M_Apex_NitroJet     unlit additive nitro exhaust: one card per tip (U = 0 pipe -> 1 tip, V across) with a sheath, a hot
                      core, shock diamonds and a torn tip, or (Flare 1) the round glow on the pipe mouth. Driven by
                      UApexVehicleFXComponent::UpdateJets (tier colours, Diamonds, Ignite).
  M_Apex_SmokeCard    unlit translucent tyre smoke / dust card, lit from the light sides baked into T_FX_SmokePuff
                      (scripts/bake_smoke_puffs.py). Instance data: 0-2 tint, 3 opacity, 4 puff number + life, 5 roll.
  M_Apex_CarGround    deferred decal (DBuffer + emissive) under every car: soft body shadow, tyre contact patches, the
                      underglow as a rim around the dark core, the tail lamps' streak. Driven by ApexCarGround.cpp.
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

import os
import traceback

import unreal

PREFIX = "[apex_vfx]"
VFX_GROUP = "vfx"
UI_GROUP = "ui"
VFX_MASTER = "M_Apex_VFXMeshAdd"
LOGO_MASTER = "M_Apex_LogoSurface"
JET_MASTER = "M_Apex_NitroJet"
GROUND_MASTER = "M_Apex_CarGround"
SMOKE_MASTER = "M_Apex_SmokeCard"
SMOKE_TEXTURE = "T_FX_SmokePuff"
FX_DIR = "/Game/NeonApex/Materials/FX"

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
// Negative = keep only the rim: a thin travelling lip with nothing inside it, so a ring never veils the car or the road.
else if (RadialFade < 0.0)
{
    r = pow(smoothstep(0.60, 0.97, UV0.y), -RadialFade);
}
return c * Heat * Strength * Fade * f * r;
"""

JET_UV_HLSL = r"""
// Flow coordinates: the packed noise (R clouds, G streaks along V, B filaments) runs down the jet, faster near the pipe.
float x = saturate(UV.x);
float y = UV.y * 2.0 - 1.0;
return float2(y * Across + Seed * 7.31 + Shift, x * Along - frac(T * Speed));
"""

JET_HLSL = r"""
float t = frac(T * 0.02) * 50.0;
float ign = saturate(Ignite);
if (Flare > 0.5)
{
    // Pipe mouth: a small white-hot disc in a ragged coloured halo, never a clean ball.
    float2 q = UV * 2.0 - 1.0;
    float r = length(q);
    float rag = 0.75 + 0.5 * lerp(NA.r, NB.b, 0.35);
    float disc = exp(-r * r * 34.0);
    float halo = exp(-r * r * 8.5 / rag) * smoothstep(1.0, 0.65, r);
    return (CoreColor * (disc * 1.25) + EdgeColor * (halo * 0.30 * rag)) * (Intensity * ign);
}
float x = saturate(UV.x);
float y = UV.y * 2.0 - 1.0;
// The flow whips sideways more and more towards the tip.
y += (NA.r - 0.5) * 0.55 * x * x + 0.05 * sin(t * 37.0 + Seed * 40.0 - x * 9.0) * x;
float turb = NA.r * 0.45 + NB.g * 0.55;
float prof = lerp(0.20, 0.46, smoothstep(0.0, 0.30, x)) * lerp(1.0, 0.34, smoothstep(0.35, 1.0, x));
float r = abs(y) / max(prof, 0.02);
float side = smoothstep(1.0, 0.80, abs(UV.y * 2.0 - 1.0));
// Body of the flame, eaten away by the streaks: solid at the pipe, torn tongues at the tip.
float d = saturate(1.0 - r * r * 0.75);
float bite = lerp(0.06, 0.94, pow(x, 0.80));
float flame = smoothstep(bite - 0.10, bite + 0.30, d * (0.55 + 0.9 * turb)) * side;
float shell = exp(-pow((r - 0.85) * 2.4, 2.0));            // brighter shear layer: a hollow jet, not a stick
float licks = pow(saturate(NB.b), 1.4) * flame;             // bright filaments racing through it
float core = exp(-r * r * lerp(13.0, 5.0, x)) * pow(saturate(1.0 - x * 2.1), 1.2) * (0.75 + 0.5 * NB.g);
float n = max(Diamonds, 1.0);
float ph = x * (n + 1.2) + 0.05 * sin(t * 61.0 + Seed * 19.0);
float k = floor(ph);
float rh = abs(frac(ph) - 0.5) * 2.1 + r * (1.0 + k * 0.28) * 1.35;
float dia = pow(saturate(1.0 - rh), 1.4) * exp(-k * 0.42) * step(k, n - 0.5);
float along = smoothstep(0.0, 0.02, x) * pow(saturate(1.0 - x), 0.9);
float3 body = lerp(lerp(EdgeColor, EdgeColor * EdgeColor, 0.6), TipColor, smoothstep(0.20, 0.85, x + (turb - 0.5) * 0.5));
float3 c = body * (flame * (0.30 + 0.45 * shell + 0.9 * turb * turb) * along * BodyGain);
c += lerp(body, CoreColor, 0.45) * (licks * along * 0.55 * (1.0 - 0.5 * x));
c += CoreColor * (core * along * 0.95 + dia * DiamondStrength * along);
// Seen end-on the card is a sliver: fade it and let the flare carry the flame.
float facing = abs(dot(normalize(N), normalize(V)));
return c * (Intensity * ign * smoothstep(0.02, 0.22, facing));
"""

SMOKE_UV_HLSL = r"""
// Atlas cell for this puff: rows = which puff, columns = age. Data = puff number + life (0..1).
float row = floor(Data + 0.0001);
float age = saturate(frac(Data + 0.0001)) * 3.0;
float col = min(floor(age) + Next, 3.0);
return (UV + float2(col, fmod(row, 4.0))) * 0.25;
"""

SMOKE_HLSL = r"""
// Returns the lit colour (rgb) and coverage. The card is lit from the three baked sides: turn the light into card space.
float age = saturate(frac(Data + 0.0001)) * 3.0;
float4 s = lerp(A, B, frac(age));
float sr = sin(Roll), cr = cos(Roll);
#define APEX_LIT(l) (s.r * saturate(l.x) + s.b * saturate(-l.x) + s.g * saturate(l.y) + (1.0 - s.g) * 0.45 * saturate(-l.y))
float2 key = float2(cr * KeyView.x - sr * KeyView.y, sr * KeyView.x + cr * KeyView.y);
float2 up = float2(-sr, cr);
float thin = 1.0 - s.a;
float front = saturate(KeyView.z) * (0.55 + 0.45 * s.g);
float back = saturate(-KeyView.z) * (0.18 + 1.1 * thin * thin);     // against the light the torn edges glow, the core stays dull
float3 lit = KeyColor * (APEX_LIT(key) + front + back);
lit += AmbientColor * (0.45 + 0.75 * APEX_LIT(up));
#undef APEX_LIT
return float4(lit * float3(I0, I1, I2), s.a);
"""

SMOKE_ALPHA_HLSL = r"""
// Nothing hangs in front of the lens: a puff that comes near fades out instead of showing its outline.
float a = saturate(M.a * 1.15) * saturate(I3) * Opacity;
return saturate(a * DF * smoothstep(NearFade * 0.35, NearFade, Depth));
"""

GROUND_HLSL = r"""
// Returns (shadow 0..1, underglow rim, tail wash, tail streak). p = cm in car space: x forward, y right.
float2 p = float2((UV.x * 2.0 - 1.0) * BoxX + OffsetX, (UV.y * 2.0 - 1.0) * BoxY);
float up = saturate(Height / 320.0);              // 0 on the road .. 1 about 3 m up
float2 hs = float2(HalfL, HalfW);
float rad = 42.0;
float2 q = abs(p) - (hs - rad);
float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rad;       // signed distance to the body outline
// Ambient shadow: near black a hand's width inside the outline, a soft penumbra outside it. It widens and thins in the air.
// Seen from the chase camera only the part behind the bumper shows, so it has to stay dark a hand's width past the outline.
float soft = lerp(40.0, 190.0, up);
float body = 1.0 - smoothstep(-soft * lerp(0.8, 1.05, up), soft * lerp(1.35, 1.15, up), d);
body = pow(body, lerp(0.85, 1.3, up)) * lerp(BodyShadow, 0.38, saturate(up * 1.6)) * saturate(1.0 - Height / 850.0);
// Tyre contact patches: small, darker, tight to the tread.
bool front = p.x > 0.5 * (FrontX + RearX);
float2 w = float2(p.x - (front ? FrontX : RearX), abs(p.y) - (front ? FrontY : RearY));
float touch = front ? (p.y < 0.0 ? Contact.x : Contact.y) : (p.y < 0.0 ? Contact.z : ContactRR);
float2 wq = max(abs(w) - float2(12.0, max(TyreHalfW - 3.0, 2.0)), 0.0);
float2 ws = float2(1.0 / 15.0, 1.0 / 8.0);
float tyre = exp(-dot(wq * ws, wq * ws)) * touch * TyreShadow;
float shadow = 1.0 - (1.0 - body) * (1.0 - tyre);
// Underglow: a rim hugging the outline, dark inside. Stronger along the sills than under the bumpers.
float sill = lerp(0.45, 1.0, smoothstep(0.35, 0.95, abs(p.y) / max(HalfW, 1.0)));
// It starts outside the shadow: glow touching the bodywork reads as a hovercraft.
// Along the sills only: a bright arc behind the bumper outlined the shadow like a pad under a hovering car.
float flank = smoothstep(HalfL + 10.0, HalfL - 70.0, abs(p.x));
float rim = smoothstep(2.0, 28.0, d) * exp(-max(d - 14.0, 0.0) / GlowFalloff) * sill * lerp(0.10, 1.0, flank);
// Fade everything out before the decal box ends.
float2 e = abs(UV * 2.0 - 1.0);
float edge = smoothstep(1.0, 0.86, e.x) * smoothstep(1.0, 0.86, e.y);
// Tail lamps on the road: a broad wash and two soft streaks running back from the lamps, never a disc.
float back = -(p.x + HalfL);
float on = smoothstep(-8.0, 30.0, back);
float wash = on * exp(-max(back, 0.0) / 85.0) * exp(-pow(abs(p.y) / (HalfW * 0.85 + back * 0.10), 4.0));
float lamp = (abs(p.y) - HalfW * 0.60) / (13.0 + max(back, 0.0) * 0.05);
float streak = on * exp(-max(back, 0.0) / 95.0) * exp(-lamp * lamp);
return float4(saturate(shadow), rim, wash, streak) * float4(edge, edge, edge, edge);
"""

GROUND_GLOW_HLSL = r"""
// Asphalt grain so the light sits in the road instead of floating on it.
float2 gp = WP.xy * 0.45;
float2 gi = floor(gp), gf = frac(gp);
gf = gf * gf * (3.0 - 2.0 * gf);
#define APEX_GH(o) frac(sin(dot(fmod(gi + (o), 289.0), float2(12.9898, 78.233))) * 43758.5453)
float grain = lerp(lerp(APEX_GH(float2(0, 0)), APEX_GH(float2(1, 0)), gf.x), lerp(APEX_GH(float2(0, 1)), APEX_GH(float2(1, 1)), gf.x), gf.y);
#undef APEX_GH
float k = 0.72 + 0.56 * grain;
float3 e = GlowColor * (M.y * GlowStrength * RimGain * k);
// The lamps' streak is broken up by the road: long torn dashes, not two painted bars.
float2 tp = WP.xy * float2(0.021, 0.027);
float torn = 0.45 + 0.55 * sin(tp.x * 1.7 + sin(tp.y * 2.3) * 1.6) * sin(tp.y * 1.9 - tp.x * 0.8);
e += TailColor * (TailStrength * k * (M.z * WashGain + M.w * StreakGain * saturate(0.35 + torn) * lerp(0.35, 1.0, saturate(Wet * 1.4))));
return e / max(Op, 0.05);     // the emissive decal pass multiplies by opacity again
"""

GROUND_OPACITY_HLSL = r"""
float lit = max(M.y * saturate(GlowStrength * 4.0), max(M.z, M.w) * saturate(TailStrength * 4.0));
return max(M.x, 0.06 * smoothstep(0.0, 0.06, lit));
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
                     ("Strength", w.scalar("Strength", 8.0)), ("Fade", w.scalar("Fade", 1.0))], 3, col=2)
    fade = w.g.expr(unreal.MaterialExpressionDepthFade, *w.pos(3))
    S.set_prop(fade, "opacity_default", 1.0, required=False)
    S.set_prop(fade, "fade_distance_default", 40.0, required=False)   # a ring standing on the road melts into it
    w.out(w.custom("VFXSoft", "return C * F;", [("C", emis), ("F", fade)], 3, col=1), "MP_EMISSIVE_COLOR")


def build_jet_master(ctx, mat, w):
    S = AWM.S
    AWM.configure_world(mat, blend="additive", shading="unlit", two_sided=True, nanite=False)
    S.set_prop(mat, "disable_depth_test", False, required=False)
    cam = w.g.expr(unreal.MaterialExpressionCameraVectorWS, *w.pos(7))
    seed = w.scalar("Seed", 0.0)

    def flow(name, across, along, speed, shift):
        uv = w.custom("Jet{}UV".format(name), JET_UV_HLSL,
                      [("UV", w.uv(0)), ("T", w.time()), ("Seed", seed), ("Across", w.const(across)),
                       ("Along", w.const(along)), ("Speed", w.const(speed)), ("Shift", w.const(shift))], 2, col=5)
        return w.tex("Noise{}".format(name), ("T_VFX_Noise_Packed_M",), uv, (0.5, 0.5, 0.2, 1.0))
    na = flow("A", 0.10, 0.30, 1.7, 0.0)
    nb = flow("B", 0.21, 0.62, 3.3, 0.37)
    jet = w.custom("NitroJet", JET_HLSL,
                   [("UV", w.uv(0)), ("T", w.time()), ("N", w.vnormal()), ("V", cam), ("NA", na), ("NB", nb),
                    ("CoreColor", w.vector("CoreColor", (0.8, 0.92, 1.0))),
                    ("EdgeColor", w.vector("EdgeColor", (0.05, 0.4, 1.0))),
                    ("TipColor", w.vector("TipColor", (0.16, 0.10, 1.0))),
                    ("Intensity", w.scalar("Intensity", 6.5)), ("Diamonds", w.scalar("Diamonds", 4.0)),
                    ("DiamondStrength", w.scalar("DiamondStrength", 0.7)), ("Seed", seed),
                    ("BodyGain", w.scalar("BodyGain", 1.0)),
                    ("Ignite", w.scalar("Ignite", 1.0)), ("Flare", w.scalar("Flare", 0.0))], 3, col=2)
    fade = w.g.expr(unreal.MaterialExpressionDepthFade, *w.pos(3))
    S.set_prop(fade, "opacity_default", 1.0, required=False)
    S.set_prop(fade, "fade_distance_default", 12.0, required=False)   # soft where the jet meets the road or the bumper
    w.out(w.custom("JetFade", "return C * F;", [("C", jet), ("F", fade)], 3, col=1), "MP_EMISSIVE_COLOR")


def import_smoke_atlas():
    """T_FX_SmokePuff from Game/SourceArt/Smoke (scripts/bake_smoke_puffs.py); re-imported when the PNG is newer."""
    src = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()), "SourceArt", "Smoke",
                       SMOKE_TEXTURE + ".png")
    path = "{}/{}".format(FX_DIR, SMOKE_TEXTURE)
    disk = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir()),
                        path[len("/Game/"):] + ".uasset")
    if os.path.isfile(disk) and (not os.path.isfile(src) or os.path.getmtime(disk) >= os.path.getmtime(src)):
        return unreal.EditorAssetLibrary.load_asset(path)
    task = unreal.AssetImportTask()
    for key, value in (("filename", src), ("destination_path", FX_DIR), ("destination_name", SMOKE_TEXTURE),
                       ("automated", True), ("replace_existing", True), ("save", True)):
        task.set_editor_property(key, value)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    tex = unreal.EditorAssetLibrary.load_asset(path)
    if tex is None:
        error("smoke atlas import failed: {}".format(src))
        return None
    S = AWM.S
    S.set_prop(tex, "compression_settings", S.enum_value(unreal.TextureCompressionSettings, "TC_BC7"))
    S.set_prop(tex, "srgb", False)
    S.set_prop(tex, "never_stream", True, required=False)     # it appears within a frame, a low mip would show as a blob
    unreal.EditorAssetLibrary.save_loaded_asset(tex, only_if_is_dirty=False)
    return tex


def build_smoke_card_master(ctx, mat, w):
    S = AWM.S
    AWM.configure_world(mat, blend="translucent", shading="unlit", two_sided=True, nanite=False)
    atlas = import_smoke_atlas()
    if atlas is None:
        raise RuntimeError("no smoke atlas")
    data, roll = w.cd(4, 0.35), w.cd(5, 0.0)

    def cell(step):
        uv = w.custom("SmokeCell{}".format(step), SMOKE_UV_HLSL,
                      [("UV", w.uv(0)), ("Data", data), ("Next", w.const(float(step)))], 2, col=5)
        node = w.g.expr(unreal.MaterialExpressionTextureSampleParameter2D, *w.pos(4))
        node.set_editor_property("parameter_name", "PuffAtlas")
        node.set_editor_property("texture", atlas)
        S.set_prop(node, "sampler_type", S.enum_value(unreal.MaterialSamplerType, "SAMPLERTYPE_LINEAR_COLOR"))
        w.link_any(uv, node, ("UVs", "Coordinates"))
        return node, "RGBA"
    m = w.custom("SmokeLit", SMOKE_HLSL,
                 [("A", cell(0)), ("B", cell(1)), ("Data", data), ("Roll", roll),
                  ("KeyView", w.vector("KeyView", (0.0, 1.0, 0.0))),            # light in view axes: right, up, towards the lens
                  ("KeyColor", w.vector("KeyColor", (0.5, 0.5, 0.5))),
                  ("AmbientColor", w.vector("AmbientColor", (0.2, 0.2, 0.22))),
                  ("I0", w.cd(0, 1.0)), ("I1", w.cd(1, 1.0)), ("I2", w.cd(2, 1.0))], 4, col=2)
    w.out(w.custom("SmokeRGB", "return M.rgb;", [("M", m)], 3, col=1), "MP_EMISSIVE_COLOR")
    fade = w.g.expr(unreal.MaterialExpressionDepthFade, *w.pos(3))
    S.set_prop(fade, "opacity_default", 1.0, required=False)
    S.set_prop(fade, "fade_distance_default", 45.0, required=False)
    depth = w.g.expr(unreal.MaterialExpressionPixelDepth, *w.pos(3))
    w.out(w.custom("SmokeAlpha", SMOKE_ALPHA_HLSL,
                   [("M", m), ("I3", w.cd(3, 1.0)), ("Opacity", w.scalar("Opacity", 1.0)), ("DF", fade), ("Depth", depth),
                    ("NearFade", w.scalar("NearFade", 420.0))], 1, col=1), "MP_OPACITY")


def build_ground_master(ctx, mat, w):
    S = AWM.S
    S.configure(mat, blend="translucent", shading="lit")
    S.set_prop(mat, "material_domain", S.enum_value(unreal.MaterialDomain, "MD_DEFERRED_DECAL"))
    glow_s = w.scalar("GlowStrength", 0.0)
    tail_s = w.scalar("TailStrength", 0.0)
    m = w.custom("CarGround", GROUND_HLSL,
                 [("UV", w.uv(0)), ("BoxX", w.scalar("BoxX", 495.0)), ("BoxY", w.scalar("BoxY", 225.0)),
                  ("OffsetX", w.scalar("OffsetX", -160.0)), ("HalfL", w.scalar("HalfL", 225.0)),
                  ("HalfW", w.scalar("HalfW", 95.0)), ("FrontX", w.scalar("FrontX", 135.0)),
                  ("RearX", w.scalar("RearX", -135.0)), ("FrontY", w.scalar("FrontY", 82.0)),
                  ("RearY", w.scalar("RearY", 82.0)), ("TyreHalfW", w.scalar("TyreHalfW", 13.0)),
                  ("Height", w.scalar("Height", 0.0)), ("Contact", w.vector("TyreContact", (1.0, 1.0, 1.0))),
                  ("ContactRR", w.scalar("TyreContactRR", 1.0)), ("BodyShadow", w.scalar("BodyShadow", 0.93)),
                  ("TyreShadow", w.scalar("TyreShadow", 0.97)), ("GlowFalloff", w.scalar("GlowFalloff", 22.0))],
                 4, col=3)
    op = w.custom("GroundOpacity", GROUND_OPACITY_HLSL,
                  [("M", m), ("GlowStrength", glow_s), ("TailStrength", tail_s)], 1, col=2)
    emis = w.custom("GroundGlow", GROUND_GLOW_HLSL,
                    [("M", m), ("Op", op), ("WP", w.wp()), ("Wet", w.mpc("Wetness")),
                     ("GlowColor", w.vector("GlowColor", (0.0, 0.9, 1.0))), ("GlowStrength", glow_s),
                     ("RimGain", w.scalar("RimGain", 0.6)), ("TailColor", w.vector("TailColor", (1.0, 0.03, 0.02))),
                     ("TailStrength", tail_s), ("WashGain", w.scalar("WashGain", 0.07)),
                     ("StreakGain", w.scalar("StreakGain", 0.34))], 3, col=1)
    base = w.custom("GroundBase", "return float3(0.003, 0.003, 0.004) + 0.0 * M.x;", [("M", m)], 3, col=1)
    w.out(base, "MP_BASE_COLOR")
    w.out(w.scalar("ShadowRoughness", 1.0), "MP_ROUGHNESS")   # no mirror under the car: the road's wet film ends at the shadow
    w.out(w.scalar("ShadowSpecular", 0.0), "MP_SPECULAR")
    w.out(w.scalar("ShadowMetallic", 0.0), "MP_METALLIC")
    w.out(emis, "MP_EMISSIVE_COLOR")
    w.out(op, "MP_OPACITY")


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
            "UseVertexAlpha": 0.0, "Strength": 6.0, "HotCore": 0.7, "RadialFade": -1.6},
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
    try:
        ctx.mpc = unreal.EditorAssetLibrary.load_asset("{}/{}".format(awm.WORLD_DIR, awm.MPC_NAME))
    except Exception:  # noqa: BLE001
        ctx.mpc = None
    # Car FX masters need no imported group.
    for name, builder in ((JET_MASTER, build_jet_master), (GROUND_MASTER, build_ground_master),
                          (SMOKE_MASTER, build_smoke_card_master)):
        if not awm.build_master(ctx, name, builder):
            error("{} did not build cleanly".format(name))
    groups = [g for g in (VFX_GROUP, UI_GROUP) if ctx.imported.has_group(g)]
    if not groups:
        log("vfx / ui not imported; nothing else to do")
        return len(ERRORS)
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
