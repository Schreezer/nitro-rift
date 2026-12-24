"""NITRO RIFT city kit materials: environment/{facades, signage, rooftops, street, setpieces}.

Called by apex_setup.main() after apex_world_materials (main() returns the number of errors). Safe to re-run.
Standalone: -run=pythonscript -script=<this file> -AllowCommandletRendering (masters must compile; borrows apex_setup's
graph helpers through apex_world_materials). Standalone does not re-run the slot binder (MI names do not change).

Every material slot of every mesh in those groups gets MI_W_<group>__<slot> (the name UApexAssetRegistry and
apex_bind_slots.py look up first), built from five small masters plus three apex_world_materials masters:

  M_Apex_KitSurface        opaque lit trim-sheet surface (Nanite + ISM). BC/N/ORM always sampled with 0..1 "amount"
                           scalars (no static switches, so one permutation), emissive texture behind one static switch.
                           MPC Wetness darkens/glosses up-facing faces, procedural rain streaks run down walls
                           (MPC RainAmount speeds them up), world-aligned macro variation breaks repeats on big walls,
                           ground grime from the instance-local height. Optional normal panning (set piece water).
  M_Apex_KitSurfaceMasked  masked, two-sided, Two Sided Foliage shading (Nanite + ISM): foliage cards (subsurface tint),
                           cloth banners, set piece decals, hologram rings (mask from the emissive texture). No WPO.
  M_Apex_KitNeon           unlit neon tube (Nanite + ISM): colour x strength with a white-hot core at facing angles,
                           10-colour palette from the signage manifest (custom data 4 = palette index 1..10, otherwise a
                           per-instance random pick so a street of signs is not one colour), marquee chase along UV.u,
                           per-instance flicker, MPC NeonPulse response. Custom data 0..2 != 1 replaces the colour.
  M_Apex_KitScreen         unlit LED screen: flipbook pools (4 x 16:9, 2 x 1:2, 1 ticker) chosen per screen. The content
                           class comes from the display's own aspect (UV vs world-position derivatives: tickers > 6:1,
                           portrait < 1:1), the clip from custom data 4 (1-based) or a per-instance hash. RGB LED mask
                           up close, faded out with distance (it moires at range), scanlines.
  M_Apex_KitScreenAdd      same graph, additive one-sided: holo cards / holo billboard panels and the holo cone.

  Reused from apex_world_materials: M_Apex_Neon (textured emissive: roof lamps, aviation blink, lanterns, set piece
  neon/lamps, holo emitters), M_Apex_FacadeInterior (parallax rooms), M_Apex_FacadeNeon (word-offset neon atlas),
  M_Apex_Holo (fountain water jets, not on Nanite meshes).

Nanite note: Nanite only draws opaque and masked sections; a translucent or additive MI on a Nanite mesh renders with
the default material. Every slot that appears on a Nanite mesh (facade/street/set piece glass, set piece holo rings,
street cards, decals) therefore uses an opaque or masked master.

Also: MI_W_SignNeon_<Colour> (10 named colour MIs from the signage manifest) and MI_W_Screen_<Clip> (one MI per
flipbook) for code that wants a fixed colour or clip on one placement.

The last step logs a coverage line per group ("[apex_city_kit] coverage <group>: N slots, 0 unbound").
"""

import traceback

import unreal

PREFIX = "[apex_city_kit]"
MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary

FAC = "environment_facades"
SIGN = "environment_signage"
ROOF = "environment_rooftops"
STREET = "environment_street"
SP = "environment_setpieces"
KIT_GROUPS = (FAC, SIGN, ROOF, STREET, SP)
# Older ready kits: their slots are checked by the coverage report too (MIs come from apex_world_materials).
CHECK_GROUPS = KIT_GROUPS + ("environment_props", "track_kit_roadside")

AWM = None   # apex_world_materials (graph adapter, texture lookups, MI builder)
ERRORS = []
WARNINGS = []

# Signage manifest neon colours: (name, sRGB hex, UE emissive multiplier at the city's night exposure).
NEON_PALETTE = (
    ("Magenta", "#FF2BD6", 30.0),
    ("Cyan", "#19E6FF", 30.0),
    ("Violet", "#7A3CFF", 34.0),
    ("Amber", "#FFB000", 22.0),
    ("Green", "#3DFF7A", 26.0),
    ("Red", "#FF2E4D", 30.0),
    ("Blue", "#3FA9FF", 30.0),
    ("White", "#E8F6FF", 18.0),
    ("Pink", "#FF7AD9", 28.0),
    ("Orange", "#FF6A1A", 24.0),
)

# Flipbooks (signage manifest texture table): name -> (cols, rows, fps, class) ; class 0 = 16:9, 1 = 1:2, 2 = ticker.
FLIPBOOKS = {
    "T_Screen_NitroPromo_E": (8, 8, 24, 0),
    "T_Screen_CitySting_E": (4, 4, 12, 0),
    "T_Screen_CarSweep_E": (8, 8, 24, 0),
    "T_Screen_Waves_E": (8, 8, 20, 0),
    "T_Screen_NekoNoodleAd_E": (4, 4, 10, 0),
    "T_Screen_JoulvexSoda_E": (4, 4, 10, 0),
    "T_Screen_NightCircuit_E": (4, 4, 6, 0),
    "T_Screen_HoloKoi_E": (4, 4, 10, 0),
    "T_Screen_Bassline_E": (4, 4, 12, 0),
    "T_Screen_GlyphRain_E": (4, 4, 12, 0),
    "T_Facade_NitroVertical_E": (8, 4, 16, 1),
    "T_Facade_LiquidGlyph_E": (8, 4, 12, 1),
    "T_Facade_GemZyvre_E": (8, 4, 12, 1),
    "T_Screen_Ticker_E": (1, 1, 0, 2),
}
WIDE_POOL = ("T_Screen_NitroPromo_E", "T_Screen_NekoNoodleAd_E", "T_Screen_CarSweep_E", "T_Screen_JoulvexSoda_E")
TALL_POOL = ("T_Facade_NitroVertical_E", "T_Facade_LiquidGlyph_E")
WIDE_PARAMS = ("WideA", "WideB", "WideC", "WideD")
TALL_PARAMS = ("TallA", "TallB")


def log(msg):
    unreal.log("{} {}".format(PREFIX, msg))


def warn(msg):
    WARNINGS.append(msg)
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
    return awm


# ----------------------------------------------------------------------------------------- HLSL

