"""NITRO RIFT harbor look: street-level materials for Neon Harbor (called by apex_city_kit_materials.main()).

Group overrides on top of apex_world_materials: the registry and apex_bind_slots.py look up MI_W_<group>__<slot> before
MI_W_<slot>, so an MI named MI_W_environment_city__M_ShopWall wins over MI_W_ShopWall without touching the older script.

  M_Apex_CityWindows      city towers: every lit window shows a parallax room (T_Env_Interior_E) tinted by the atlas
                          colour, with its own brightness; some dark panes get a dim room; walls vary per building.
  M_Apex_CityNeon         M_Apex_Neon's job for the M_Neon_* slots of environment_city, plus the shopfront blade box:
                          instances with custom data 4 = 7 (FApexCityGenerator::PlaceShopModule) get a lit word instead
                          of a blank glowing slab.
  M_Apex_ShopRooms        the shopfront back wall: two rooms per shop from the 512 px interior atlas (the old 4x1 atlas
                          is 58 px per metre), a dark bulkhead above.
  M_Apex_HarborGround     the city floor: wet asphalt, paving, bay lines and puddles in world space (replaces the grid).

  Surfaces: textured shop walls and frames, darker wet sidewalk and curb.

Safe to re-run. Standalone: -run=pythonscript -script=<this file>.
"""

import traceback

import unreal

PREFIX = "[apex_harbor]"
EAL = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
CITY = "environment_city"

KIT = None   # apex_city_kit_materials
AWM = None   # apex_world_materials
ERRORS = []


def log(msg):
    unreal.log("{} {}".format(PREFIX, msg))


def error(msg):
    ERRORS.append(msg)
    unreal.log_error("{} ERROR: {}".format(PREFIX, msg))


# ----------------------------------------------------------------------------------------- HLSL

# Atlas (apex_world_materials WIN_*): 16 bays across U and 16 floors along V, about 3.5 m a cell.
CITY_WIN_HLSL = r"""
float2 g = UVo * 16.0;
float2 cell = floor(g);
float2 f = g - cell;
float seed = Rnd * 437.585;
float h = frac(sin(dot(cell, float2(12.9898, 78.233)) + seed) * 43758.5453);
float h2 = frac(h * 7.31 + 0.17);
float h3 = frac(h * 31.7 + 0.43);

// Interior mapping: one room per cell (same convention as M_Apex_FacadeInterior).
float3 V = Vt;
V.z = -V.z;
float3 l = float3(V.xy, max(V.z, 1e-3));
float2 s = step(0.0, l.xy);
float2 t2 = (s - f) / (l.xy + (s * 2.0 - 1.0) * 1e-5);
float t = min(min(t2.x, t2.y), 1.0 / l.z);
float3 hit = float3(f + l.xy * t, l.z * t);
float k = 1.0 / (1.0 + hit.z);
float2 inner = clamp(0.5 + (hit.xy - 0.5) * k, 0.01, 0.99);
// Rooms of the 4x4 atlas that read as a lit flat, office or bar.
float pick = floor(h2 * 8.0);
float2 room = pick < 1.0 ? float2(0.0, 0.0) : (pick < 2.0 ? float2(1.0, 0.0) : (pick < 3.0 ? float2(2.0, 0.0) : (pick < 4.0 ? float2(3.0, 0.0)
	: (pick < 5.0 ? float2(1.0, 1.0) : (pick < 6.0 ? float2(1.0, 2.0) : (pick < 7.0 ? float2(0.0, 3.0) : float2(3.0, 3.0)))))));
float3 r = Rooms.SampleGrad(RoomsSampler, (room + inner) / 4.0, ddx(UVo) * 4.0, ddy(UVo) * 4.0).rgb;

float glass = 1.0 - smoothstep(0.1, 0.2, ORM.g);
float lum = dot(E.rgb, float3(0.3, 0.59, 0.11));
float keep = step(h, saturate(LitFraction / 0.3));
float level = lerp(0.35, 1.5, h3 * h3);
// The atlas colour is the lamp colour, the room gives it depth: brighter near the ceiling, furniture and walls inside.
float rl = dot(r, float3(0.35, 0.5, 0.15));
float3 lit = E.rgb * (RoomBase + RoomGain * (0.55 * rl + 0.45 * r)) * level * keep;
// Dark panes: some rooms with only a lamp or a screen on.
float dim = (1.0 - step(0.02, lum)) * glass * step(h2, saturate(LitFraction * DarkRooms));
lit += r * lerp(float3(1.0, 0.72, 0.42), float3(0.45, 0.7, 1.0), step(0.6, h3)) * dim * 0.22 * (0.4 + h);
// Air perspective: towers past half a kilometre sink into a violet haze, so the near blocks stand out from the skyline.
float dist = length(WP - Cam);
float far = saturate((dist - 45000.0) / 130000.0);
lit = lerp(lit, dot(lit, float3(0.33, 0.33, 0.34)) * float3(0.62, 0.42, 1.0), far * 0.55) * lerp(1.0, 0.45, far);
return lit * float3(I0, I1, I2) * Strength * I3;
"""
CITY_WIN_BASE_HLSL = r"""
// Walls and mullions differ from building to building; the glass stays dark.
float glass = 1.0 - smoothstep(0.1, 0.2, ORM.g);
float a = frac(Rnd * 5.17 + 0.31);
float3 tone = a < 0.35 ? float3(1.0, 0.98, 1.05) : (a < 0.6 ? float3(1.45, 1.25, 1.1) : (a < 0.8 ? float3(0.75, 0.95, 1.2) : float3(1.7, 1.65, 1.7)));
return BC.rgb * lerp(tone, float3(0.6, 0.7, 0.85), glass);
"""

