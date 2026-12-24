"""NITRO RIFT harbor look: street-level materials for Neon Harbor (called by apex_city_kit_materials.main()).

Group overrides on top of apex_world_materials: the registry and apex_bind_slots.py look up MI_W_<group>__<slot> before
MI_W_<slot>, so an MI named MI_W_environment_city__M_ShopWall wins over MI_W_ShopWall without touching the older script.

  M_Apex_CityWindows      city towers: most windows dark; lit whole floors, suites and flats in one tone per building, with
                          parallax rooms (T_Env_Interior_E), curtains and blinds close by and averages far away.
  M_Apex_CityNeon         M_Apex_Neon's job for the M_Neon_* slots of environment_city, plus the shopfront blade box:
                          instances with custom data 4 = 7 (FApexCityGenerator::PlaceShopModule) get a lit word instead
                          of a blank glowing slab.
  M_Apex_ShopRooms        the shopfront back wall: two rooms per shop out of sixteen (T_City_ShopRooms_E, rendered by
                          Game/SourceArt/HarborShops/build_rooms.py), a dark bulkhead above.
  M_Apex_FacadeWords      the facade kit's neon, with 32 vertical words instead of eight.
  M_Apex_HarborGround     the city floor: wet asphalt, paving, bay lines and puddles in world space (replaces the grid).

  M_Apex_TreeLeaf         the street trees' leaf cards (Game/SourceArt/StreetTrees): vertex colour carries how much light
                          reaches each card, so the inside of a crown stays dark and only the rim catches a lamp; light
                          passes through leaves; mips keep the leaf coverage, so far crowns do not thin out.

  Surfaces: textured shop walls and frames, darker wet sidewalk and curb.

Safe to re-run. Standalone: -run=pythonscript -script=<this file>.
"""

import os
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