# Shared per-pixel terms for the kit surfaces: x = wetness, y = macro variation (-0.5..0.5 x Macro), z = grime.
KIT_TERMS_HLSL = r"""
float up = saturate(Nws.z);
float side = 1.0 - abs(Nws.z);
// Rain streaks on walls: world-aligned columns (one per ~9 cm along the wall), some wet, running down.
float along = dot(WP.xy, float2(-Nws.y, Nws.x));
float r = frac(sin(floor(along / 9.0) * 12.9898) * 43758.5453);
float s = smoothstep(0.62, 1.0, r) * (0.55 + 0.45 * sin(WP.z / 70.0 + r * 6.2831853 + Time * (0.4 + 2.6 * Rain)));
float streak = s * side * StreakAmount * saturate(Wet + Rain);
float wet = saturate(Wet * WetAmount * lerp(0.2, 1.0, up) + streak);
// Macro variation: value noise with ~25 m cells, so big walls do not repeat their 8 m trim tile.
float2 p = WP.xy / 2500.0 + WP.z / 4000.0;
float2 i = floor(p);
float2 f = frac(p);
f = f * f * (3.0 - 2.0 * f);
float a = frac(sin(dot(i, float2(127.1, 311.7))) * 43758.5453);
float b = frac(sin(dot(i + float2(1.0, 0.0), float2(127.1, 311.7))) * 43758.5453);
float c = frac(sin(dot(i + float2(0.0, 1.0), float2(127.1, 311.7))) * 43758.5453);
float d = frac(sin(dot(i + float2(1.0, 1.0), float2(127.1, 311.7))) * 43758.5453);
float n = lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
// Grime near the instance's base (pivots are on the ground for buildings, street props and set pieces).
float grime = Grime * saturate(1.0 - LP.z / max(GrimeHeight, 1.0)) * (1.0 - 0.5 * up);
return float4(wet, (n - 0.5) * Macro, grime, 0.0);
"""
KIT_UV_HLSL = "return UV * Scale;"
KIT_NUV_HLSL = "return UV * Scale + Time * Pan.xy;"
KIT_BASE_HLSL = r"""
float3 t = float3(I0, I1, I2);
float3 c = lerp(float3(1.0, 1.0, 1.0), BC.rgb, BaseTexAmount) * Color * t;
c *= 1.0 + K.y;
c *= lerp(float3(1.0, 1.0, 1.0), GrimeColor, saturate(K.z));
return c * lerp(1.0, 0.6, K.x);
"""
KIT_ROUGH_HLSL = r"""
float r = lerp(1.0, ORM.g, ORMAmount) * Roughness + K.y * 0.3;
return saturate(lerp(r, 0.05, K.x * 0.85));
"""
KIT_METAL_HLSL = "return saturate(lerp(0.0, ORM.b, ORMAmount) * MetallicScale + Metallic);"
KIT_AO_HLSL = "return lerp(1.0, ORM.r, ORMAmount * AOAmount);"
KIT_NORMAL_HLSL = r"""
float3 n = float3(N.xy * NormalStrength, N.z);
n = normalize(n);
return normalize(lerp(n, float3(0.0, 0.0, 1.0), saturate(K.x * 0.6)));
"""
KIT_EMIS_HLSL = "return E.rgb * EmissiveColor * EmissiveStrength * I3 * (1.0 + NeonResponse * NeonPulse);"
KIT_MASK_HLSL = r"""
float lum = dot(E.rgb, float3(0.3, 0.59, 0.11)) * MaskEGain;
float m = lerp(BC.a, saturate(lum), MaskFromEmissive) * Opacity - AlphaClip + 0.5;
// Netting and chain-link: once a wire is thinner than a pixel the clip breaks it into crawling dashes. From there on the
// filtered alpha is the share of the pixel the wires cover: dither that, the temporal upscaler resolves it to a veil.
if (NetFade > 0.0 && UV.x > NetMin.x && UV.y > NetMin.y)
{
	float fp = max(length(ddx(UV)), length(ddy(UV))) * NetTexels;
	float t = saturate((log2(max(fp, 1.0)) - 0.4) / 1.2) * NetFade;
	float n = InterleavedGradientNoise(Parameters.SvPosition.xy, View.StateFrameIndexMod8);
	m = lerp(m, BC.a * NetGain > n ? 1.0 : 0.0, t);
}
return m;
"""
KIT_SSS_HLSL = "return lerp(float3(1.0, 1.0, 1.0), BC.rgb, BaseTexAmount) * SubsurfaceColor * SubsurfaceAmount * (Net < 0.999 ? 0.0 : 1.0);"

# %PALETTE% is replaced by neon_palette_hlsl(): linear RGB + strength relative to 30.
KIT_NEON_HLSL = r"""
float4 pal[10] = {
	%PALETTE%
};
float3 t = float3(I0, I1, I2);
float3 col = Color;
float k = 1.0;
float idx = -1.0;
if (Var > 0.5) { idx = fmod(floor(Var + 0.5) - 1.0 + PaletteOffset, 10.0); }
else if (AutoVary > 0.5 && Rnd > 0.0) { idx = fmod(floor(frac(Rnd * 7.31) * 10.0) + PaletteOffset, 10.0); }
if (idx >= 0.0)
{
	float4 p = pal[(int)clamp(idx, 0.0, 9.0)];
	col = p.rgb;
	k = p.a;
}
// Custom data tint that is not the untouched default replaces the colour (placement-chosen colour).
if (!(t.x > 0.999 && t.y > 0.999 && t.z > 0.999)) { col = t; k = 1.0; }
float facing = saturate(dot(normalize(Nws), normalize(V)));
float core = pow(facing, 3.0) * CoreAmount;
float3 e = lerp(col, float3(1.0, 1.0, 1.0), core) * Strength * k * I3;
if (ChaseAmount > 0.0)
{
	float ch = step(0.5, frac(UV.x * ChaseCount - Time * ChaseSpeed + Phase));
	e *= lerp(1.0, lerp(ChaseLow, 1.0, ch), ChaseAmount);
}
float fl = 1.0;
if (Rnd > 1.0 - FlickerChance)
{
	float tt = floor(Time * 13.0 + Rnd * 97.0);
	float h = frac(sin(tt * 12.9898 + Rnd * 78.233) * 43758.5453);
	fl = (h < 0.3) ? 0.12 : 1.0;
}
return e * fl * (1.0 + NeonResponse * NeonPulse);
"""