# M_Apex_Neon's blinking and flicker, and the shopfront blade box (local X 954..986, Y 19..121, Z 479..761 cm).
CITY_NEON_HLSL = r"""
float3 t = float3(I0, I1, I2);
float fl = 1.0;
if (Rnd > 1.0 - FlickerChance)
{
	float tt = floor(Time * 13.0 + Rnd * 97.0);
	float h = frac(sin(tt * 12.9898 + Rnd * 78.233) * 43758.5453);
	fl = (h < 0.3) ? 0.12 : 1.0;
}
float resp = 1.0 + NeonResponse * NeonPulse;
float3 tube = Color * Strength * t * I3 * fl * resp;
if (Var > 6.5 && LP.x > 950.0 && LP.x < 990.0 && LP.y > 17.0 && LP.y < 123.0 && LP.z > 476.0 && LP.z < 764.0)
{
	// Two 4 cm plates (X 954..958 and 982..986) on a box: outward faces look along -X at 954 and +X at 986.
	float side = LP.x > 970.0 ? 1.0 : -1.0;
	float y = (LP.y - 19.0) / 102.0;
	float u = side > 0.0 ? 1.0 - y : y;
	float v = (761.0 - LP.z) / 282.0;
	bool face = LP.x > 985.0 || LP.x < 955.0;
	float2 e = min(float2(u * 102.0, v * 282.0), float2((1.0 - u) * 102.0, (1.0 - v) * 282.0));
	if (!face || min(e.x, e.y) < 5.0) { return tube; }
	// Word cells: 8 columns in atlas v 0.5..0.75, each 1:4.
	float2 w = float2((u * 102.0 - 16.0) / 70.0, v);
	float k = floor(frac(Rnd * 9.37 + Phase) * 8.0);
	float inside = step(0.0, w.x) * step(w.x, 1.0);
	float2 auv = float2((k + clamp(w.x, 0.02, 0.98)) / 8.0, 0.5 + clamp(w.y, 0.005, 0.995) * 0.25);
	float2 dx = float2(ddx(u) * 102.0 / 70.0 / 8.0, ddx(v) * 0.25);
	float2 dy = float2(ddy(u) * 102.0 / 70.0 / 8.0, ddy(v) * 0.25);
	float3 word = Words.SampleGrad(WordsSampler, auv, dx, dy).rgb * inside;
	return word * WordStrength * fl * resp + Color * 0.12;
}
return tube;
"""