# Atlas (apex_world_materials WIN_*): 16 bays across U and 16 floors along V, 3.5 m a cell; four facade styles of four bays
# (0 office, 1 curtain wall, 2 flats, 3 ribbon windows). Only its walls, frames and window shapes are used: which rooms are lit is
# decided here, per building, floor, office and room, because the painted atlas gave every tower the same confetti.
CITY_WIN_HLSL = r"""
float2 g = UVo * 16.0;
float2 cell = floor(g);
float2 f = g - cell;
float2 gx = ddx(UVo) * 16.0, gy = ddy(UVo) * 16.0;
float fp = sqrt(max(dot(gx, gx), dot(gy, gy)));      // cells per pixel
float glass = 1.0 - smoothstep(0.1, 0.2, ORM.g);
float style = floor(frac(UVo.x) * 4.0);
bool home = style > 1.5 && style < 2.5;

// Where the 14 m wall segment under this pixel starts (local space): the atlas repeats on every segment, the lights must not.
float3 px = ddx(LP), py = ddy(LP);
float det = gx.x * gy.y - gy.x * gx.y;
float2 perCell = abs(det) > 1e-12 ? (px.xy * gy.y - py.xy * gx.y) / det : float2(0.0, 0.0);
float2 seg = floor((LP.xy - perCell * (g.x - style * 4.0 - 16.0 * floor(UVo.x))) / 310.0 + 0.37);
float zc = LP.z + (f.y - 0.5) * 350.0;
float fl = floor(zc / 350.0 + 0.25);
float seed = Rnd * 437.585;
#define H(a, b, c) frac(sin(dot(float3(a, b, c), float3(12.9898, 78.233, 37.719)) + seed) * 43758.5453)
float hf = H(fl, 1.7, 0.0);                          // floor
float hs = H(seg.x, seg.y, fl);                      // office: one segment of one floor
float hr = H(seg.x + cell.x * 7.0, seg.y, fl + 0.5); // room
float h2 = frac(hr * 57.31 + 0.17);
float h3 = frac(hr * 191.7 + 0.43);

// Offices: a few whole floors stay on, a few suites, hardly any single room. Flats: single rooms, fewer the higher up.
float pFloor = home ? 0.0 : Lit * 0.30;
float pSuite = home ? 0.0 : Lit * 0.22;
float pRoom = home ? Lit * 0.72 : Lit * 0.10;
pRoom *= lerp(1.35, 0.75, saturate(LP.z / 12000.0));
float whole = step(hf, pFloor);
float on = max(max(whole * step(hs, 0.80), step(hs, pSuite) * step(hr, 0.85)), step(hr, pRoom));
// Windows shrink to a pixel at about a kilometre: first the rooms, then the floors go over to their average.
float avgRest = saturate(pSuite * 0.85 + pRoom);
float avgFloor = lerp(avgRest, 0.82, whole);
float avgAll = lerp(avgRest, 0.82, pFloor);

float level = whole > 0.5 ? 0.45 + 0.25 * h2 : lerp(0.25, 1.15, h2 * h2);
// Building tone (custom data tint), a little warmer or cooler from room to room; one lit flat in eight is a television.
float3 tone = float3(I0, I1, I2);
float3 rt = tone * lerp(float3(1.06, 0.97, 0.86), float3(0.95, 1.0, 1.08), h3);
float3 room = float3(0.30, 0.28, 0.26);
float3 fine = rt * room;
[branch] if (on > 0.5 && fp < 0.15)
{
	// Interior mapping: one room per cell (same convention as M_Apex_FacadeInterior).
	float3 l = float3(Vt.xy, max(-Vt.z, 1e-3));
	float2 s = step(0.0, l.xy);
	float2 t2 = (s - f) / (l.xy + (s * 2.0 - 1.0) * 1e-5);
	float t = min(min(t2.x, t2.y), 1.0 / l.z);
	float3 hit = float3(f + l.xy * t, l.z * t);
	float2 inner = clamp(0.5 + (hit.xy - 0.5) / (1.0 + hit.z), 0.01, 0.99);
	float pick = floor(h3 * 4.0);
	float2 at = home ? (pick < 1.0 ? float2(0.0, 0.0) : (pick < 2.0 ? float2(1.0, 0.0) : (pick < 3.0 ? float2(1.0, 1.0) : float2(3.0, 3.0))))
		: (pick < 2.0 ? float2(2.0, 0.0) : (pick < 3.0 ? float2(3.0, 0.0) : float2(1.0, 2.0)));
	room = Rooms.SampleGrad(RoomsSampler, (at + inner) / 4.0, gx / 4.0, gy / 4.0).rgb;
	float rl = dot(room, float3(0.35, 0.5, 0.15));
	fine = rt * (0.7 * rl + 0.3 * room) * 1.5;
	// Curtains and blinds: over half the flats are a lit cloth, many offices have the blind part way down.
	float cloth = 0.30 + 0.07 * sin(f.x * 75.0 + h3 * 9.0) - 0.10 * abs(f.x - 0.5);
	if (home) { if (h2 < 0.58) { fine = rt * cloth * lerp(0.75, 1.0, f.y); } }
	else if (f.y < h2 * 0.75) { fine = rt * (0.12 + 0.03 * sin(f.y * 160.0)); }
}
if (home && h3 > 0.88) { fine = float3(0.30, 0.48, 1.0) * 0.12; }

float w1 = saturate((0.55 - fp) / 0.30);   // rooms
float w2 = saturate((1.10 - fp) / 0.45);   // floors
float3 lit = lerp(tone * 0.12 * lerp(avgAll, avgFloor, w2), fine * (on * level), w1) * lerp(0.45, glass, saturate((0.8 - fp) * 3.0));

// Air perspective, on top of the fog: the far towers keep their silhouette and lose their sparkle.
float dist = length(WP - Cam);
lit *= lerp(1.0, 0.45, saturate((dist - 40000.0) / 120000.0));
lit *= Strength * I3;

// The street's light on the foot of the wall: sodium pools that die out within three floors.
float pool = 0.45 + 0.55 * sin(LP.x * 0.0031 + seed) * sin(LP.y * 0.0027 + seed * 1.7);
lit += (0.02 + dot(BC.rgb, float3(0.3, 0.4, 0.3))) * StreetColor * (exp(-max(LP.z, 0.0) / 700.0) * pool * (1.0 - glass * 0.85));
return lit;
"""
CITY_WIN_BASE_HLSL = r"""
// Walls and mullions differ from building to building; the glass stays dark (the atlas has its lit windows painted in).
float glass = 1.0 - smoothstep(0.1, 0.2, ORM.g);
float a = frac(Rnd * 5.17 + 0.31);
float3 tone = a < 0.35 ? float3(1.05, 1.0, 0.98) : (a < 0.6 ? float3(1.5, 1.32, 1.12) : (a < 0.8 ? float3(0.85, 0.95, 1.05) : float3(1.7, 1.68, 1.62)));
float3 wall = lerp(dot(BC.rgb, float3(0.3, 0.59, 0.11)), BC.rgb, 0.45) * tone;
return lerp(wall, float3(0.010, 0.013, 0.018), glass);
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
// Above the street the neon is the exception: most towers have their crown and edge tubes off, some use plain white
// architectural light, one in five keeps its colour. (Bld = custom data 7, set on buildings only.)
if (Bld > 0.5 && LP.z > 1300.0)
{
	float a = frac(Rnd * 13.73 + 0.21);
	tube = a < 0.52 ? float3(0.006, 0.006, 0.007) : (a < 0.80 ? float3(1.0, 0.80, 0.56) * (0.10 * Strength * I3) : tube * 0.6);
}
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
	// Word cells: 8 x 4, each 1:4 (SourceArt/HarborShops/build_words.py).
	float2 w = float2((u * 102.0 - 16.0) / 70.0, v);
	float k = floor(frac(Rnd * 9.37 + Phase * 3.1) * 32.0);
	float inside = step(0.0, w.x) * step(w.x, 1.0);
	float2 auv = float2((fmod(k, 8.0) + clamp(w.x, 0.02, 0.98)) / 8.0, (floor(k / 8.0) + clamp(w.y, 0.005, 0.995)) * 0.25);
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
// Sixteen shops (SourceArt/HarborShops/build_rooms.py); the second room of a front is never the first one's twin.
float pick = floor(h * 16.0);
float other = floor(frac(sin(Rnd * 91.7 + Phase * 7.1) * 43758.5453) * 16.0);
if (side > 0.5 && pick == other) { pick = fmod(pick + 5.0, 16.0); }
float2 room = float2(fmod(pick, 4.0), floor(pick / 4.0));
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
	c = lerp(float3(0.10, 0.09, 0.08), float3(0.012, 0.012, 0.018), smoothstep(1.0, 1.12, hgt));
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
    w.out(w.custom("WindowBase", CITY_WIN_BASE_HLSL, [("BC", bc), ("ORM", orm), ("Rnd", KIT.inst_rnd(w))], 3), "MP_BASE_COLOR")
    w.out(w.custom("WindowRoughness", "return saturate(ORM.g * Roughness);",
                   [("ORM", orm), ("Roughness", w.scalar("Roughness", 1.0))], 1), "MP_ROUGHNESS")
    w.out(w.custom("WindowMetallic", "return ORM.b;", [("ORM", orm)], 1), "MP_METALLIC")
    w.out(w.custom("WindowAO", "return ORM.r;", [("ORM", orm)], 1), "MP_AMBIENT_OCCLUSION")
    w.out(w.custom("WindowNormal", "return N.xyz;", [("N", nrm)], 3), "MP_NORMAL")
    w.out(w.custom("WindowEmissive", CITY_WIN_HLSL,
                   [("BC", bc), ("ORM", orm), ("UVo", uvo), ("Vt", tangent_view(w)), ("Rnd", KIT.inst_rnd(w)),
                    ("LP", KIT.local_position(w)),
                    ("Rooms", KIT.tex_object(w, "Rooms", ("T_Env_Interior_E",), BLACK)),
                    ("Lit", w.cd(AWM.CD_LIT)), ("WP", w.wp()), ("Cam", w.cam()),
                    ("StreetColor", w.vector("StreetColor", (3.6, 2.15, 1.15))),
                    ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)), ("I3", w.cd(3)),
                    ("Strength", w.scalar("EmissiveStrength", 8.0))], 3, col=1), "MP_EMISSIVE_COLOR")


def build_city_neon(ctx, mat, w):
    AWM.configure_world(mat, shading="unlit", nanite=True)
    w.out(w.custom("CityNeonEmissive", CITY_NEON_HLSL,
                   [("Color", w.vector("Color", AWM.CYAN)), ("Strength", w.scalar("EmissiveStrength", 25.0)),
                    ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)), ("I3", w.cd(3)),
                    ("Var", w.cd(AWM.CD_VARIANT)), ("Phase", w.cd(AWM.CD_PHASE)), ("Rnd", KIT.inst_rnd(w)), ("Time", w.time()), ("Bld", w.cd(AWM.CD_EXTRA)),
                    ("LP", KIT.local_position(w)),
                    ("Words", KIT.tex_object(w, "Words", ("T_City_BladeWords_E", "T_Env_FacadeNeon_E"), BLACK)),
                    ("WordStrength", w.scalar("WordStrength", 9.0)),
                    ("FlickerChance", w.scalar("FlickerChance", 0.0)),
                    ("NeonResponse", w.scalar("NeonResponse", 0.15)), ("NeonPulse", w.mpc("NeonPulse"))], 3, col=1),
          "MP_EMISSIVE_COLOR")


def build_shop_rooms(ctx, mat, w):
    AWM.configure_world(mat, shading="unlit", nanite=True)
    w.out(w.custom("ShopRooms", SHOP_ROOM_HLSL,
                   [("UV", w.uv(0)), ("Rnd", KIT.inst_rnd(w)), ("Phase", w.cd(AWM.CD_PHASE)),
                    ("Rooms", KIT.tex_object(w, "Rooms", ("T_City_ShopRooms_E", "T_Env_Interior_E"), BLACK)),
                    ("Strength", w.scalar("EmissiveStrength", 5.0)), ("I3", w.cd(3))], 3, col=1), "MP_EMISSIVE_COLOR")


# The facade kit's neon atlas has eight vertical words for the whole city. Vertical words come from the 32-word atlas
# instead; everything else (colour bars, horizontal signs) stays with apex_world_materials' version.
FAC_WORDS_HLSL = r"""
float k = floor(((Var < 1.0) ? Var * 16.0 : Var) + 0.5);
float2 dx = ddx(UV), dy = ddy(UV);
float3 c;
if (UV.y > 0.5 && UV.y < 0.75)
{
	float col = floor(frac(UV.x) * 8.0);
	float idx = fmod(col * 5.0 + k * 7.0 + floor(frac(Rnd * 5.17 + 0.13) * 32.0), 32.0);
	float2 f = float2(frac(UV.x * 8.0), (UV.y - 0.5) * 4.0);
	float2 auv = float2((fmod(idx, 8.0) + clamp(f.x, 0.01, 0.99)) / 8.0, (floor(idx / 8.0) + clamp(f.y, 0.004, 0.996)) * 0.25);
	c = Words.SampleGrad(WordsSampler, auv, dx, dy).rgb;
}
else
{
	float2 uv = UV;
	if (uv.y >= 0.75)
	{
		uv.x = frac(uv.x + fmod(k, 2.0) * 0.5);
		uv.y = 0.75 + frac((uv.y - 0.75) / 0.25 + fmod(floor(k / 2.0), 4.0) * 0.25) * 0.25;
	}
	c = Atlas.SampleGrad(AtlasSampler, uv, dx, dy).rgb;
}
return c * Strength * float3(I0, I1, I2) * I3 * (1.0 + NeonResponse * NeonPulse);
"""


def build_facade_words(ctx, mat, w):
    AWM.configure_world(mat, shading="unlit", nanite=True)
    w.out(w.custom("FacadeWords", FAC_WORDS_HLSL,
                   [("UV", w.uv(0)), ("Var", w.cd(AWM.CD_VARIANT)), ("Rnd", KIT.inst_rnd(w)),
                    ("Words", KIT.tex_object(w, "Words", ("T_City_BladeWords_E", "T_Env_FacadeNeon_E"), BLACK)),
                    ("Atlas", KIT.tex_object(w, "Atlas", ("T_Env_FacadeNeon_E",), BLACK)),
                    ("Strength", w.scalar("EmissiveStrength", 14.0)),
                    ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)), ("I3", w.cd(3)),
                    ("NeonResponse", w.scalar("NeonResponse", 0.15)), ("NeonPulse", w.mpc("NeonPulse"))], 3, col=1),
          "MP_EMISSIVE_COLOR")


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


# ----------------------------------------------------------------------------------------- street trees

STREET = "environment_street"
TREE_DIR = "/Game/NeonApex/Trees"
# name, compression, sRGB, alpha coverage, SourceArt folder, content folder
TREE_TEXTURES = (("T_Tree_Leaves_BC", "TC_BC7", True, 0.42, "StreetTrees", TREE_DIR),
                 ("T_Tree_Leaves_N", "TC_NORMALMAP", False, 0.0, "StreetTrees", TREE_DIR),
                 ("T_Tree_Bark_BC", "TC_BC7", True, 0.0, "StreetTrees", TREE_DIR),
                 ("T_Tree_Bark_N", "TC_NORMALMAP", False, 0.0, "StreetTrees", TREE_DIR))
SHOP_DIR = "/Game/NeonApex/Shops"
SHOP_TEXTURES = (("T_City_ShopRooms_E", "TC_BC7", True, 0.0, "HarborShops", SHOP_DIR),
                 ("T_City_BladeWords_E", "TC_BC7", True, 0.0, "HarborShops", SHOP_DIR),
                 ("T_City_Posters_E", "TC_BC7", True, 0.0, "HarborShops", SHOP_DIR),
                 ("T_City_SignLightbox_BC", "TC_BC7", True, 0.0, "HarborSigns", SHOP_DIR),
                 ("T_City_SignLightbox_E", "TC_BC7", True, 0.0, "HarborSigns", SHOP_DIR),
                 ("T_City_SetFacade_BC", "TC_BC7", True, 0.0, "HarborSigns", SHOP_DIR),
                 ("T_City_SetFacade_E", "TC_BC7", True, 0.0, "HarborSigns", SHOP_DIR),
                 ("T_City_TunnelLiner", "TC_BC7", True, 0.0, "HarborTunnel", SHOP_DIR))


def import_source_textures(ctx, textures):
    """Textures built in Game/SourceArt, handed to the material helpers by name."""
    root = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()), "SourceArt")
    ok = True
    for name, comp, srgb, coverage, folder, dest in textures:
        src = os.path.join(root, folder, name + ".png")
        path = "{}/{}".format(dest, name)
        disk = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir()),
                            path[len("/Game/"):] + ".uasset")
        tex = EAL.load_asset(path) if EAL.does_asset_exist(path) else None
        if os.path.isfile(src) and (tex is None or not os.path.isfile(disk) or os.path.getmtime(disk) < os.path.getmtime(src)):
            task = unreal.AssetImportTask()
            for k, v in (("filename", src), ("destination_path", dest), ("destination_name", name), ("automated", True),
                         ("replace_existing", True), ("save", True)):
                task.set_editor_property(k, v)
            unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
            tex = EAL.load_asset(path)
            if tex is not None:
                AWM.S.set_prop(tex, "compression_settings", AWM.S.enum_value(unreal.TextureCompressionSettings, comp))
                AWM.S.set_prop(tex, "srgb", srgb)
                if coverage:
                    AWM.S.set_prop(tex, "do_scale_mips_for_alpha_coverage", True, required=False)
                    AWM.S.set_prop(tex, "alpha_coverage_thresholds", unreal.Vector4(0.0, 0.0, 0.0, coverage), required=False)
                EAL.save_loaded_asset(tex, only_if_is_dirty=False)
        if tex is None:
            error("texture {} is missing (rebuild it in SourceArt/{})".format(name, folder))
            ok = False
            continue
        ctx.imported.cache[name] = tex
    return ok


def import_shop_textures(ctx, awm):
    global AWM
    AWM = awm
    return import_source_textures(ctx, SHOP_TEXTURES)


# VC.r = light reaching the card (0 deep inside the crown, 1 rim), VC.g = random per card.
TREE_BASE_HLSL = r"""
float k = lerp(Inside, 1.0, VC.r * VC.r) * lerp(0.6, 1.3, VC.g);
float3 c = BC.rgb * Color * k;
c *= lerp(float3(1.12, 1.0, 0.8), float3(0.9, 1.0, 1.1), frac(VC.g * 7.3));
return c;
"""


def build_tree_leaf(ctx, mat, w):
    AWM.configure_world(mat, blend="masked", shading="lit", two_sided=True, nanite=False)
    AWM.S.set_prop(mat, "shading_model", AWM.S.enum_value(unreal.MaterialShadingModel, "MSM_TWO_SIDED_FOLIAGE"))
    AWM.S.set_prop(mat, "opacity_mask_clip_value", 0.42, required=False)
    uv = w.uv(0)
    bc = w.tex("LeafBC", ("T_Tree_Leaves_BC",), uv, (0.05, 0.1, 0.02, 1.0))
    nrm = w.tex("LeafN", ("T_Tree_Leaves_N",), uv, (0.0, 0.0, 1.0, 1.0))
    vc = w.vcolor()
    base = w.custom("TreeBase", TREE_BASE_HLSL, [("BC", bc), ("VC", vc), ("Color", w.vector("Color", (0.095, 0.105, 0.072))),
                                                 ("Inside", w.scalar("Inside", 0.12))], 3, col=1)
    w.out(base, "MP_BASE_COLOR")
    w.out(w.custom("TreeMask", "return BC.a;", [("BC", bc)], 1, col=1), "MP_OPACITY_MASK")
    w.out(w.custom("TreeSSS", "return B * Tint * VC.r;", [("B", base), ("VC", vc), ("Tint", w.vector("Translucency", (0.30, 0.36, 0.10)))],
                   3, col=1), "MP_SUBSURFACE_COLOR")
    w.out(w.scalar("Roughness", 0.62), "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.10), "MP_SPECULAR")
    w.out(w.custom("TreeAO", "return lerp(0.25, 1.0, VC.r);", [("VC", vc)], 1, col=1), "MP_AMBIENT_OCCLUSION")
    # The normals are bent around the crown: undo the engine's back-face flip or half the cards go dark on the lit side.
    side = w.g.expr(unreal.MaterialExpressionTwoSidedSign, *w.pos(5))
    w.out(w.custom("TreeNormal", "return normalize(float3(N.xy * Strength, max(N.z, 0.05))) * Side;",
                   [("N", nrm), ("Side", side), ("Strength", w.scalar("NormalStrength", 0.8))], 3, col=1), "MP_NORMAL")


# Quay concrete under its own lamps. 120 quay lengths with two lamps each are far more lights than the frame can carry, and nothing
# moves there: the light of the four nearest lamps is worked out per pixel from where they hang in the piece's own space (LampA..D).
QUAY_LIT_HLSL = r"""
float3 n = normalize(cross(ddx(LP), ddy(LP)) + 1e-6);
float e = 0.0;
float3 lamps[4] = { LampA, LampB, LampC, LampD };
for (int i = 0; i < 4; i++)
{
	float3 d = lamps[i] - LP;
	float d2 = max(dot(d, d), 1.0);
	float len = sqrt(d2);
	e += abs(dot(n, d)) / len * pow(saturate(d.z / len), 2.5) * 1e4 / d2;
}
return BC.rgb * BaseTint * LampColor * (e * Candela * 0.3183) * I3;
"""


def build_quay_lit(ctx, mat, w):
    AWM.configure_world(mat, shading="lit", nanite=False)
    uv = w.uv(0)
    bc = w.tex("QuayBC", (AWM.CONC[0],), uv, (0.2, 0.2, 0.2, 1.0))
    tint = w.vector("BaseTint", (0.42, 0.42, 0.45))
    w.out(w.custom("QuayBase", "return BC.rgb * BaseTint;", [("BC", bc), ("BaseTint", tint)], 3), "MP_BASE_COLOR")
    w.out(w.scalar("Roughness", 0.55), "MP_ROUGHNESS")
    w.out(w.const(0.0, col=1), "MP_METALLIC")
    w.out(w.custom("QuayLamps", QUAY_LIT_HLSL,
                   [("LP", KIT.local_position(w)), ("BC", bc), ("BaseTint", tint),
                    ("LampA", w.vector("LampA", (-3100.0, 145.0, 786.0))), ("LampB", w.vector("LampB", (-1300.0, 145.0, 786.0))),
                    ("LampC", w.vector("LampC", (900.0, 145.0, 786.0))), ("LampD", w.vector("LampD", (2700.0, 145.0, 786.0))),
                    ("LampColor", w.vector("LampColor", (1.0, 0.60, 0.28))), ("Candela", w.scalar("Candela", 7000.0)), ("I3", w.cd(3))],
                   3, col=1), "MP_EMISSIVE_COLOR")


MASTERS = (
    ("M_Apex_QuayLit", build_quay_lit),
    ("M_Apex_TreeLeaf", build_tree_leaf),
    ("M_Apex_CityWindows", build_city_windows),
    ("M_Apex_CityNeon", build_city_neon),
    ("M_Apex_ShopRooms", build_shop_rooms),
    ("M_Apex_FacadeWords", build_facade_words),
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
        AWM.mi(n("M_Bld_Windows", CITY), "M_Apex_CityWindows", {"EmissiveStrength": 6.0}, None,
               {"Rooms": "T_Env_Interior_E"}, None, CITY),
        cneon("M_Neon_Cyan", AWM.CYAN, 25.0),
        cneon("M_Neon_Magenta", AWM.MAGENTA, 25.0),
        cneon("M_Neon_Violet", AWM.VIOLET, 30.0),
        cneon("M_Neon_Amber", AWM.AMBER, 20.0),
        cneon("M_Neon_White", (1.0, 0.9, 0.78), 14.0),
        AWM.mi(n("M_FacadeNeon", "environment_facades"), "M_Apex_FacadeWords", {"EmissiveStrength": 14.0}, None, None, None,
               "environment_facades"),
        AWM.mi(n("M_BladeWords", CITY), "M_Apex_FacadeWords", {"EmissiveStrength": 9.0}, None, None, None, CITY),
        AWM.mi(n("M_ShopInterior", CITY), "M_Apex_ShopRooms", {"EmissiveStrength": 5.0}, None, None, None, CITY),
        # The bay tunnel's lining carries its own baked light (SourceArt/HarborTunnel); headlamps still add to it.
        k(n("M_City_TunnelLiner", CITY), CITY, bc="T_City_TunnelLiner", e="T_City_TunnelLiner", color=(0.6, 0.6, 0.6), rough=0.55, wet=0.0,
          emis=2.4),
        # Shopfronts: box-projected UVs, 1 UV = 4 m.
        k(n("M_ShopWall", CITY), CITY, color=(0.30, 0.285, 0.275), rough=0.9, wet=0.8, streak=0.5, macro=0.35, grime=0.5,
          grime_h=160.0, uv=1.0, **conc),
        k(n("M_Bld_Frame", CITY), CITY, color=(0.24, 0.25, 0.27), rough=0.75, metal=0.35, wet=0.8, streak=0.4, macro=0.3,
          uv=1.0, nscale=1.0, **conc),
        # The lit sidewalk patches clipped to white: wet stone at night is dark and glossy.
        k(n("M_Sidewalk", CITY), CITY, color=(0.42, 0.42, 0.43), rough=1.0, wet=0.9, macro=0.3, **walk),
        k(n("M_Curb", CITY), CITY, color=(0.5, 0.5, 0.55), rough=1.0, wet=0.8, macro=0.2,
          bc=AWM.CONC[0], n=AWM.CONC[1], orm=AWM.CONC[2]),
        k(n("M_Boat_Paint", CITY), CITY, color=(0.075, 0.085, 0.095), rough=0.5, wet=0.6, streak=0.4, grime=0.4, grime_h=250.0,
          bc=AWM.CONC[0]),
        AWM.mi(n("M_Quay_Lit", CITY), "M_Apex_QuayLit", None, None, None, None, CITY),
        AWM.mi(n("M_Jetty_Lit", CITY), "M_Apex_QuayLit", None,
               {"LampA": (150.0, 1745.0, 786.0), "LampB": (150.0, 3617.0, 786.0), "LampC": (-1300.0, 145.0, 826.0), "LampD": (900.0, 145.0, 826.0)},
               None, None, CITY),
        AWM.mi(n("M_Street_Leaves", STREET), "M_Apex_TreeLeaf", None, None, None, None, STREET),
        k(n("M_Street_Bark", STREET), STREET, bc="T_Tree_Bark_BC", n="T_Tree_Bark_N", rough=0.9, metal=0.0, spec=0.3, wet=0.35,
          normal=1.0),
        k(n("M_ChainLink", "track_kit_roadside"), "track_kit_roadside", bc="T_ChainLink_BC", rough=0.45, metal=0.7, wet=0.0, masked=True,
          clip=0.5, net=(-1000.0, -1000.0, 1.0)),
        AWM.mi("MI_W_HarborGround", "M_Apex_HarborGround", None, None, None, None, CITY),
    ]


# Kit pieces that came without distance LODs: a word sign is 4000-8000 triangles of glass tube at any distance. (Not the facade
# modules: 100-300 triangles each, LODs only split their 5000 instances into more draws.) Folder under Imported/environment, name prefixes, fewest triangles that
# are worth it, (share of the triangles, screen size below which it draws) per LOD.
LOD_RULES = (
    ("signage", ("SM_Sign_", "SM_Screen_"), 700, ((0.40, 0.16), (0.14, 0.07))),
    ("city", ("SM_Env_Shopfront_",), 500, ((0.45, 0.20), (0.16, 0.09))),
    ("street", ("SM_Street_",), 600, ((0.45, 0.10), (0.16, 0.045))),
    ("rooftops", ("SM_Roof_", "SM_Ovh_"), 700, ((0.45, 0.10), (0.16, 0.045))),
)


def add_lods():
    """Reduced LODs for the pieces above that have none (a re-import drops them: run this step again). Returns how many it changed."""
    # (under -run=pythonscript there is no editor subsystem instance; a free-standing object does the same work)
    sme = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem) or unreal.new_object(unreal.StaticMeshEditorSubsystem)
    done = 0
    for folder, prefixes, least, levels in LOD_RULES:
        for path in EAL.list_assets("/Game/NeonApex/Imported/environment/" + folder, recursive=True):
            name = path.split(".")[-1]
            if not name.startswith(prefixes):
                continue
            mesh = EAL.load_asset(path)
            if not isinstance(mesh, unreal.StaticMesh):
                continue
            nanite = mesh.get_editor_property("nanite_settings")
            tris = mesh.get_num_triangles(0)
            if tris < least or (mesh.get_num_lods() > 1 and not nanite.get_editor_property("enabled")):
                continue
            if nanite.get_editor_property("enabled"):      # this Mac draws a Nanite mesh as one fallback at every distance
                nanite.set_editor_property("enabled", False)
                mesh.set_editor_property("nanite_settings", nanite)
            rows = [unreal.StaticMeshReductionSettings(percent_triangles=1.0, screen_size=1.0)]
            rows += [unreal.StaticMeshReductionSettings(percent_triangles=p, screen_size=s) for p, s in levels]
            options = unreal.StaticMeshReductionOptions(auto_compute_lod_screen_size=False, reduction_settings=rows)
            if sme.set_lods(mesh, options) != len(rows):
                error("{}: no LODs made".format(name))
                continue
            EAL.save_loaded_asset(mesh, only_if_is_dirty=False)
            done += 1
            log("lods {}: {}".format(name, [mesh.get_num_triangles(i) for i in range(mesh.get_num_lods())]))
    log("distance LODs added to {} meshes".format(done))
    return done


def main(ctx, awm, kit):
    """ctx: apex_world_materials.Ctx with the kit masters registered. Returns the number of errors."""
    global AWM, KIT
    AWM, KIT = awm, kit
    del ERRORS[:]
    if not ctx.imported.has_group(CITY):
        log("environment_city not imported; nothing to do")
        return 0
    if ctx.imported.has_group(STREET):
        import_source_textures(ctx, TREE_TEXTURES)
    import_source_textures(ctx, SHOP_TEXTURES)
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
    try:
        add_lods()
    except Exception as exc:  # noqa: BLE001
        error("LODs: {}\n{}".format(exc, traceback.format_exc()))
    log("harbor material instances: {}/{} saved, {} errors".format(made, len(todo), len(ERRORS)))
    return len(ERRORS)