KIT_SCREEN_HLSL = r"""
// Display size per UV unit from the screen-space derivatives (exact for the planar, affinely mapped display quads).
float2 du = ddx(UV);
float2 dv = ddy(UV);
float3 px = ddx(P);
float3 py = ddy(P);
float det = du.x * dv.y - du.y * dv.x;
float lenU = 1600.0;
float lenV = 900.0;
if (abs(det) > 1e-12)
{
	float3 dPdu = (px * dv.y - py * du.y) / det;
	float3 dPdv = (py * du.x - px * dv.x) / det;
	lenU = length(dPdu);
	lenV = max(length(dPdv), 1e-3);
}
float aspect = lenU / lenV;
float kind = (Kind > -0.5) ? Kind : ((aspect > 6.0) ? 2.0 : ((aspect < 1.0) ? 1.0 : 0.0));
// Which clip: custom data 4 (1-based) > the MI's Pick > a per-instance / per-object hash.
float h = frac(Rnd * 17.31 + Phase * 3.7 + dot(floor(OP / 100.0), float3(0.1031, 0.0973, 0.0617)));
float tt = Time + h * 37.0;
float2 suv = clamp(UV, 0.002, 0.998);
float3 c = float3(1.0, 1.0, 1.0);
if (kind < 0.5)
{
	float n = clamp(floor(WideCount + 0.5), 1.0, 4.0);
	float pk = (Var > 0.5) ? fmod(floor(Var + 0.5) - 1.0, n) : ((Pick > -0.5) ? min(Pick, n - 1.0) : floor(h * n));
	float3 cfg = (pk < 0.5) ? CfgA : ((pk < 1.5) ? CfgB : ((pk < 2.5) ? CfgC : CfgD));
	float2 dims = max(cfg.xy, float2(1.0, 1.0));
	float fr = floor(fmod(tt * cfg.z, dims.x * dims.y));
	float2 fuv = (float2(fmod(fr, dims.x), floor(fr / dims.x)) + suv) / dims;
	float2 gx = du / dims;
	float2 gy = dv / dims;
	if (pk < 0.5) { c = WideA.SampleGrad(WideASampler, fuv, gx, gy).rgb; }
	else if (pk < 1.5) { c = WideB.SampleGrad(WideBSampler, fuv, gx, gy).rgb; }
	else if (pk < 2.5) { c = WideC.SampleGrad(WideCSampler, fuv, gx, gy).rgb; }
	else { c = WideD.SampleGrad(WideDSampler, fuv, gx, gy).rgb; }
}
else if (kind < 1.5)
{
	// Two animated clips, then the poster atlas (4 x 2, SourceArt/HarborShops/build_posters.py): one poster per screen, changing
	// every 20 s with a short cut to black.
	float n = clamp(floor(TallCount + 0.5), 1.0, 10.0);
	float pk = (Var > 0.5) ? fmod(floor(Var + 0.5) - 1.0, n) : ((Pick > -0.5) ? min(Pick, n - 1.0) : floor(h * n));
	if (pk > 1.5)
	{
		float slot = tt / 20.0;
		float idx = fmod(pk - 2.0 + floor(slot) * 3.0, 8.0);
		c = Posters.SampleGrad(PostersSampler, (float2(fmod(idx, 4.0), floor(idx / 4.0)) + suv) / float2(4.0, 2.0), du / float2(4.0, 2.0), dv / float2(4.0, 2.0)).rgb
			* saturate(abs(frac(slot) - 0.5) < 0.49 ? 1.0 : 0.1) * PosterGain;
	}
	else
	{
	float3 cfg = (pk < 0.5) ? CfgTA : CfgTB;
	float2 dims = max(cfg.xy, float2(1.0, 1.0));
	float fr = floor(fmod(tt * cfg.z, dims.x * dims.y));
	float2 fuv = (float2(fmod(fr, dims.x), floor(fr / dims.x)) + suv) / dims;
	float2 gx = du / dims;
	float2 gy = dv / dims;
	if (pk < 0.5) { c = TallA.SampleGrad(TallASampler, fuv, gx, gy).rgb; }
	else { c = TallB.SampleGrad(TallBSampler, fuv, gx, gy).rgb; }
	}
}
else if (kind < 2.5)
{
	c = Ticker.SampleGrad(TickerSampler, float2(UV.x + Time * TickerSpeed, UV.y), du, dv).rgb;
}
// kind 3: no clip, the mask alone shapes the light (holo cone).
// Contrast > 1 deepens the clip's darks against its highlights (additive holo cards over lit facades).
c = pow(max(c, float3(0.0, 0.0, 0.0)), Contrast);
if (MaskMode < 0.5)
{
	// RGB sub-pixel LED mask (16 x 16 LEDs per tile) at LEDPitch cm, faded out with distance.
	float2 sc = float2(lenU, lenV) / max(LEDPitch * 16.0, 1.0);
	float3 m = Mask.SampleGrad(MaskSampler, UV * sc, du * sc, dv * sc).rgb;
	float dist = length(P - Cam);
	float fade = saturate((LEDFadeEnd - dist) / max(LEDFadeEnd - LEDFadeStart, 1.0));
	c *= lerp(float3(1.0, 1.0, 1.0), m * LEDGain, LEDAmount * fade);
}
else
{
	c *= Mask.SampleGrad(MaskSampler, UV + float2(Time * MaskPanU, 0.0), du, dv).r;
}
float scan = 1.0 - ScanAmount * (0.5 + 0.5 * sin(UV.y * ScanCount * 6.2831853 - Time * ScanSpeed));
float fl = 1.0;
if (FlickerAmount > 0.0)
{
	float tq = floor(Time * 9.0 + h * 31.0);
	float hh = frac(sin(tq * 91.7 + h * 13.1) * 43758.5453);
	fl = lerp(1.0, (hh < 0.2) ? 0.35 : 1.0, FlickerAmount);
}
return c * Color * Strength * float3(I0, I1, I2) * I3 * scan * fl * Opacity;
"""


def neon_palette_hlsl():
    rows = []
    for _name, hexcol, mult in NEON_PALETTE:
        r, g, b = AWM.lin(hexcol)
        rows.append("float4({:.5f}, {:.5f}, {:.5f}, {:.4f})".format(r, g, b, mult / 30.0))
    return ",\n\t".join(rows)


# ----------------------------------------------------------------------------------------- graph helpers

def local_position(w):
    cls = getattr(unreal, "MaterialExpressionLocalPosition", None)
    if cls is None:
        warn("MaterialExpressionLocalPosition missing; ground grime uses a constant height")
        return w.const4((0.0, 0.0, 1.0e6, 0.0), col=7)
    return w.g.expr(cls, *w.pos(7))  # default origin: instance (ISM instances get their own local space)


def inst_rnd(w):
    """0..1 per instance from where the instance stands. PerInstanceRandom changed from one run to the next, and with it the
    lit windows, the words on the signs and the rooms behind the shop glass: the same street never looked the same twice."""
    def make():
        src = getattr(unreal, "MaterialPositionTransformSource", None)
        cls = getattr(unreal, "MaterialExpressionTransformPosition", None)
        if src is None or cls is None:
            warn("no instance-space transform; falling back to PerInstanceRandom")
            return w.rnd()
        tp = w.g.expr(cls, *w.pos(7))
        AWM.S.set_prop(tp, "transform_source_type", AWM.S.enum_value(src, "TRANSFORMPOSSOURCE_INSTANCE"))
        AWM.S.set_prop(tp, "transform_type", AWM.S.enum_value(src, "TRANSFORMPOSSOURCE_WORLD"))
        w.link_any(w.g.expr(unreal.MaterialExpressionConstant3Vector, *w.pos(8)), tp, ("", "Input"))
        return w.custom("InstanceRandom", """
float3 p = round(P / 4.0);
p -= 512.0 * floor(p / 512.0);
return frac(sin(dot(p, float3(12.9898, 78.233, 37.719))) * 4375.8545);
""", [("P", tp)], 1, col=6)
    return w._cached("inst_rnd", make)


def object_position(w):
    cls = getattr(unreal, "MaterialExpressionObjectPositionWS", None)
    if cls is None:
        return w.const4((0.0, 0.0, 0.0, 0.0), col=7)
    return w.g.expr(cls, *w.pos(7))


def tex_object(w, param, candidates, fallback_path):
    """TextureObjectParameter (for SampleGrad inside a Custom node). Records the sampler type for MI checks."""
    name, tex = w.ctx.imported.first_texture(candidates)
    if tex is None:
        tex = unreal.load_asset(fallback_path)
        AWM.missing(w.ctx, "{}: no texture for {} (tried {}); engine fallback".format(
            w.mat.get_name(), param, ", ".join(candidates)))
    x, y = w.pos(4)
    node = w.g.expr(unreal.MaterialExpressionTextureObjectParameter, x, y)
    node.set_editor_property("parameter_name", param)
    node.set_editor_property("group", AWM.PARAM_GROUP)
    st = None
    if tex is not None:
        node.set_editor_property("texture", tex)
        st = AWM.sampler_for(tex)
        if st is not None:
            AWM.S.set_prop(node, "sampler_type", st, required=False)
    w.tex_params[param] = st
    return node