SHOP_ROOM_HLSL = r"""
// UV.x covers one quarter per shop, UV.y the full 6 m height (0 = ceiling). Two 4.4 m rooms side by side.
float s = saturate(frac(UV.x * 4.0 + 0.0001)) * 2.0;
float side = min(floor(s), 1.0);
float x = s - side;
float hgt = (1.0 - UV.y) * 6.0 / 4.4;
float h = frac(sin(Rnd * 91.7 + side * 17.3 + Phase * 7.1) * 43758.5453);
float pick = floor(h * 6.0);
float2 room = pick < 1.0 ? float2(0.0, 3.0) : (pick < 2.0 ? float2(1.0, 3.0) : (pick < 3.0 ? float2(2.0, 3.0) : (pick < 4.0 ? float2(3.0, 3.0)
	: (pick < 5.0 ? float2(1.0, 1.0) : float2(0.0, 2.0)))));
float3 c;
if (hgt < 1.0)
{
	float2 q = float2(clamp(x, 0.01, 0.99), clamp(1.0 - hgt, 0.01, 0.99));
	float2 dx = float2(ddx(UV.x) * 8.0, ddx(UV.y) * 1.364) / 4.0;
	float2 dy = float2(ddy(UV.x) * 8.0, ddy(UV.y) * 1.364) / 4.0;
	c = Rooms.SampleGrad(RoomsSampler, (room + q) / 4.0, dx, dy).rgb;
}
else
{
	c = lerp(float3(0.35, 0.3, 0.26), float3(0.02, 0.02, 0.03), smoothstep(1.0, 1.12, hgt));
}
c *= smoothstep(0.0, 0.02, min(x, 1.0 - x));
return c * Strength * I3;
"""

GROUND_TERMS_HLSL = r"""
// x = puddle, y = paint, z = zone (0 asphalt, 1 paving), w = macro variation -0.5..0.5
float2 p = WP.xy;
float2 q = p / 1700.0;
float2 i = floor(q); float2 f = frac(q); f = f * f * (3.0 - 2.0 * f);
float n0 = lerp(lerp(frac(sin(dot(i, float2(127.1, 311.7))) * 43758.5453), frac(sin(dot(i + float2(1, 0), float2(127.1, 311.7))) * 43758.5453), f.x),
	lerp(frac(sin(dot(i + float2(0, 1), float2(127.1, 311.7))) * 43758.5453), frac(sin(dot(i + float2(1, 1), float2(127.1, 311.7))) * 43758.5453), f.x), f.y);
q = p / 520.0 + 17.3;
i = floor(q); f = frac(q); f = f * f * (3.0 - 2.0 * f);
float n1 = lerp(lerp(frac(sin(dot(i, float2(127.1, 311.7))) * 43758.5453), frac(sin(dot(i + float2(1, 0), float2(127.1, 311.7))) * 43758.5453), f.x),
	lerp(frac(sin(dot(i + float2(0, 1), float2(127.1, 311.7))) * 43758.5453), frac(sin(dot(i + float2(1, 1), float2(127.1, 311.7))) * 43758.5453), f.x), f.y);
float puddle = smoothstep(0.46, 0.66, n0 * 0.65 + n1 * 0.35) * saturate(Wet * 1.4);
// 72 m blocks: plain asphalt, bay lines or paving.
float2 blk = floor(p / 7200.0);
float h = frac(sin(dot(blk, float2(41.3, 289.1))) * 43758.5453);
float zone = step(0.72, h);
float2 b = p - blk * 7200.0;
float aa = max(length(ddx(p)), length(ddy(p)));
float w = 6.0 + aa * 0.5;
float keep = saturate(12.0 / (12.0 + aa));
float paint = 0.0;
if (h > 0.25 && h < 0.72)
{
	// Rows of 5 m bays either side of a 6.5 m aisle, 2.7 m apart.
	float row = fmod(b.y, 1800.0);
	float inBay = step(row, 500.0) + step(1150.0, row) * step(row, 1650.0);
	float bay = abs(fmod(b.x, 270.0) - 135.0);
	paint = inBay * (1.0 - smoothstep(w * 0.5, w * 0.5 + aa + 1.0, 135.0 - bay)) * step(300.0, b.x) * step(b.x, 6900.0);
}
paint *= keep * (0.55 + 0.45 * n1);
return float4(puddle, paint, zone, n0 - 0.5);
"""


# ----------------------------------------------------------------------------------------- masters

def tangent_view(w):
    cv = w.g.expr(unreal.MaterialExpressionCameraVectorWS, *w.pos(7))
    neg = w.custom("IntoWall", "return -CamVec;", [("CamVec", cv)], 3, col=6)
    xf = w.g.expr(unreal.MaterialExpressionTransform, *w.pos(6))
    AWM.S.set_prop(xf, "transform_source_type",
                   AWM.S.enum_value(unreal.MaterialVectorCoordTransformSource, "TRANSFORMSOURCE_WORLD"))
    AWM.S.set_prop(xf, "transform_type", AWM.S.enum_value(unreal.MaterialVectorCoordTransform, "TRANSFORM_TANGENT"))
    w.link_any(neg, xf, ("", "Input"))
    return xf


BLACK = "/Engine/EngineResources/Black.Black"


def build_city_windows(ctx, mat, w):
    AWM.configure_world(mat, shading="lit", nanite=True)
    uvo = w.custom("WindowUV", AWM.WIN_UV_HLSL, [("UV", w.uv(0)), ("Var", w.cd(AWM.CD_VARIANT))], 2, col=5)
    bc = w.tex("WindowsBC", ("T_Env_Windows_BC",), uvo, (0.05, 0.06, 0.08, 1.0))
    nrm = w.tex("WindowsN", ("T_Env_Windows_N",), uvo, (0.0, 0.0, 1.0, 1.0))
    orm = w.tex("WindowsORM", ("T_Env_Windows_ORM",), uvo, (1.0, 0.3, 0.3, 1.0))
    e = w.tex("WindowsE", ("T_Env_Windows_E",), uvo, (0.0, 0.0, 0.0, 0.0))
    w.out(w.custom("WindowBase", CITY_WIN_BASE_HLSL, [("BC", bc), ("ORM", orm), ("Rnd", w.rnd())], 3), "MP_BASE_COLOR")
    w.out(w.custom("WindowRoughness", "return saturate(ORM.g * Roughness);",
                   [("ORM", orm), ("Roughness", w.scalar("Roughness", 1.0))], 1), "MP_ROUGHNESS")
    w.out(w.custom("WindowMetallic", "return ORM.b;", [("ORM", orm)], 1), "MP_METALLIC")
    w.out(w.custom("WindowAO", "return ORM.r;", [("ORM", orm)], 1), "MP_AMBIENT_OCCLUSION")
    w.out(w.custom("WindowNormal", "return N.xyz;", [("N", nrm)], 3), "MP_NORMAL")
    w.out(w.custom("WindowEmissive", CITY_WIN_HLSL,
                   [("E", e), ("ORM", orm), ("UVo", uvo), ("Vt", tangent_view(w)), ("Rnd", w.rnd()),
                    ("Rooms", KIT.tex_object(w, "Rooms", ("T_Env_Interior_E",), BLACK)),
                    ("LitFraction", w.cd(AWM.CD_LIT)), ("WP", w.wp()), ("Cam", w.cam()),
                    ("RoomBase", w.scalar("RoomBase", 0.22)), ("RoomGain", w.scalar("RoomGain", 2.0)),
                    ("DarkRooms", w.scalar("DarkRooms", 1.1)),
                    ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)), ("I3", w.cd(3)),
                    ("Strength", w.scalar("EmissiveStrength", 8.0))], 3, col=1), "MP_EMISSIVE_COLOR")


def build_city_neon(ctx, mat, w):
    AWM.configure_world(mat, shading="unlit", nanite=True)
    w.out(w.custom("CityNeonEmissive", CITY_NEON_HLSL,
                   [("Color", w.vector("Color", AWM.CYAN)), ("Strength", w.scalar("EmissiveStrength", 25.0)),
                    ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)), ("I3", w.cd(3)),
                    ("Var", w.cd(AWM.CD_VARIANT)), ("Phase", w.cd(AWM.CD_PHASE)), ("Rnd", w.rnd()), ("Time", w.time()),
                    ("LP", KIT.local_position(w)),
                    ("Words", KIT.tex_object(w, "Words", ("T_Env_FacadeNeon_E",), BLACK)),
                    ("WordStrength", w.scalar("WordStrength", 9.0)),
                    ("FlickerChance", w.scalar("FlickerChance", 0.0)),
                    ("NeonResponse", w.scalar("NeonResponse", 0.15)), ("NeonPulse", w.mpc("NeonPulse"))], 3, col=1),
          "MP_EMISSIVE_COLOR")