def kit_inputs_common(w):
    return [("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)), ("I3", w.cd(3))]


# ----------------------------------------------------------------------------------------- masters

def kit_surface_graph(ctx, mat, w, masked):
    if masked:
        AWM.configure_world(mat, blend="masked", shading="lit", two_sided=True, nanite=True)
        AWM.S.set_prop(mat, "shading_model", AWM.S.enum_value(unreal.MaterialShadingModel, "MSM_TWO_SIDED_FOLIAGE"))
    else:
        AWM.configure_world(mat, blend="opaque", shading="lit", nanite=True)
    uv = w.custom("KitUV", KIT_UV_HLSL, [("UV", w.uv(0)), ("Scale", w.scalar("UVScale", 1.0))], 2, col=5)
    if masked:
        bc_names = ("T_Street_Cards_BC", "T_SP_Decals_BC", "T_Roof_Banner_BC")
        orm_names = ("T_Street_Cards_ORM", "T_SP_Decals_ORM", "T_Roof_Trim_ORM")
        e_names = ("T_SP_Decals_E", "T_Roof_Banner_E", "T_SP_Holo_E")
    else:
        bc_names = ("T_Env_FacadeTrim_BC", "T_SignTrim_BC", "T_Street_Trim_BC", "T_SP_Trim_BC")
        orm_names = ("T_Env_FacadeTrim_ORM", "T_SignTrim_ORM", "T_Street_Trim_ORM", "T_SP_Trim_ORM")
        e_names = ("T_Street_Trim_E", "T_SignTrim_E", "T_SP_Signs_E")
    bc = w.tex("KitBC", bc_names, uv, (1.0, 1.0, 1.0, 1.0))
    orm = w.tex("KitORM", orm_names, uv, (1.0, 1.0, 0.0, 1.0))
    e = w.tex_switch("UseKitE", "KitE", e_names, uv, (0.0, 0.0, 0.0, 0.0))
    nrm = None
    if not masked:
        nuv = w.custom("KitNormalUV", KIT_NUV_HLSL,
                       [("UV", w.uv(0)), ("Scale", w.scalar("NormalUVScale", 1.0)), ("Time", w.time()),
                        ("Pan", w.vector("NormalPan", (0.0, 0.0, 0.0)))], 2, col=5)
        nrm = w.tex("KitN", ("T_Env_FacadeTrim_N", "T_SignTrim_N", "T_Street_Trim_N", "T_SP_Trim_N"), nuv,
                    (0.0, 0.0, 1.0, 1.0))

    terms = w.custom("KitTerms", KIT_TERMS_HLSL,
                     [("Nws", w.vnormal()), ("WP", w.wp()), ("LP", local_position(w)), ("Time", w.time()),
                      ("Wet", w.mpc("Wetness")), ("Rain", w.mpc("RainAmount")),
                      ("WetAmount", w.scalar("WetAmount", 1.0)),
                      ("StreakAmount", w.scalar("StreakAmount", 0.0)),
                      ("Macro", w.scalar("MacroVariation", 0.0)),
                      ("Grime", w.scalar("GrimeAmount", 0.0)),
                      ("GrimeHeight", w.scalar("GrimeHeight", 300.0))], 4, col=3)
    base = w.custom("KitBase", KIT_BASE_HLSL,
                    [("BC", bc), ("BaseTexAmount", w.scalar("BaseTexAmount", 1.0)),
                     ("Color", w.vector("Color", (1.0, 1.0, 1.0))), ("K", terms),
                     ("GrimeColor", w.vector("GrimeColor", (0.35, 0.32, 0.3)))] + kit_inputs_common(w)[:3], 3, col=1)
    ormamt = w.scalar("ORMAmount", 1.0)
    rough = w.custom("KitRoughness", KIT_ROUGH_HLSL,
                     [("ORM", orm), ("ORMAmount", ormamt), ("Roughness", w.scalar("Roughness", 1.0)), ("K", terms)],
                     1, col=1)
    metal = w.custom("KitMetallic", KIT_METAL_HLSL,
                     [("ORM", orm), ("ORMAmount", ormamt), ("MetallicScale", w.scalar("MetallicScale", 1.0)),
                      ("Metallic", w.scalar("Metallic", 0.0))], 1, col=1)
    ao = w.custom("KitAO", KIT_AO_HLSL, [("ORM", orm), ("ORMAmount", ormamt), ("AOAmount", w.scalar("AOAmount", 1.0))],
                  1, col=1)
    emis = w.custom("KitEmissive", KIT_EMIS_HLSL,
                    [("E", e), ("EmissiveColor", w.vector("EmissiveColor", (1.0, 1.0, 1.0))),
                     ("EmissiveStrength", w.scalar("EmissiveStrength", 0.0)), ("I3", w.cd(3)),
                     ("NeonResponse", w.scalar("NeonResponse", 0.0)), ("NeonPulse", w.mpc("NeonPulse"))], 3, col=1)
    net = None
    if masked:
        # The street card atlas keeps the scaffold net and chain-link in its right half, below the leaves. Net under a work
        # light turned pale green: it gets its own albedo scale, and no light through it.
        net = w.custom("KitNet", "return (UV.x > NetMin.x && UV.y > NetMin.y) ? NetScale : 1.0;",
                       [("UV", w.uv(0)), ("NetMin", w.vector("NetMin", (2.0, 2.0, 0.0))), ("NetScale", w.scalar("NetScale", 1.0))], 1, col=2)
        base = w.custom("KitBaseNet", "return B * M;", [("B", base), ("M", net)], 3, col=1)
    w.out(base, "MP_BASE_COLOR")
    w.out(rough, "MP_ROUGHNESS")
    w.out(metal, "MP_METALLIC")
    w.out(ao, "MP_AMBIENT_OCCLUSION")
    w.out(w.scalar("Specular", 0.5), "MP_SPECULAR")
    w.out(emis, "MP_EMISSIVE_COLOR")
    if masked:
        w.out(w.custom("KitOpacityMask", KIT_MASK_HLSL,
                       [("BC", bc), ("UV", uv), ("NetMin", w.vector("NetMin", (2.0, 2.0, 0.0))), ("NetFade", w.scalar("NetFade", 0.0)),
                        ("NetTexels", w.scalar("NetTexels", 2048.0)), ("NetGain", w.scalar("NetGain", 0.85)), ("E", e), ("MaskFromEmissive", w.scalar("MaskFromEmissive", 0.0)),
                        ("MaskEGain", w.scalar("MaskEGain", 4.0)), ("Opacity", w.scalar("Opacity", 1.0)),
                        ("AlphaClip", w.scalar("AlphaClip", 0.5))], 1, col=1), "MP_OPACITY_MASK")
        w.out(w.custom("KitSubsurface", KIT_SSS_HLSL,
                       [("BC", bc), ("Net", net), ("BaseTexAmount", w.scalar("BaseTexAmount", 1.0)),
                        ("SubsurfaceColor", w.vector("SubsurfaceColor", (0.18, 0.35, 0.08))),
                        ("SubsurfaceAmount", w.scalar("SubsurfaceAmount", 0.0))], 3, col=1), "MP_SUBSURFACE_COLOR")
    else:
        normal = w.custom("KitNormal", KIT_NORMAL_HLSL,
                          [("N", nrm), ("NormalStrength", w.scalar("NormalStrength", 1.0)), ("K", terms)], 3, col=1)
        w.out(normal, "MP_NORMAL")


def build_kit_surface(ctx, mat, w):
    kit_surface_graph(ctx, mat, w, masked=False)


def build_kit_surface_masked(ctx, mat, w):
    kit_surface_graph(ctx, mat, w, masked=True)


def build_kit_neon(ctx, mat, w):
    AWM.configure_world(mat, shading="unlit", nanite=True)
    cv = w.g.expr(unreal.MaterialExpressionCameraVectorWS, *w.pos(7))
    inputs = [
        ("Color", w.vector("Color", "#FF2BD6")),
        ("Strength", w.scalar("EmissiveStrength", 30.0)),
        ("Var", w.cd(AWM.CD_VARIANT)), ("Phase", w.cd(AWM.CD_PHASE)), ("Rnd", inst_rnd(w)),
        ("AutoVary", w.scalar("AutoVary", 1.0)),
        ("PaletteOffset", w.scalar("PaletteOffset", 0.0)),
        ("Nws", w.vnormal()), ("V", cv),
        ("CoreAmount", w.scalar("CoreAmount", 0.55)),
        ("UV", w.uv(0)), ("Time", w.time()),
        ("ChaseAmount", w.scalar("ChaseAmount", 0.0)),
        ("ChaseCount", w.scalar("ChaseCount", 24.0)),
        ("ChaseSpeed", w.scalar("ChaseSpeed", 1.5)),
        ("ChaseLow", w.scalar("ChaseLow", 0.15)),
        ("FlickerChance", w.scalar("FlickerChance", 0.0)),
        ("NeonResponse", w.scalar("NeonResponse", 0.15)),
        ("NeonPulse", w.mpc("NeonPulse")),
    ] + kit_inputs_common(w)
    code = KIT_NEON_HLSL.replace("%PALETTE%", neon_palette_hlsl())
    w.out(w.custom("KitNeonEmissive", code, inputs, 3, col=1), "MP_EMISSIVE_COLOR")


def kit_screen_graph(ctx, mat, w, additive):
    if additive:
        AWM.configure_world(mat, blend="additive", shading="unlit", two_sided=False)
    else:
        AWM.configure_world(mat, shading="unlit")
    black = "/Engine/EngineResources/Black.Black"
    inputs = [("UV", w.uv(0)), ("P", w.wp()), ("Cam", w.cam()), ("OP", object_position(w)), ("Rnd", inst_rnd(w)),
              ("Time", w.time()), ("Var", w.cd(AWM.CD_VARIANT)), ("Phase", w.cd(AWM.CD_PHASE))]
    for i, param in enumerate(WIDE_PARAMS):
        name = WIDE_POOL[i]
        inputs.append((param, tex_object(w, param, (name,) + WIDE_POOL, black)))
        cols, rows, fps, _k = FLIPBOOKS[name]
        inputs.append(("Cfg" + param[-1], w.vector(param + "Cfg", (float(cols), float(rows), float(fps)))))
    for i, param in enumerate(TALL_PARAMS):
        name = TALL_POOL[i]
        inputs.append((param, tex_object(w, param, (name,) + TALL_POOL, black)))
        cols, rows, fps, _k = FLIPBOOKS[name]
        inputs.append(("CfgT" + param[-1], w.vector(param + "Cfg", (float(cols), float(rows), float(fps)))))
    inputs.append(("Posters", tex_object(w, "Posters", ("T_City_Posters_E", TALL_POOL[0]), black)))
    inputs.append(("PosterGain", w.scalar("PosterGain", 0.8)))
    inputs.append(("Ticker", tex_object(w, "Ticker", ("T_Screen_Ticker_E",), black)))
    mask_names = ("T_HoloPanel_M", "T_ScreenLED_M") if additive else ("T_ScreenLED_M", "T_HoloPanel_M")
    inputs.append(("Mask", tex_object(w, "Mask", mask_names, "/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture")))
    inputs += [
        ("Kind", w.scalar("Kind", -1.0)),
        ("Pick", w.scalar("Pick", -1.0)),
        ("WideCount", w.scalar("WideCount", 4.0)),
        ("TallCount", w.scalar("TallCount", 2.0)),
        ("TickerSpeed", w.scalar("TickerSpeed", 0.035)),
        ("MaskMode", w.scalar("MaskMode", 1.0 if additive else 0.0)),
        ("MaskPanU", w.scalar("MaskPanU", 0.0)),
        ("LEDPitch", w.scalar("LEDPitch", 6.0)),
        ("LEDGain", w.scalar("LEDGain", 1.8)),
        ("LEDAmount", w.scalar("LEDAmount", 0.85)),
        ("LEDFadeStart", w.scalar("LEDFadeStart", 1500.0)),
        ("LEDFadeEnd", w.scalar("LEDFadeEnd", 4500.0)),
        ("ScanAmount", w.scalar("ScanAmount", 0.08)),
        ("ScanCount", w.scalar("ScanCount", 180.0)),
        ("ScanSpeed", w.scalar("ScanSpeed", 0.0)),
        ("FlickerAmount", w.scalar("FlickerAmount", 0.0)),
        ("Contrast", w.scalar("Contrast", 1.0)),
        ("Color", w.vector("Color", (1.0, 1.0, 1.0))),
        ("Strength", w.scalar("EmissiveStrength", 8.0)),
        ("Opacity", w.scalar("Opacity", 1.0)),
    ] + kit_inputs_common(w)
    w.out(w.custom("KitScreenEmissive", KIT_SCREEN_HLSL, inputs, 3, col=1), "MP_EMISSIVE_COLOR")


def build_kit_screen(ctx, mat, w):
    kit_screen_graph(ctx, mat, w, additive=False)


def build_kit_screen_add(ctx, mat, w):
    kit_screen_graph(ctx, mat, w, additive=True)


# Overhead cables, wires and guy lines: 1-3 cm tubes that a pixel is wider than from 15 m on. The vertex shader pushes the tube
# out along its normals until it covers MinPixels on screen (up to MaxWiden times), so the line stays one line in motion.
CABLE_WPO_HLSL = r"""
float dist = length(P - Cam);
float px = dist * 2.0 * View.ViewSizeAndInvSize.z / max(View.ViewToClip[0][0], 0.1);
float r = min(px * 0.5 * MinPixels, Radius * MaxWiden);
return normalize(Nws) * max(r - Radius, 0.0);
"""


def build_cable(ctx, mat, w):
    AWM.configure_world(mat, shading="lit", nanite=False)
    w.out(w.vector("Color", (0.02, 0.02, 0.024)), "MP_BASE_COLOR")
    w.out(w.scalar("Roughness", 0.75), "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.2), "MP_SPECULAR")
    w.out(w.custom("CableWiden", CABLE_WPO_HLSL,
                   [("P", w.wp()), ("Cam", w.cam()), ("Nws", w.vnormal()),
                    ("MinPixels", w.scalar("MinPixels", 1.5)), ("Radius", w.scalar("Radius", 1.3)),
                    ("MaxWiden", w.scalar("MaxWiden", 9.0))], 3, col=1), "MP_WORLD_POSITION_OFFSET")


MASTERS = (
    ("M_Apex_Cable", build_cable),
    ("M_Apex_KitSurface", build_kit_surface),
    ("M_Apex_KitSurfaceMasked", build_kit_surface_masked),
    ("M_Apex_KitNeon", build_kit_neon),
    ("M_Apex_KitScreen", build_kit_screen),
    ("M_Apex_KitScreenAdd", build_kit_screen_add),
)
# Masters from apex_world_materials this script parents MIs to (they must already exist).
WORLD_MASTERS = ("M_Apex_Neon", "M_Apex_FacadeInterior", "M_Apex_FacadeNeon", "M_Apex_Holo")


def register_world_master(ctx, name):
    """ctx.masters entry for a master built by apex_world_materials earlier in this run (or a previous run)."""
    path = AWM.asset_obj_path(AWM.WORLD_DIR, name)
    mat = EAL.load_asset(path)
    if mat is None:
        return False
    tex = {}
    try:
        for p in MEL.get_texture_parameter_names(mat):
            st = None
            try:
                t = MEL.get_material_default_texture_parameter_value(mat, p)
                st = AWM.sampler_for(t) if t is not None else None
            except Exception:  # noqa: BLE001
                st = None
            tex[str(p)] = st
    except Exception as exc:  # noqa: BLE001
        warn("{}: texture parameter names unavailable ({})".format(name, exc))
    switches = set()
    try:
        switches = set(str(s) for s in MEL.get_static_switch_parameter_names(mat))
    except Exception as exc:  # noqa: BLE001
        warn("{}: static switch names unavailable ({})".format(name, exc))
    ctx.masters[name] = {"path": path, "tex": tex, "switches": switches}
    return True


# ----------------------------------------------------------------------------------------- MI specs

def ksurf(name, group, bc=None, n=None, orm=None, e=None, color=(1.0, 1.0, 1.0), rough=1.0, metal=0.0,
          metal_scale=1.0, spec=0.5, emis=0.0, emis_color=(1.0, 1.0, 1.0), wet=1.0, streak=0.0, macro=0.0, grime=0.0,
          grime_h=300.0, normal=1.0, uv=1.0, npan=None, nscale=1.0, ao=1.0, neon_resp=0.0, masked=False,
          clip=0.5, mask_from_e=0.0, sss=0.0, sss_color=(0.18, 0.35, 0.08), opacity=1.0, net=None):
    s = {
        "UVScale": uv, "BaseTexAmount": 1.0 if bc else 0.0, "ORMAmount": 1.0 if orm else 0.0,
        "Roughness": rough, "Metallic": metal, "MetallicScale": metal_scale, "AOAmount": ao, "Specular": spec,
        "EmissiveStrength": emis if e else 0.0, "NeonResponse": neon_resp,
        "WetAmount": wet, "StreakAmount": streak, "MacroVariation": macro, "GrimeAmount": grime, "GrimeHeight": grime_h,
    }
    v = {"Color": color, "EmissiveColor": emis_color}
    t = {}
    sw = {"UseKitE": bool(e)}
    if bc:
        t["KitBC"] = bc
    if orm:
        t["KitORM"] = orm
    if e:
        t["KitE"] = e
    if masked:
        s.update({"AlphaClip": clip, "MaskFromEmissive": mask_from_e, "SubsurfaceAmount": sss, "Opacity": opacity})
        v["SubsurfaceColor"] = sss_color
        if net:
            v["NetMin"] = (net[0], net[1], 0.0)
            s["NetScale"] = net[2]
            s["NetFade"] = 1.0
    else:
        s["NormalStrength"] = normal if n else 0.0
        s["NormalUVScale"] = nscale
        if n:
            t["KitN"] = n
        if npan:
            v["NormalPan"] = (npan[0], npan[1], 0.0)
    parent = "M_Apex_KitSurfaceMasked" if masked else "M_Apex_KitSurface"
    return AWM.mi(name, parent, s, v, t, sw, group)


def kneon(name, group, color, strength, auto=1.0, offset=0.0, core=0.55, chase=0.0, chase_count=24.0,
          chase_speed=1.5, flicker=0.03):
    s = {"EmissiveStrength": strength, "AutoVary": auto, "PaletteOffset": offset, "CoreAmount": core,
         "ChaseAmount": chase, "ChaseCount": chase_count, "ChaseSpeed": chase_speed, "FlickerChance": flicker}
    return AWM.mi(name, "M_Apex_KitNeon", s, {"Color": color}, None, None, group)


def wneon(name, group, color, strength, etex=None, blink=0.0, duty=0.5, low=0.05, pulse=0.0, pmin=0.7, flicker=0.0):
    """M_Apex_Neon (apex_world_materials) MI: textured emissive."""
    s = {"EmissiveStrength": strength, "BlinkHz": blink, "BlinkDuty": duty, "BlinkLow": low, "PulseHz": pulse,
         "PulseMin": pmin, "FlickerChance": flicker}
    t = {"EmissiveTex": etex} if etex else {}
    return AWM.mi(name, "M_Apex_Neon", s, {"Color": color}, t, None, group)


def kscreen(name, group, wide=None, tall=None, kind=-1.0, pick=-1.0, strength=8.0, additive=False, mask=None,
            mask_mode=None, mask_pan=0.0, color=(1.0, 1.0, 1.0), opacity=1.0, flicker=0.0, scan=0.08,
            scan_speed=0.0, led_pitch=6.0, contrast=1.0, scan_count=None, posters=False):
    """wide / tall: lists of flipbook names (up to 4 / 2); configs come from FLIPBOOKS."""
    s = {"Kind": kind, "Pick": pick, "EmissiveStrength": strength, "Opacity": opacity, "FlickerAmount": flicker,
         "ScanAmount": scan, "ScanSpeed": scan_speed, "MaskPanU": mask_pan, "LEDPitch": led_pitch,
         "Contrast": contrast}
    if scan_count is not None:
        s["ScanCount"] = scan_count
    v = {"Color": color}
    t = {}
    if wide:
        for i, tex in enumerate(wide[:4]):
            t[WIDE_PARAMS[i]] = tex
            c = FLIPBOOKS[tex]
            v[WIDE_PARAMS[i] + "Cfg"] = (float(c[0]), float(c[1]), float(c[2]))
        s["WideCount"] = float(min(len(wide), 4))
    if tall:
        for i, tex in enumerate(tall[:2]):
            t[TALL_PARAMS[i]] = tex
            c = FLIPBOOKS[tex]
            v[TALL_PARAMS[i] + "Cfg"] = (float(c[0]), float(c[1]), float(c[2]))
        s["TallCount"] = 10.0 if posters else float(min(len(tall), 2))
    if mask:
        t["Mask"] = mask
    if mask_mode is not None:
        s["MaskMode"] = mask_mode
    return AWM.mi(name, "M_Apex_KitScreenAdd" if additive else "M_Apex_KitScreen", s, v, t, None, group)


def mi_specs():
    n = AWM.slot_mi_name
    T = []

    # ---- environment/facades: trim (wettable, macro variation, rain streaks, ground grime), parallax rooms,
    # opaque mirror glass (merged buildings are Nanite), facade neon atlas.
    T += [
        ksurf(n("M_FacadeTrim", FAC), FAC, bc="T_Env_FacadeTrim_BC", n="T_Env_FacadeTrim_N",
              orm="T_Env_FacadeTrim_ORM", wet=1.0, streak=0.55, macro=0.25, grime=0.45, grime_h=320.0),
        AWM.mi(n("M_FacadeInterior", FAC), "M_Apex_FacadeInterior",
               {"EmissiveStrength": 4.5, "BaseDim": 0.4}, None,
               {"InteriorBC": "T_Env_Interior_BC", "InteriorE": "T_Env_Interior_E", "InteriorM": "T_Env_Interior_M"},
               None, FAC),
        ksurf(n("M_FacadeGlass", FAC), FAC, color=AWM.lin("#0B1220"), rough=0.035, metal=0.15, spec=1.0, wet=0.0,
              streak=0.6),
        AWM.mi(n("M_FacadeNeon", FAC), "M_Apex_FacadeNeon", {"EmissiveStrength": 14.0}, None,
               {"FacadeNeonE": "T_Env_FacadeNeon_E"}, None, FAC),
    ]

    # ---- environment/signage
    T += [
        ksurf(n("M_SignTrim", SIGN), SIGN, bc="T_SignTrim_BC", n="T_SignTrim_N", orm="T_SignTrim_ORM",
              e="T_SignTrim_E", emis=4.0, wet=0.6, streak=0.3),
        kneon(n("M_SignNeonA", SIGN), SIGN, "#FF2BD6", 30.0, offset=0.0),
        kneon(n("M_SignNeonB", SIGN), SIGN, "#19E6FF", 28.0, offset=3.0),
        kneon(n("M_SignBulbs", SIGN), SIGN, "#FFB000", 20.0, auto=0.0, core=0.35, chase=0.75, chase_count=24.0,
              chase_speed=1.2, flicker=0.0),
        ksurf(n("M_SignLightbox", SIGN), SIGN, bc="T_SignLightbox_BC", e="T_SignLightbox_E", emis=6.0, rough=0.3,
              wet=0.0),
        kscreen(n("M_Screen", SIGN), SIGN, wide=list(WIDE_POOL), tall=list(TALL_POOL), strength=8.0, posters=True),
        kscreen(n("M_HoloCard", SIGN), SIGN, wide=["T_Screen_Waves_E", "T_Screen_Bassline_E", "T_Screen_Waves_E",
                                                    "T_Screen_GlyphRain_E"],
                # Additive over lit facades: at 3.0 x 55 % the card washed out. Brighter, with a contrast curve so the
                # clip's darks stay see-through and its highlights pop; coarser, deeper scanlines keep it a hologram.
                kind=0.0, strength=7.0, additive=True, mask="T_HoloPanel_M", mask_mode=1.0,
                color=(0.45, 0.92, 1.0), opacity=0.9, flicker=0.25, scan=0.4, scan_count=110.0, scan_speed=4.0,
                contrast=1.6),
        kscreen(n("M_HoloCone", SIGN), SIGN, kind=3.0, strength=2.5, additive=True, mask="T_HoloCone_M",
                mask_mode=1.0, mask_pan=0.05, color=AWM.lin("#19E6FF"), flicker=0.2, scan=0.2, scan_speed=3.0),
        wneon(n("M_HoloEmitter", SIGN), SIGN, AWM.lin("#19E6FF"), 25.0),
    ]
    # Named colour MIs (manifest MI_SignNeon_<Colour>) and one MI per flipbook, for code that picks per placement.
    for cname, hexcol, mult in NEON_PALETTE:
        T.append(kneon("MI_W_SignNeon_{}".format(cname), SIGN, hexcol, mult, auto=0.0))
    for tex, (_c, _r, _f, klass) in sorted(FLIPBOOKS.items()):
        clip = tex.replace("T_Screen_", "").replace("T_Facade_", "").replace("_E", "")
        if klass == 0:
            T.append(kscreen("MI_W_Screen_{}".format(clip), SIGN, wide=[tex], tall=list(TALL_POOL), pick=0.0))
        elif klass == 1:
            T.append(kscreen("MI_W_Screen_{}".format(clip), SIGN, wide=list(WIDE_POOL), tall=[tex], pick=0.0))

    # ---- environment/rooftops (5 slots shared by all 94 meshes)
    T += [
        ksurf(n("M_Roof_Trim", ROOF), ROOF, bc="T_Roof_Trim_BC", n="T_Roof_Trim_N", orm="T_Roof_Trim_ORM",
              wet=1.0, streak=0.35, macro=0.15),
        wneon(n("M_Roof_Emissive", ROOF), ROOF, (1.0, 1.0, 1.0), 8.0, etex="T_Roof_Emissive_E"),
        wneon(n("M_Roof_AviationLight", ROOF), ROOF, (1.0, 1.0, 1.0), 30.0, etex="T_Roof_Emissive_E", blink=1.0,
              duty=0.5, low=0.02),
        wneon(n("M_Roof_Lantern", ROOF), ROOF, (1.0, 1.0, 1.0), 3.5, etex="T_Roof_Emissive_E", pulse=0.35,
              pmin=0.8, flicker=0.04),
        ksurf(n("M_Roof_Banner", ROOF), ROOF, bc="T_Roof_Banner_BC", e="T_Roof_Banner_E", emis=1.5, rough=0.85,
              wet=0.3, masked=True, clip=0.33, sss=0.25, sss_color=(0.6, 0.6, 0.6)),
    ]

    # ---- cables (set by the placement code on the span meshes; the poles keep their trim material)
    T += [
        AWM.mi("MI_W_Cable", "M_Apex_Cable", {"Radius": 1.0, "MinPixels": 1.4}, {"Color": (0.012, 0.012, 0.016)}, None, None, None),
        AWM.mi("MI_W_Canyon_Cable", "M_Apex_Cable", {"Radius": 3.0, "MinPixels": 1.4, "MaxWiden": 5.0}, {"Color": (0.045, 0.04, 0.038)}, None, None, None),
    ]

    # ---- environment/street (4 slots). Glass is opaque: the street clusters are Nanite.
    T += [
        ksurf(n("M_Street_Trim", STREET), STREET, bc="T_Street_Trim_BC", n="T_Street_Trim_N", orm="T_Street_Trim_ORM",
              e="T_Street_Trim_E", emis=8.0, wet=1.0, streak=0.2, grime=0.25, grime_h=60.0),
        ksurf(n("M_Street_Prints", STREET), STREET, bc="T_Street_Prints_BC", orm="T_Street_Prints_ORM",
              e="T_Street_Prints_E", emis=4.0, wet=0.4),
        # Foliage: the sign lights a few metres away turned the crowns white and lime; night trees are dark
        # shapes with a few lit leaves.
        ksurf(n("M_Street_Cards", STREET), STREET, bc="T_Street_Cards_BC", orm="T_Street_Cards_ORM", spec=0.08,
              color=(0.2, 0.22, 0.22), wet=0.2, masked=True, clip=0.5, sss=0.09, sss_color=AWM.lin("#2E5A14"),
              net=(0.75, 0.75, 0.3)),
        ksurf(n("M_Street_Glass", STREET), STREET, color=(0.05, 0.07, 0.09), rough=0.04, metal=0.1, spec=1.0, wet=0.0),
    ]

    # ---- environment/setpieces (16 M_SP_* slots; M_CrowdCard is the roadside MI_W_CrowdCard).
    T += [
        ksurf(n("M_SP_Concrete", SP), SP, bc="T_SP_Concrete_BC", n="T_SP_Concrete_N", orm="T_SP_Concrete_ORM",
              wet=1.0, streak=0.4, macro=0.2, grime=0.3, grime_h=250.0),
        ksurf(n("M_SP_Asphalt", SP), SP, bc="T_SP_Asphalt_BC", n="T_SP_Asphalt_N", orm="T_SP_Asphalt_ORM",
              wet=1.0, macro=0.15),
        ksurf(n("M_SP_Trim", SP), SP, bc="T_SP_Trim_BC", n="T_SP_Trim_N", orm="T_SP_Trim_ORM", wet=0.8, streak=0.25),
        wneon(n("M_SP_Neon", SP), SP, (1.0, 1.0, 1.0), 14.0, etex="T_SP_Neon_E", flicker=0.02),
        wneon(n("M_SP_Lamp", SP), SP, (1.0, 1.0, 1.0), 30.0, etex="T_SP_Neon_E"),
        ksurf(n("M_SP_Signs", SP), SP, bc="T_SP_Signs_BC", e="T_SP_Signs_E", emis=4.0, rough=0.45, wet=0.3),
        ksurf(n("M_SP_Container", SP), SP, bc="T_SP_Container_BC", n="T_SP_Container_N", orm="T_SP_Container_ORM",
              wet=1.0, streak=0.3, macro=0.12),
        ksurf(n("M_SP_Billboard", SP), SP, bc="T_SP_Billboard_BC", e="T_SP_Billboard_E", emis=5.0, rough=0.4,
              wet=0.2),
        ksurf(n("M_SP_Metro", SP), SP, bc="T_SP_Metro_BC", n="T_SP_Metro_N", orm="T_SP_Metro_ORM", e="T_SP_Metro_E",
              emis=4.0, wet=0.6, streak=0.25),
        ksurf(n("M_SP_Facade", SP), SP, bc="T_SP_Facade_BC", n="T_SP_Facade_N", orm="T_SP_Facade_ORM",
              e="T_SP_Facade_E", emis=3.0, wet=0.8, streak=0.5, macro=0.2),
        ksurf(n("M_SP_RoofSign", SP), SP, bc="T_SP_RoofSign_BC", e="T_SP_RoofSign_E", emis=3.5, rough=0.4, wet=0.2),
        # Nanite plaza: masked (mask = emissive luminance), not additive.
        ksurf(n("M_SP_Holo", SP), SP, color=(0.0, 0.0, 0.0), e="T_SP_Holo_E", emis=8.0, wet=0.0, masked=True,
              clip=0.5, mask_from_e=1.0),
        ksurf(n("M_SP_Water", SP), SP, color=AWM.lin("#0A1018"), n="T_SP_Water_N", rough=0.03, spec=0.8, wet=0.0,
              nscale=0.5, npan=(0.02, 0.013)),
        AWM.mi(n("M_SP_WaterJet", SP), "M_Apex_Holo",
               {"EmissiveStrength": 1.2, "PanU": 0.0, "FlickerAmount": 0.0, "ScanAmount": 0.0, "ProcBand": 0.0},
               {"Color": AWM.lin("#73CCFF")}, None, {"UseTexture": False}, SP),
        ksurf(n("M_SP_Decal", SP), SP, bc="T_SP_Decals_BC", orm="T_SP_Decals_ORM", e="T_SP_Decals_E", emis=3.0,
              wet=0.5, masked=True, clip=0.33),
        ksurf(n("M_SP_Glass", SP), SP, color=AWM.lin("#08090F"), rough=0.04, metal=0.1, spec=1.0, wet=0.0),
    ]
    return T


# MIs on the one-sided additive master that must render both faces. SM_Holo_Cone is a single-sided open cone
# (manifest: "M_HoloCone: Additive, two-sided"); M_HoloCard stays one-sided (its quads are back-to-back pairs).
TWO_SIDED_SLOTS = ((SIGN, "M_HoloCone"),)


def set_mi_two_sided(name):
    path = "{}/{}".format(AWM.WORLD_DIR, name)
    if not EAL.does_asset_exist(path):
        warn("{}: not found; two-sided override skipped".format(name))
        return
    mic = EAL.load_asset(path)
    ov = mic.get_editor_property("base_property_overrides")
    ov.set_editor_property("override_two_sided", True)
    ov.set_editor_property("two_sided", True)
    mic.set_editor_property("base_property_overrides", ov)
    MEL.update_material_instance(mic)
    if not EAL.save_loaded_asset(mic, False):
        warn("{}: save after the two-sided override failed".format(name))
    else:
        log("{}: two-sided override set".format(name))


# ----------------------------------------------------------------------------------------- coverage

def coverage(ctx):
    """Every slot of every mesh in CHECK_GROUPS must resolve to MI_W_<group>__<slot> or MI_W_<slot>."""
    total_unbound = 0
    per_group = {}
    for group, asset, slots in ctx.imported.mesh_slots():
        if group not in CHECK_GROUPS:
            continue
        g = per_group.setdefault(group, {"slots": 0, "missing": {}})
        for slot in slots:
            g["slots"] += 1
            if AWM.mi_exists(ctx, AWM.slot_mi_name(slot, group)) or AWM.mi_exists(ctx, AWM.slot_mi_name(slot)):
                continue
            g["missing"].setdefault(slot, []).append(asset)
    for group in CHECK_GROUPS:
        g = per_group.get(group)
        if g is None:
            log("coverage {}: not imported".format(group))
            continue
        unbound = sum(len(v) for v in g["missing"].values())
        total_unbound += unbound
        log("coverage {}: {} slots, {} unbound".format(group, g["slots"], unbound))
        for slot, assets in sorted(g["missing"].items()):
            warn("UNBOUND {} {} -> {} (used by {}{})".format(
                group, slot, AWM.slot_mi_name(slot, group), ", ".join(assets[:3]),
                " +{}".format(len(assets) - 3) if len(assets) > 3 else ""))
    if ctx.imported.missing:
        log("textures referenced but not imported: {}".format(", ".join(sorted(ctx.imported.missing))))
    return total_unbound


# ----------------------------------------------------------------------------------------- entry point

def main():
    del ERRORS[:]
    del WARNINGS[:]
    try:
        awm = _bind_helpers()
    except Exception as exc:  # noqa: BLE001
        error("helpers: {}\n{}".format(exc, traceback.format_exc()))
        return len(ERRORS)
    ctx = awm.Ctx()
    present = [g for g in KIT_GROUPS if ctx.imported.has_group(g)]
    if not present:
        log("no city kit group imported; nothing to do")
        return 0
    log("city kit materials starting ({})".format(", ".join(present)))
    try:
        ctx.mpc = EAL.load_asset("{}/{}".format(awm.WORLD_DIR, awm.MPC_NAME))
    except Exception:  # noqa: BLE001
        ctx.mpc = None
    if ctx.mpc is None:
        warn("MPC_ApexWorld missing: wetness/rain/pulse use their defaults")

    for name in WORLD_MASTERS:
        if not register_world_master(ctx, name):
            warn("{} not found (apex_world_materials did not build it); its MIs are skipped".format(name))

    import apex_harbor_look as look_textures
    look_textures.import_shop_textures(ctx, awm)

    for name, builder in MASTERS:
        try:
            if not awm.build_master(ctx, name, builder):
                error("{} did not build cleanly".format(name))
        except Exception as exc:  # noqa: BLE001
            error("{}: {}\n{}".format(name, exc, traceback.format_exc()))

    made = attempted = 0
    for spec in mi_specs():
        if spec["parent"] not in ctx.masters:
            warn("{}: parent {} unavailable; skipped".format(spec["name"], spec["parent"]))
            continue
        try:
            res = awm.build_mi(ctx, spec)
        except Exception as exc:  # noqa: BLE001
            error("{}: {}\n{}".format(spec["name"], exc, traceback.format_exc()))
            res = False
        if res is None:
            continue
        attempted += 1
        if res:
            made += 1
        else:
            error("{} failed".format(spec["name"]))
    log("city kit material instances: {}/{} saved".format(made, attempted))

    # Street-level harbor materials: overrides for environment_city plus the city ground (apex_harbor_look.py).
    try:
        import importlib
        import sys
        import apex_harbor_look
        importlib.reload(apex_harbor_look)
        n_err = apex_harbor_look.main(ctx, awm, sys.modules[__name__])
        if n_err:
            error("apex_harbor_look: {} errors".format(n_err))
    except Exception as exc:  # noqa: BLE001
        error("apex_harbor_look: {}\n{}".format(exc, traceback.format_exc()))

    for group, slot in TWO_SIDED_SLOTS:
        name = awm.slot_mi_name(slot, group)
        try:
            set_mi_two_sided(name)
        except Exception as exc:  # noqa: BLE001
            warn("{}: two-sided override failed ({})".format(name, exc))

    try:
        unbound = coverage(ctx)
        log("coverage total: {} unbound slot uses in {}".format(unbound, ", ".join(CHECK_GROUPS)))
    except Exception as exc:  # noqa: BLE001
        warn("coverage report failed: {}".format(exc))
    log("done: {} errors, {} warnings".format(len(ERRORS), len(WARNINGS)))
    return len(ERRORS)


if __name__ == "__main__":
    # Standalone (-run=pythonscript -script=<this file>).
    rc = main()
    if rc:
        unreal.log_error("APEX_CITY_KIT: FAILED ({} errors)".format(rc))
        raise RuntimeError("apex_city_kit_materials failed with {} errors".format(rc))
    unreal.log("APEX_CITY_KIT: OK")