def build_shop_rooms(ctx, mat, w):
    AWM.configure_world(mat, shading="unlit", nanite=True)
    w.out(w.custom("ShopRooms", SHOP_ROOM_HLSL,
                   [("UV", w.uv(0)), ("Rnd", w.rnd()), ("Phase", w.cd(AWM.CD_PHASE)),
                    ("Rooms", KIT.tex_object(w, "Rooms", ("T_Env_Interior_E",), BLACK)),
                    ("Strength", w.scalar("EmissiveStrength", 5.0)), ("I3", w.cd(3))], 3, col=1), "MP_EMISSIVE_COLOR")


def build_harbor_ground(ctx, mat, w):
    AWM.configure_world(mat, shading="lit", nanite=False)
    uv1 = w.custom("AsphaltUV", "return WP.xy / Size;", [("WP", w.wp()), ("Size", w.scalar("AsphaltSize", 600.0))], 2, col=5)
    uv2 = w.custom("PavingUV", "return WP.xy / Size;", [("WP", w.wp()), ("Size", w.scalar("PavingSize", 500.0))], 2, col=5)
    a = w.tex("AsphaltBC", ("T_SP_Asphalt_BC", "T_RoadAsphalt_BC"), uv1, (0.05, 0.05, 0.06, 1.0))
    an = w.tex("AsphaltN", ("T_SP_Asphalt_N", "T_RoadAsphalt_N"), uv1, (0.0, 0.0, 1.0, 1.0))
    ao = w.tex("AsphaltORM", ("T_SP_Asphalt_ORM", "T_RoadAsphalt_ORM"), uv1, (1.0, 0.8, 0.0, 1.0))
    b = w.tex("PavingBC", ("T_Env_Sidewalk_BC",), uv2, (0.1, 0.1, 0.11, 1.0))
    bn = w.tex("PavingN", ("T_Env_Sidewalk_N",), uv2, (0.0, 0.0, 1.0, 1.0))
    bo = w.tex("PavingORM", ("T_Env_Sidewalk_ORM",), uv2, (1.0, 0.8, 0.0, 1.0))
    t = w.custom("GroundTerms", GROUND_TERMS_HLSL, [("WP", w.wp()), ("Wet", w.mpc("Wetness"))], 4, col=3)
    w.out(w.custom("GroundBase",
                   "float3 c = lerp(A.rgb * AsphaltTint, B.rgb * PavingTint, T.z) * (1.0 + T.w * 0.7);\n"
                   "c = lerp(c, PaintColor, T.y);\nreturn c * lerp(1.0, 0.45, T.x) * lerp(1.0, 0.75, Wet);",
                   [("A", a), ("B", b), ("T", t), ("Wet", w.mpc("Wetness")),
                    ("AsphaltTint", w.scalar("AsphaltTint", 0.45)), ("PavingTint", w.scalar("PavingTint", 0.35)),
                    ("PaintColor", w.vector("PaintColor", (0.24, 0.24, 0.25)))], 3), "MP_BASE_COLOR")
    w.out(w.custom("GroundRough",
                   "float r = lerp(A.g, B.g, T.z);\nr = lerp(r, 0.36, saturate(Wet) * 0.6);\nreturn lerp(r, 0.06, T.x);",
                   [("A", ao), ("B", bo), ("T", t), ("Wet", w.mpc("Wetness"))], 1), "MP_ROUGHNESS")
    w.out(w.custom("GroundNormal", "return normalize(lerp(lerp(A.xyz, B.xyz, T.z), float3(0.0, 0.0, 1.0), T.x * 0.95));",
                   [("A", an), ("B", bn), ("T", t)], 3), "MP_NORMAL")
    w.out(w.const(0.0, col=1), "MP_METALLIC")
    w.out(w.scalar("Specular", 0.5), "MP_SPECULAR")


MASTERS = (
    ("M_Apex_CityWindows", build_city_windows),
    ("M_Apex_CityNeon", build_city_neon),
    ("M_Apex_ShopRooms", build_shop_rooms),
    ("M_Apex_HarborGround", build_harbor_ground),
)


# ----------------------------------------------------------------------------------------- instances

def specs():
    n = AWM.slot_mi_name
    lin = AWM.lin
    k = KIT.ksurf
    conc = {"bc": "T_SP_Concrete_BC", "n": "T_SP_Concrete_N", "orm": "T_SP_Concrete_ORM"}
    walk = {"bc": "T_Env_Sidewalk_BC", "n": "T_Env_Sidewalk_N", "orm": "T_Env_Sidewalk_ORM"}

    def cneon(slot, color, strength, flicker=0.03):
        return AWM.mi(n(slot, CITY), "M_Apex_CityNeon", {"EmissiveStrength": strength, "FlickerChance": flicker},
                      {"Color": color}, None, None, CITY)

    return [
        AWM.mi(n("M_Bld_Windows", CITY), "M_Apex_CityWindows", {"EmissiveStrength": 8.0}, None,
               {"Rooms": "T_Env_Interior_E"}, None, CITY),
        cneon("M_Neon_Cyan", AWM.CYAN, 25.0),
        cneon("M_Neon_Magenta", AWM.MAGENTA, 25.0),
        cneon("M_Neon_Violet", AWM.VIOLET, 30.0),
        cneon("M_Neon_Amber", AWM.AMBER, 20.0),
        AWM.mi(n("M_ShopInterior", CITY), "M_Apex_ShopRooms", {"EmissiveStrength": 5.0}, None, None, None, CITY),
        # Shopfronts: box-projected UVs, 1 UV = 4 m.
        k(n("M_ShopWall", CITY), CITY, color=(0.3, 0.28, 0.36), rough=0.9, wet=0.8, streak=0.5, macro=0.35, grime=0.5,
          grime_h=160.0, uv=1.0, **conc),
        k(n("M_Bld_Frame", CITY), CITY, color=(0.22, 0.25, 0.36), rough=0.75, metal=0.35, wet=0.8, streak=0.4, macro=0.3,
          uv=1.0, nscale=1.0, **conc),
        # The lit sidewalk patches clipped to white: wet stone at night is dark and glossy.
        k(n("M_Sidewalk", CITY), CITY, color=(0.42, 0.43, 0.5), rough=1.0, wet=0.9, macro=0.3, **walk),
        k(n("M_Curb", CITY), CITY, color=(0.5, 0.5, 0.55), rough=1.0, wet=0.8, macro=0.2,
          bc=AWM.CONC[0], n=AWM.CONC[1], orm=AWM.CONC[2]),
        AWM.mi("MI_W_HarborGround", "M_Apex_HarborGround", None, None, None, None, CITY),
    ]


def main(ctx, awm, kit):
    """ctx: apex_world_materials.Ctx with the kit masters registered. Returns the number of errors."""
    global AWM, KIT
    AWM, KIT = awm, kit
    del ERRORS[:]
    if not ctx.imported.has_group(CITY):
        log("environment_city not imported; nothing to do")
        return 0
    for name, builder in MASTERS:
        try:
            if not awm.build_master(ctx, name, builder):
                error("{} did not build cleanly".format(name))
        except Exception as exc:  # noqa: BLE001
            error("{}: {}\n{}".format(name, exc, traceback.format_exc()))
    made = 0
    todo = specs()
    for spec in todo:
        try:
            if awm.build_mi(ctx, spec):
                made += 1
            else:
                error("{} failed".format(spec["name"]))
        except Exception as exc:  # noqa: BLE001
            error("{}: {}\n{}".format(spec["name"], exc, traceback.format_exc()))
    log("harbor material instances: {}/{} saved, {} errors".format(made, len(todo), len(ERRORS)))
    return len(ERRORS)
