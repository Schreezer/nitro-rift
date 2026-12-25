"""NITRO RIFT Solar Canyon kit materials: environment/canyon/{cliffs, formations, boulders, flora, mesas, ground}.

Called by apex_setup.main() after the city kit / road detail materials (main() returns the number of errors). Safe to
re-run. Standalone: -run=pythonscript -script=<this file> -AllowCommandletRendering (borrows apex_setup's graph helpers
through apex_world_materials; the slot binder is not re-run, MI names do not change).

Spec: assets-src/environment/canyon/materials/README.md + materials.json (API 1.2) and the canyon contract in
assets-src/CONVENTIONS.md. The sky slot (M_Canyon_Sky) belongs to the canyon lighting pass and is not built here.

Masters (/Game/NeonApex/Materials/World):
  M_Canyon_RockMaster     opaque, world-space normal ("Tangent Space Normal" off). World-Z strata (12 m period, contract
                          bands, T_Canyon_Strata_BC) sampled with three world projections (X, Y and a fixed-U Z sample
                          for treads / tops / undersides), smooth world-XY band warp (T_Canyon_StrataWarp_M, faded out
                          over the first metre above z 0), per-band roughness, triplanar 4 m sandstone detail (albedo
                          modulation + normal), 48 m macro tone, desert varnish curtains (T_Canyon_Varnish_M, same
                          projection, steep faces only, x vertex colour R), sand on up-facing faces (normal-Z ramp +
                          breakup + crevices first, gated by the true face normal so it stops at ledge lips, x vertex
                          colour G) with a bombed top projection. Everything is world space, so rotated / mirrored /
                          separately placed pieces line up. 21 texture samples (the README's full graph is 36: strata
                          normal + ORM and the detail ORM are dropped, roughness comes from the band table).
                          Strata rows are sampled away from the 12 m wrap seam (SampleGrad with the continuous
                          coordinate's gradients), so meshes standing on z = 0 / 12 m show no pale cream foot line
                          (boulders MANIFEST "known issue").
  M_Canyon_SandMaster     opaque, world-space normal: bombed top projection + X/Y side samples of T_Canyon_Sand_*,
                          macro tone + patch tint (T_Canyon_SandRock_Blend_M), optional UV0 dune-ripple detail normal
                          faded out on slip faces (ground group: MI_Canyon_Sand_Dune request).
  M_Canyon_TerrainMaster  opaque, world-space normal: crust / gravel / sand by height, painted growth and its shadows
                          (T_CanyonG_*, Game/SourceArt/CanyonGround), ruts, strata on steep ground. 7 to 12 samples on flat
                          ground (it was 18). Imports its own textures into Materials/World/CanyonTex.
  M_Canyon_AdobeMaster    opaque: mud plaster with limewash tint, stains, bare bricks and a soil-splashed foot (town walls).
  M_Canyon_FoliageMaster  masked (clip 0.4), two-sided, Two Sided Foliage: T_Canyon_Foliage_BC (A = mask) / N / ORM, edge-on
                          fade of the cards, gentle wind from the flora vertex colours (R sway, G phase, B flutter) scaled
                          by MPC WindStrength.
  M_Canyon_GrassMaster    opaque, two-sided blades (Game/SourceArt/CanyonTown/build_grass.py): no clip, no overdraw.
  Race camp (tents, campers, flags, balloons): the kit's meshes and atlases are copied to Game/SourceArt/CanyonTown/meshes
  and Game/SourceArt/CanyonCamp; slots M_Canyon_Racecamp and M_Canyon_Balloon*.
  Reused: M_Apex_KitSurface (city kit) for the opaque cactus / dead-wood slots, M_Apex_RoadDecal (road detail) for the
  canyon mesh decals.

MIs (the names UApexAssetRegistry / apex_bind_slots.py look up: MI_W_<group>__<slot> first, then MI_W_<slot>):
  MI_W_CanyonR_<piece> (walls and mesas: one instance per piece with its baked maps), MI_W_Canyon_Rock (hoodoos, arch),
  MI_W_environment_canyon_boulders__Canyon_Rock (fallen blocks: no strata, no joints),
  MI_W_Canyon_RockDetail (no sand, varnish 0.5, stronger detail), MI_W_Canyon_Sand,
  MI_W_environment_canyon_ground__Canyon_Sand (dune ripple normal), MI_W_Canyon_Foliage, MI_W_Canyon_Cactus,
  MI_W_Canyon_DeadWood, MI_W_Canyon_Decal (sand drift atlas) + MI_W_Canyon_DecalMud (mud atlas, for the C++ placement
  to override on SM_Canyon_Decal_Mud*), MI_W_Canyon_RockFar (cheap variant for the far horizon band: no sand, no
  detail normal; set by the C++ placement on far instances).

The last step logs "[apex_canyon] coverage <group>: N slots, 0 unbound" per imported canyon group (sky excluded).
"""

import traceback

import unreal

PREFIX = "[apex_canyon]"
MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary

CANYON_PREFIX = "environment_canyon_"
SKIP_GROUPS = ("environment_canyon_sky",)   # canyon lighting pass
GROUND = "environment_canyon_ground"

AWM = None
ERRORS = []
WARNINGS = []

ROCK = "M_Canyon_RockMaster"
SAND = "M_Canyon_SandMaster"
FOLIAGE = "M_Canyon_FoliageMaster"
ROCK_FAR = "M_Canyon_RockFarMaster"
TERRAIN = "M_Canyon_TerrainMaster"
ADOBE = "M_Canyon_AdobeMaster"
GRASS = "M_Canyon_GrassMaster"
WIRE = "M_Canyon_WireMaster"
FACE = "M_Canyon_FaceMaster"             # walls: baked maps per piece
FACE_MESA = "M_Canyon_FaceMesaMaster"    # mesas: the same, normals all round
ROADSIDE = "environment_canyon_roadside"
SOLAR = "environment_canyon_solar"
OUTPOST = "environment_canyon_outpost"
KIT_MASKED = "M_Apex_KitSurfaceMasked"
NEON = "M_Apex_Neon"
KIT_SURFACE = "M_Apex_KitSurface"
ROAD_DECAL = "M_Apex_RoadDecal"

ENGINE_WHITE = "/Engine/EngineResources/WhiteSquareTexture"
ENGINE_GREY = "/Engine/EngineResources/Black"   # never sampled for colour; only a type-correct placeholder
ENGINE_FLAT_N = "/Engine/EngineMaterials/DefaultNormal"


def log(msg):
    unreal.log("{} {}".format(PREFIX, msg))


def warn(msg):
    WARNINGS.append(msg)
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
    return awm


# ----------------------------------------------------------------------------------------- HLSL: vertical joints

# Erosion joints for the wall projections: the wall is cut into columns of about JointWidth, each with its beds slipped up or
# down a little (so no stripe runs on for ever) and some of the cuts opened into dark cracks that start and stop. ALU only.
# Needs P, wn (warp noise, -1..1) and jpx (pixel size, cm, taken outside branches); H = the horizontal wall coordinate. Leaves fault (cm) and crack (0..1).
def joints_hlsl(sfx, h):
    return r"""
float jh%(s)s = (%(h)s) + wn * 160.0 + sin(P.z * 0.0019 + (%(h)s) * 0.0006) * 60.0;
float jc%(s)s = jh%(s)s / JointWidth;
float ji%(s)s = floor(jc%(s)s);
float jf%(s)s = jc%(s)s - ji%(s)s;
float3 jr%(s)s = frac(sin(float3(ji%(s)s, ji%(s)s + 1.0, ji%(s)s + 0.37) * 127.1) * 43758.5453);
float2 jz%(s)s = floor(P.z / 1900.0 + jr%(s)s.xy * 7.0);
float2 jo%(s)s = step(0.34, frac(sin(float2(ji%(s)s, ji%(s)s + 1.0) * 41.3 + jz%(s)s * 17.7) * 9631.7));
float2 jw%(s)s = lerp(5.0, 17.0, jr%(s)s.xy);
float2 jp%(s)s = max(jw%(s)s, jpx * 0.9);
float2 jd%(s)s = float2(jf%(s)s, 1.0 - jf%(s)s) * JointWidth;
float2 jk%(s)s = jo%(s)s * (1.0 - smoothstep(jp%(s)s * 0.6, jp%(s)s * 1.9, jd%(s)s)) * saturate(jw%(s)s / jp%(s)s * 1.4);
float fault%(s)s = (jr%(s)s.z - 0.5) * JointFault;
float crack%(s)s = max(jk%(s)s.x, jk%(s)s.y);
""" % {"s": sfx, "h": h}


# ----------------------------------------------------------------------------------------- HLSL: rock

# x = detail luminance, y = sand amount, z = strata warp (cm), w = Wn (the one StrataWarp sample, -1..1).
ROCK_TERMS_HLSL = r"""
// Perf: weak projections are skipped with [branch]; samples inside branches use explicit gradients.
float3 N = normalize(Nws);
float3 P = WP;
float z0 = P.z + StrataOffsetZ;
float wn = (Warp.Sample(WarpSampler, P.xy / StrataWarpTile).r - 0.5) * 2.0;
float warp = wn * StrataWarp * smoothstep(0.0, max(StrataWarpGroundFade, 1.0), z0);
float3 wd = pow(abs(N), TriplanarSharpness);
wd /= max(wd.x + wd.y + wd.z, 1e-5);
float2 dx = float2(P.y + wn * DetailOffset, -P.z) / DetailTile;
float2 dy = float2(P.x + wn * DetailOffset, -P.z) / DetailTile;
float2 dz = P.xy / DetailTile;
float2 gdx0 = ddx(dx), gdx1 = ddy(dx), gdy0 = ddx(dy), gdy1 = ddy(dy), gdz0 = ddx(dz), gdz1 = ddy(dz);
float3 dbc = float3(0.0, 0.0, 0.0);
[branch] if (wd.x > 0.02) { dbc += DetailBC.SampleGrad(DetailBCSampler, dx, gdx0, gdx1).rgb * wd.x; }
[branch] if (wd.y > 0.02) { dbc += DetailBC.SampleGrad(DetailBCSampler, dy, gdy0, gdy1).rgb * wd.y; }
[branch] if (wd.z > 0.02) { dbc += DetailBC.SampleGrad(DetailBCSampler, dz, gdz0, gdz1).rgb * wd.z; }
dbc /= max(dot(wd, float3(wd.x > 0.02, wd.y > 0.02, wd.z > 0.02)), 1e-4);
float lum = dot(dbc, float3(0.2126, 0.7152, 0.0722));
// Close up, a second octave of the same grain a quarter the size, on the strongest projection only (it fades out where two
// projections meet, so there is no seam). Without it a wall 15 m away is a smooth 4 m tile.
float nk = (1.0 - smoothstep(2600.0, 6200.0, length(Cam - P))) * smoothstep(0.42, 0.62, max(wd.x, max(wd.y, wd.z))) * NearDetail;
[branch] if (nk > 0.01)
{
    float nt = DetailTile / NearTile;
    float2 nu = wd.x > max(wd.y, wd.z) ? dx : (wd.y > wd.z ? dy : dz);
    float2 ng0 = wd.x > max(wd.y, wd.z) ? gdx0 : (wd.y > wd.z ? gdy0 : gdz0);
    float2 ng1 = wd.x > max(wd.y, wd.z) ? gdx1 : (wd.y > wd.z ? gdy1 : gdz1);
    float l2 = dot(DetailBC.SampleGrad(DetailBCSampler, nu.yx * nt, ng0.yx * nt, ng1.yx * nt).rgb, float3(0.2126, 0.7152, 0.0722));
    lum *= 1.0 + nk * (l2 / max(DetailLumMean, 1e-3) - 1.0);
}
float3 fn = cross(ddy(P), ddx(P));
fn = fn / max(length(fn), 1e-6);
fn *= (dot(fn, N) < 0.0) ? -1.0 : 1.0;
float gz = min(N.z, fn.z + SandTrueNormalMargin);
float gate = smoothstep(SandGateMin, SandGateMax, gz) * VC.g * SandAmount;
float s = 0.0;
float2 bu = P.xy / SandBreakupTile;
float2 gb0 = ddx(bu), gb1 = ddy(bu);
[branch] if (gate > 0.001)
{
    float b = BlendM.SampleGrad(BlendMSampler, bu, gb0, gb1).r;
    s = smoothstep(SandNzMin, SandNzMax, N.z + (b - 0.5) * 2.0 * SandBreakup);
    s = saturate((s + (0.5 - lum / (2.0 * DetailLumMean)) * SandHeightInfluence - 0.5) * SandSharpness + 0.5) * gate;
}
return float4(lum, saturate(s), warp, wn);
"""

# rgb = albedo, a = roughness.
ROCK_COLOR_HLSL = r"""
float3 N = normalize(Nws);
float3 P = WP;
float per = max(StrataPeriod, 1.0);
float z0 = P.z + StrataOffsetZ;
float warp = T.z;
float an = abs(N.z);
float zz = (z0 + warp) / per;
float zt = (z0 + warp * (1.0 - smoothstep(FlatMin, FlatMax, an)) - TopBias * sign(N.z)) / per;
// Rows are read away from the 12 m wrap seam (its softening put a pale line on every foot at z = 0 / 12 m); the
// gradients come from the continuous coordinate, so the seam never picks a wrong mip.
float fz = clamp(frac(zz), 0.0045, 0.9955);
float ft = clamp(frac(zt), 0.0045, 0.9955);
float tu = max(StrataTileU, 1.0);
float2 cx = float2(P.y / tu, -zz);
float2 cy = float2(P.x / tu, -zz);
float2 gxX = ddx(cx); float2 gyX = ddy(cx);
float2 gxY = ddx(cy); float2 gyY = ddy(cy);
float2 gxZ = float2(0.0, ddx(-zt)); float2 gyZ = float2(0.0, ddy(-zt));
float vtu = max(VarnishTileU, 1.0);
float2 vcx = float2((P.y + T.w * VarnishOffset) / vtu, -zz);
float2 vcy = float2((P.x + T.w * VarnishOffset) / vtu, -zz);
float2 gvx0 = ddx(vcx), gvx1 = ddy(vcx), gvy0 = ddx(vcy), gvy1 = ddy(vcy);
float3 w = pow(abs(N), StrataBlendSharpness);
w /= max(w.x + w.y + w.z, 1e-5);
float wn = T.w;
float jpx = length(fwidth(P));
//JOINTS
float fzx = clamp(frac(zz + faultX / per), 0.0045, 0.9955);
float fzy = clamp(frac(zz + faultY / per), 0.0045, 0.9955);
float3 sbc = float3(0.0, 0.0, 0.0);
float var = 0.0;
float wsum = 0.0;
// Varnish streaks only matter on walls (faded out above |N.z| 0.45-0.8), so the top projection skips it.
[branch] if (w.x > 0.02)
{
    sbc += StrataBC.SampleGrad(StrataBCSampler, float2(cx.x, 1.0 - fzx), gxX, gyX).rgb * w.x;
    var += Varnish.SampleGrad(VarnishSampler, float2(vcx.x, 1.0 - fz), gvx0, gvx1).r * w.x;
    wsum += w.x;
}
[branch] if (w.y > 0.02)
{
    sbc += StrataBC.SampleGrad(StrataBCSampler, float2(cy.x, 1.0 - fzy), gxY, gyY).rgb * w.y;
    var += Varnish.SampleGrad(VarnishSampler, float2(vcy.x, 1.0 - fz), gvy0, gvy1).r * w.y;
    wsum += w.y;
}
[branch] if (w.z > 0.02)
{
    sbc += StrataBC.SampleGrad(StrataBCSampler, float2(StrataTopU, 1.0 - ft), gxZ, gyZ).rgb * w.z;
    wsum += w.z;
}
sbc /= max(wsum, 1e-4);
var /= max(wsum, 1e-4);
// The kit's raw palette (white, violet, red) reads as candy stripes at road scale: pull every band toward one sunburnt
// sandstone hue, keeping most of its brightness step.
float ul = dot(sbc, float3(0.2126, 0.7152, 0.0722));
// The strata texture repeats every 12 m: give each repeat its own band contrast and brightness (the change falls on a band
// edge, so it reads as another bed), else a 60 m butte is the same stripes five times over.
float2 cyc = lerp(float2(0.8, 0.6), frac(sin(floor(zz) * float2(12.9898, 78.233) + 1.7) * float2(43758.55, 24634.63)), CycleTone);
sbc = lerp(sbc, UnifyColor * pow(max(ul, 1e-3) / 0.28, lerp(UnifyContrast, 0.22, cyc.x)), lerp(StrataUnify, 0.92, cyc.x));
sbc *= lerp(0.84, 1.08, cyc.y);
// Per-band roughness (materials.json strata table): rust, dark rust, cream, ochre, purple-grey, cream cap.
float bz = fz * 12.0;
float rough = bz < 3.0 ? 0.86 : (bz < 4.0 ? 0.80 : (bz < 7.0 ? 0.91 : (bz < 8.0 ? 0.84 : (bz < 11.0 ? 0.76 : 0.89))));
float lum = T.x;
float dl = lum / max(DetailLumMean, 1e-3) - 1.0;
float3 alb = sbc * (1.0 + dl * DetailAlbedoStrength);
rough = saturate(rough - dl * 0.08 + RoughnessOffset);
float3 m3 = BlendM.Sample(BlendMSampler, float2(P.x + P.y, P.z + P.y) / MacroTile).rgb;
alb *= 1.0 + (m3.g - 0.5) * 2.0 * MacroStrength;
alb *= lerp(float3(1.0, 1.0, 1.0), lerp(float3(1.07, 0.96, 0.88), float3(0.93, 1.03, 1.12), m3.b), HueVariation);
float wall = 1.0 - smoothstep(0.45, 0.8, an);
float crack = max(crackX * w.x, crackY * w.y) * wall * JointStrength;
alb *= 1.0 - 0.82 * saturate(crack);
float v = saturate(var * wall * VC.r * VarnishStrength);
float3 vc = lerp(VarnishColor, alb * VarnishDarken, 0.35);
alb = lerp(alb, vc, v);
rough = lerp(rough, VarnishRoughness, v);
float s = T.y;
float a = radians(SandBombRotation);
float2 u1 = P.xy / SandTile;
float2 u2 = float2(P.x * cos(a) - P.y * sin(a), P.x * sin(a) + P.y * cos(a)) / (SandTile * SandBombScale) + float2(0.37, 0.61);
float2 ub = P.xy / SandBombTile;
float2 g10 = ddx(u1), g11 = ddy(u1), g20 = ddx(u2), g21 = ddy(u2), gb0 = ddx(ub), gb1 = ddy(ub);
[branch] if (s > 0.001)
{
    float bomb = smoothstep(0.3, 0.7, BlendM.SampleGrad(BlendMSampler, ub, gb0, gb1).b);
    float3 sand = lerp(SandBC.SampleGrad(SandBCSampler, u1, g10, g11).rgb, SandBC.SampleGrad(SandBCSampler, u2, g20, g21).rgb, bomb) * SandTint;
    alb = lerp(alb, sand, s);
    rough = lerp(rough, SandRoughness, s);
}
// Talus apron (slopes of about 25 to 55 degrees): broken rock, no beds.
float rub = smoothstep(0.52, 0.68, N.z) * (1.0 - smoothstep(0.94, 0.99, N.z)) * RubbleAmount;
float rl = lum / max(DetailLumMean, 1e-3);
alb = lerp(alb, RubbleColor * (0.12 + 0.88 * rl * rl) * (0.72 + 0.56 * m3.r) * (1.0 + (m3.g - 0.5) * 0.7), rub);
rough = lerp(rough, 0.94, rub);
alb = lerp(dot(alb, float3(0.2126, 0.7152, 0.0722)).xxx, alb, Saturation);
return float4(max(alb * Tint, 0.0), saturate(rough));
"""

# World-space normal (Tangent Space Normal is off on the master).
ROCK_COLOR_HLSL = ROCK_COLOR_HLSL.replace("//JOINTS", joints_hlsl("X", "P.y") + joints_hlsl("Y", "P.x"))

ROCK_NORMAL_HLSL = r"""
float3 N = normalize(Nws);
float3 P = WP;
float wn = T.w;
// The 4 m grain and the strata relief are below a pixel long before the far rock takes over: no samples there.
float dist = length(Cam - P);
float gk = 1.0 - smoothstep(5500.0, 9000.0, dist);
float sk = 1.0 - smoothstep(12000.0, 18000.0, dist);
float3 wd = pow(abs(N), TriplanarSharpness);
wd /= max(wd.x + wd.y + wd.z, 1e-5);
float2 dx = float2(P.y + wn * DetailOffset, -P.z) / DetailTile;
float2 dy = float2(P.x + wn * DetailOffset, -P.z) / DetailTile;
float2 dz = P.xy / DetailTile;
float2 gdx0 = ddx(dx), gdx1 = ddy(dx), gdy0 = ddx(dy), gdy1 = ddy(dy), gdz0 = ddx(dz), gdz1 = ddy(dz);
// perturbation = tx * dir(U) + ty * dir(V) per projection (materials.json)
float3 pd = float3(0.0, 0.0, 0.0);
[branch] if (wd.x * gk > 0.02)
{
    float2 nx = DetailN.SampleGrad(DetailNSampler, dx, gdx0, gdx1).xy * 2.0 - 1.0;
    pd += wd.x * (nx.x * float3(0.0, 1.0, 0.0) + nx.y * float3(0.0, 0.0, -1.0));
}
[branch] if (wd.y * gk > 0.02)
{
    float2 ny = DetailN.SampleGrad(DetailNSampler, dy, gdy0, gdy1).xy * 2.0 - 1.0;
    pd += wd.y * (ny.x * float3(1.0, 0.0, 0.0) + ny.y * float3(0.0, 0.0, -1.0));
}
[branch] if (wd.z * gk > 0.02)
{
    float2 nz = DetailN.SampleGrad(DetailNSampler, dz, gdz0, gdz1).xy * 2.0 - 1.0;
    pd += wd.z * (nz.x * float3(1.0, 0.0, 0.0) + nz.y * float3(0.0, 1.0, 0.0));
}
float nk = (1.0 - smoothstep(2600.0, 6200.0, dist)) * smoothstep(0.42, 0.62, max(wd.x, max(wd.y, wd.z))) * NearDetail;
[branch] if (nk > 0.01)
{
    float nt = DetailTile / NearTile;
    bool ax = wd.x > max(wd.y, wd.z);
    bool ay = !ax && wd.y > wd.z;
    float2 nu = ax ? dx : (ay ? dy : dz);
    float2 ng0 = ax ? gdx0 : (ay ? gdy0 : gdz0);
    float2 ng1 = ax ? gdx1 : (ay ? gdy1 : gdz1);
    float2 nn = (DetailN.SampleGrad(DetailNSampler, nu.yx * nt, ng0.yx * nt, ng1.yx * nt).xy * 2.0 - 1.0).yx;   // U and V swapped
    pd += nk * (nn.x * (ax ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0)) + nn.y * (ax || ay ? float3(0.0, 0.0, -1.0) : float3(0.0, 1.0, 0.0)));
}
// Strata relief (T_Canyon_Strata_N) on the two wall projections, same UVs as the strata colour.
float per = max(StrataPeriod, 1.0);
float tu = max(StrataTileU, 1.0);
float zz = (P.z + StrataOffsetZ + T.z) / per;
float fz = clamp(frac(zz), 0.0045, 0.9955);
float2 cx = float2(P.y / tu, -zz);
float2 cy = float2(P.x / tu, -zz);
float2 gcx0 = ddx(cx), gcx1 = ddy(cx), gcy0 = ddx(cy), gcy1 = ddy(cy);
float3 sw = pow(abs(N), 2.0);
sw /= max(sw.x + sw.y + sw.z, 1e-5);
float3 ps = float3(0.0, 0.0, 0.0);
[branch] if (sw.x * sk > 0.02)
{
    float2 sx = StrataN.SampleGrad(StrataNSampler, float2(cx.x, 1.0 - fz), gcx0, gcx1).xy * 2.0 - 1.0;
    ps += sw.x * (sx.x * float3(0.0, 1.0, 0.0) + sx.y * float3(0.0, 0.0, -1.0));
}
[branch] if (sw.y * sk > 0.02)
{
    float2 sy = StrataN.SampleGrad(StrataNSampler, float2(cy.x, 1.0 - fz), gcy0, gcy1).xy * 2.0 - 1.0;
    ps += sw.y * (sy.x * float3(1.0, 0.0, 0.0) + sy.y * float3(0.0, 0.0, -1.0));
}
float rub = smoothstep(0.52, 0.68, N.z) * RubbleAmount;
float3 rockN = normalize(N + StrataNormalStrength * (1.0 - rub) * sk * ps + DetailNormalStrength * (1.0 + 0.8 * rub) * gk * pd);
float s = T.y;
float a = radians(SandBombRotation);
float ca = cos(a);
float sa = sin(a);
float2 u1 = P.xy / SandTile;
float2 u2 = float2(P.x * ca - P.y * sa, P.x * sa + P.y * ca) / (SandTile * SandBombScale) + float2(0.37, 0.61);
float2 ub = P.xy / SandBombTile;
float2 g10 = ddx(u1), g11 = ddy(u1), g20 = ddx(u2), g21 = ddy(u2), gb0 = ddx(ub), gb1 = ddy(ub);
float3 outN = rockN;
[branch] if (s > 0.001)
{
    float bomb = smoothstep(0.3, 0.7, BlendM.SampleGrad(BlendMSampler, ub, gb0, gb1).b);
    float2 t1 = SandN.SampleGrad(SandNSampler, u1, g10, g11).xy * 2.0 - 1.0;
    float2 t2 = SandN.SampleGrad(SandNSampler, u2, g20, g21).xy * 2.0 - 1.0;
    float2 tb = float2(t2.x * ca + t2.y * sa, t2.y * ca - t2.x * sa);
    float2 ts = lerp(t1, tb, bomb) * SandNormalStrength;
    float3 sandN = normalize(N + float3(ts, 0.0));
    outN = normalize(lerp(rockN, sandN, s));
}
return outN;
"""

# ----------------------------------------------------------------------------------------- HLSL: baked rock faces

# The walls and mesas of Game/SourceArt/CanyonRock/rock: every piece has its own two maps (object-space normal; occlusion, open
# cracks, desert varnish, tone), so the shader knows the shape it is drawing and needs no projected strata. Two samples far away,
# six close up. OutN = the world normal, Ao = occlusion.
FACE_HLSL = r"""
float4 m = BakeM.Sample(BakeMSampler, UV);
float3 No;
#if FULL_N
No = BakeN.Sample(BakeNSampler, UV).xyz * 2.0 - 1.0;
#else
No.xz = BakeN.Sample(BakeNSampler, UV).xy * 2.0 - 1.0;
No.y = sqrt(saturate(1.0 - dot(No.xz, No.xz))) * (VC.g > 0.5 ? 1.0 : -1.0);      // the back of a wall is its face, mirrored
#endif
// Object to world: a yaw, a scale per axis and perhaps a mirror (XY = the object's X and Y axis in the world's plane).
float2 ax = XY.xy / max(dot(XY.xy, XY.xy), 1e-4);
float2 ay = XY.zw / max(dot(XY.zw, XY.zw), 1e-4);
float3 G = normalize(Nws);
float3 N = normalize(float3(ax * No.x + ay * No.y, No.z / max(Zs, 0.05)));
N = normalize(lerp(G, N, VC.b));
m = lerp(float4(0.75, 0.0, 0.25, 0.42), m, VC.b);
float3 P = WP;
float dist = length(Cam - P);
float2 c = UV * Size;                       // cm along the wall and up it
c.y = -c.y;
float2 cx = ddx(c), cy = ddy(c);
[flatten] if (G.z > 0.6)                    // tops: laid on from above, the chart is squeezed there
{
    c = P.xy;
    cx = ddx(P.xy);
    cy = ddy(P.xy);
}
float tone = m.a * 2.0 - 1.0;
float3 big = BlendM.Sample(BlendMSampler, float2(P.x + P.y, P.z * 1.3 + P.y * 0.3) / MacroTile).rgb;
tone += (big.r - 0.5) * 0.9 + (Var - 0.5) * InstanceTone;
float3 alb = tone > 0.0 ? lerp(RockColor, PaleColor, saturate(tone)) : lerp(RockColor, DeepColor, saturate(-tone));
alb *= 1.0 + (big.g - 0.5) * 2.0 * MacroStrength;
alb *= lerp(float3(1.05, 0.97, 0.91), float3(0.95, 1.02, 1.09), big.b);
float tal = VC.r * VC.b;
// --- grain: one projection along the face, a second octave close by
float k1 = 1.0 - smoothstep(7000.0, 13000.0, dist);
float k2 = 1.0 - smoothstep(2600.0, 6000.0, dist);
float2 u1 = c / DetailTile;
float2 g0 = cx / DetailTile, g1 = cy / DetailTile;
float lum = 1.0;
float2 t = float2(0.0, 0.0);
[branch] if (k1 > 0.01)
{
    lum = lerp(1.0, dot(DetailBC.SampleGrad(DetailBCSampler, u1, g0, g1).rgb, float3(0.2126, 0.7152, 0.0722)) / DetailLumMean, k1);
    t = (DetailN.SampleGrad(DetailNSampler, u1, g0, g1).xy * 2.0 - 1.0) * k1;
    [branch] if (k2 > 0.01)
    {
        float2 u2 = float2(u1.y, u1.x) * NearRatio + 0.37;
        float l2 = dot(DetailBC.SampleGrad(DetailBCSampler, u2, g0.yx * NearRatio, g1.yx * NearRatio).rgb, float3(0.2126, 0.7152, 0.0722)) / DetailLumMean;
        lum *= lerp(1.0, l2, k2 * 0.8);
        t += (DetailN.SampleGrad(DetailNSampler, u2, g0.yx * NearRatio, g1.yx * NearRatio).yx * 2.0 - 1.0) * k2;
    }
}
alb *= max(1.0 + (lum - 1.0) * DetailAlbedo * (1.0 + 0.6 * tal), 0.05);
// --- fallen rock: greyer, dusted; the wind-blown soil of the plain climbs between the lowest blocks
alb = lerp(alb, lerp(alb, dot(alb, float3(0.3, 0.6, 0.1)) * float3(1.42, 0.90, 0.60), 0.35) * 1.06, tal);
// --- what sits on ledges and between the blocks
float flat01 = smoothstep(0.72, 0.93, N.z + (lum - 1.0) * 0.06);
float dust = flat01 * lerp(0.75, 0.55, tal) * DustAmount;
dust = max(dust, saturate(1.0 - (UV.y * Size.y - 60.0) / FootDust + (0.5 - m.a) * 0.9 + (big.g - 0.5)) * VC.b * tal);
// --- varnish curtains, cracks
float v = m.b * VarnishStrength * (1.0 - dust);
alb = lerp(alb, VarnishColor * (0.55 + 0.45 * lum), saturate(v));
alb = lerp(alb, DustColor * (0.62 + 0.38 * lum) * (0.9 + 0.35 * (big.r - 0.5)), saturate(dust));
alb *= 1.0 - CrackStrength * m.g;
alb *= lerp(1.0, m.r, OcclusionInColor);
Ao = m.r;
float3 U3 = normalize(float3(ax, 0.0));
float3 V3 = cross(N, U3);
V3 = V3.z < 0.0 ? -V3 : V3;
OutN = normalize(N + (U3 * t.x - V3 * t.y) * DetailNormal * (1.0 - 0.6 * saturate(dust)));
float rough = lerp(lerp(0.90, 0.62, saturate(v)), 0.95, saturate(dust));
return float4(max(alb * Tint, 0.0), rough);
"""

# ----------------------------------------------------------------------------------------- HLSL: sand

SAND_COLOR_HLSL = r"""
float3 N = normalize(Nws);
float3 P = WP;
float3 w = pow(abs(N), 8.0);
w /= max(w.x + w.y + w.z, 1e-5);
float a = radians(SandBombRotation);
float2 u1 = P.xy / SandTile;
float2 u2 = float2(P.x * cos(a) - P.y * sin(a), P.x * sin(a) + P.y * cos(a)) / (SandTile * SandBombScale) + float2(0.37, 0.61);
float bomb = smoothstep(0.3, 0.7, BlendM.Sample(BlendMSampler, P.xy / SandBombTile).b);
float4 top = lerp(SandBC.Sample(SandBCSampler, u1), SandBC.Sample(SandBCSampler, u2), bomb);
float3 c = top.rgb * w.z
         + SandBC.Sample(SandBCSampler, float2(P.y, -P.z) / SandTile).rgb * w.x
         + SandBC.Sample(SandBCSampler, float2(P.x, -P.z) / SandTile).rgb * w.y;
float m = BlendM.Sample(BlendMSampler, P.xy / MacroTile).g;
c *= 1.0 + (m - 0.5) * MacroStrength;
float pt = BlendM.Sample(BlendMSampler, P.xy / PatchTile).b;
c = lerp(c, c * PatchTint, pt * PatchStrength);
return float4(max(c * Tint, 0.0), saturate(Roughness));
"""

SAND_NORMAL_HLSL = r"""
float3 N = normalize(Nws);
float3 P = WP;
float3 w = pow(abs(N), 8.0);
w /= max(w.x + w.y + w.z, 1e-5);
float a = radians(SandBombRotation);
float ca = cos(a);
float sa = sin(a);
float2 u1 = P.xy / SandTile;
float2 u2 = float2(P.x * ca - P.y * sa, P.x * sa + P.y * ca) / (SandTile * SandBombScale) + float2(0.37, 0.61);
float bomb = smoothstep(0.3, 0.7, BlendM.Sample(BlendMSampler, P.xy / SandBombTile).b);
float2 t1 = SandN.Sample(SandNSampler, u1).xy * 2.0 - 1.0;
float2 t2 = SandN.Sample(SandNSampler, u2).xy * 2.0 - 1.0;
float2 tb = float2(t2.x * ca + t2.y * sa, t2.y * ca - t2.x * sa);
float2 tz = lerp(t1, tb, bomb);
float2 tx = SandN.Sample(SandNSampler, float2(P.y, -P.z) / SandTile).xy * 2.0 - 1.0;
float2 ty = SandN.Sample(SandNSampler, float2(P.x, -P.z) / SandTile).xy * 2.0 - 1.0;
float3 pd = w.z * float3(tz, 0.0)
          + w.x * (tx.x * float3(0.0, 1.0, 0.0) + tx.y * float3(0.0, 0.0, -1.0))
          + w.y * (ty.x * float3(1.0, 0.0, 0.0) + ty.y * float3(0.0, 0.0, -1.0));
float3 n = normalize(N + pd * RippleNormalStrength);
// Optional dune ripple detail on UV0 (1 UV = 4 m, U downwind), faded out on slip faces steeper than ~25 deg.
float2 dr = DuneN.Sample(DuneNSampler, UV).xy * 2.0 - 1.0;
float dk = DuneNormalStrength * smoothstep(0.86, 0.93, N.z);
float3 Tw = normalize(TangentWS);
float3 Bw = normalize(cross(N, Tw));
n = normalize(n + (Tw * dr.x + Bw * dr.y) * dk);
return n;
"""

# ----------------------------------------------------------------------------------------- HLSL: far rock

# materials.json M_Canyon_Rock_Far: same warp / strata / varnish lookups as the near rock (bands meet exactly), one
# detail projection, flat sand colour, no normal maps. rgb = albedo, a = roughness.
ROCK_FAR_HLSL = r"""
float3 N = normalize(Nws);
float3 P = WP;
float per = max(StrataPeriod, 1.0);
float z0 = P.z + StrataOffsetZ;
float wn = (Warp.Sample(WarpSampler, P.xy / StrataWarpTile).r - 0.5) * 2.0;
float warp = wn * StrataWarp * smoothstep(0.0, 100.0, z0);
float an = abs(N.z);
float zz = (z0 + warp) / per;
float zt = (z0 + warp * (1.0 - smoothstep(0.8, 0.97, an)) - 5.0 * sign(N.z)) / per;
float fz = clamp(frac(zz), 0.0045, 0.9955);
float ft = clamp(frac(zt), 0.0045, 0.9955);
float tu = max(StrataTileU, 1.0);
float2 cx = float2(P.y / tu, -zz);
float2 cy = float2(P.x / tu, -zz);
float2 gx0 = ddx(cx), gx1 = ddy(cx), gy0 = ddx(cy), gy1 = ddy(cy);
float2 gz0 = float2(0.0, ddx(-zt)), gz1 = float2(0.0, ddy(-zt));
float vtu = max(VarnishTileU, 1.0);
float2 vx = float2((P.y + wn * VarnishOffset) / vtu, -zz);
float2 vy = float2((P.x + wn * VarnishOffset) / vtu, -zz);
float2 hx0 = ddx(vx), hx1 = ddy(vx), hy0 = ddx(vy), hy1 = ddy(vy);
float3 w = N * N;
w /= max(w.x + w.y + w.z, 1e-5);
float jpx = length(fwidth(P));
//JOINTS
float fzx = clamp(frac(zz + faultX / per), 0.0045, 0.9955);
float fzy = clamp(frac(zz + faultY / per), 0.0045, 0.9955);
float3 sbc = float3(0.0, 0.0, 0.0);
float var = 0.0;
float ws = 0.0;
[branch] if (w.x > 0.03)
{
    sbc += StrataBC.SampleGrad(StrataBCSampler, float2(cx.x, 1.0 - fzx), gx0, gx1).rgb * w.x;
    var += Varnish.SampleGrad(VarnishSampler, float2(vx.x, 1.0 - fz), hx0, hx1).r * w.x;
    ws += w.x;
}
[branch] if (w.y > 0.03)
{
    sbc += StrataBC.SampleGrad(StrataBCSampler, float2(cy.x, 1.0 - fzy), gy0, gy1).rgb * w.y;
    var += Varnish.SampleGrad(VarnishSampler, float2(vy.x, 1.0 - fz), hy0, hy1).r * w.y;
    ws += w.y;
}
[branch] if (w.z > 0.03)
{
    sbc += StrataBC.SampleGrad(StrataBCSampler, float2(StrataTopU, 1.0 - ft), gz0, gz1).rgb * w.z;
    ws += w.z;
}
sbc /= max(ws, 1e-4);
var /= max(ws, 1e-4);
// The kit's raw palette (white, violet, red) reads as candy stripes at road scale: pull every band toward one sunburnt
// sandstone hue, keeping most of its brightness step.
float ul = dot(sbc, float3(0.2126, 0.7152, 0.0722));
// The strata texture repeats every 12 m: give each repeat its own band contrast and brightness (the change falls on a band
// edge, so it reads as another bed), else a 60 m butte is the same stripes five times over.
float2 cyc = lerp(float2(0.8, 0.6), frac(sin(floor(zz) * float2(12.9898, 78.233) + 1.7) * float2(43758.55, 24634.63)), CycleTone);
sbc = lerp(sbc, UnifyColor * pow(max(ul, 1e-3) / 0.28, lerp(UnifyContrast, 0.22, cyc.x)), lerp(StrataUnify, 0.92, cyc.x));
sbc *= lerp(0.84, 1.08, cyc.y);
float2 ud = an > 0.7 ? P.xy : (abs(N.x) > abs(N.y) ? float2(P.y, -P.z) : float2(P.x, -P.z));
float3 dbc = DetailBC.SampleLevel(DetailBCSampler, ud / DetailTile, 3.0).rgb;
float lum = dot(dbc, float3(0.2126, 0.7152, 0.0722));
float3 alb = sbc * (1.0 + (lum / max(DetailLumMean, 1e-3) - 1.0) * DetailAlbedoStrength);
float3 m3 = BlendM.Sample(BlendMSampler, float2(P.x + P.y, P.z + P.y) / MacroTile).rgb;
alb *= 1.0 + (m3.g - 0.5) * 2.0 * MacroStrength;
alb *= lerp(float3(1.0, 1.0, 1.0), lerp(float3(1.07, 0.96, 0.88), float3(0.93, 1.03, 1.12), m3.b), HueVariation);
alb *= 1.0 - 0.82 * saturate(max(crackX * w.x, crackY * w.y) * (1.0 - smoothstep(0.45, 0.8, an)) * JointStrength);
float v = saturate(var * (1.0 - smoothstep(0.45, 0.8, an)) * VC.r * VarnishStrength);
alb = lerp(alb, lerp(VarnishColor, alb * VarnishDarken, 0.35), v);
float bz = fz * 12.0;
float rough = bz < 3.0 ? 0.86 : (bz < 4.0 ? 0.80 : (bz < 7.0 ? 0.91 : (bz < 8.0 ? 0.84 : (bz < 11.0 ? 0.76 : 0.89))));
rough = lerp(rough, 0.58, v);
float s = smoothstep(0.68, 0.92, N.z) * smoothstep(0.55, 0.75, N.z) * VC.g * SandAmount;
alb = lerp(alb, SandFarColor, s);
rough = lerp(rough, 0.93, s);
// Talus: slopes of broken rock (RubbleForce 1 = the whole surface, for the mesas' apron slot).
float rub = saturate(max(RubbleForce, smoothstep(0.52, 0.68, N.z) * (1.0 - smoothstep(0.94, 0.99, N.z)) * RubbleAmount));
float rl = lum / max(DetailLumMean, 1e-3);
float2 rb = BlendM.Sample(BlendMSampler, P.xy / 1100.0).rg;
alb = lerp(alb, RubbleColor * (0.3 + 0.7 * rl * rl) * (0.62 + 0.76 * rb.r) * (0.8 + 0.4 * m3.r), rub);
rough = lerp(rough, 0.94, rub);
alb = lerp(dot(alb, float3(0.2126, 0.7152, 0.0722)).xxx, alb, Saturation);
// One tone per mass (custom data 4): sun-bleached, rust, or greyed.
alb *= lerp(float3(1.0, 1.0, 1.0), lerp(float3(0.84, 0.76, 0.72), float3(1.10, 1.08, 1.03), Var) * lerp(float3(1.0, 1.0, 1.0), float3(1.08, 0.94, 0.86), frac(Var * 7.0)), InstanceTone);
return float4(max(alb * Tint, 0.0), saturate(rough));
"""

ROCK_FAR_HLSL = ROCK_FAR_HLSL.replace("//JOINTS", joints_hlsl("X", "P.y") + joints_hlsl("Y", "P.x"))

# ----------------------------------------------------------------------------------------- HLSL: terrain

# The canyon terrain grid and ground ring (procedural meshes, no useful UVs, world Z = height). Near the camera: dry crust,
# packed gravel (thickest along the road shoulder, vertex alpha = 1 there) and drifted sand that fills in between the stones,
# all blended by height (SourceArt/CanyonGround). T_CanyonG_Scrub_M paints a litter skirt and the long evening shadow under
# every plant and stone that ApexCanyonKit stands on the same 64 m world tile; past the plants' draw distance the same spots
# become the plants. World strata on steep ground (ravine walls, road cuts, embankments).
# One node: colour + roughness, and the world normal as OutN. Detail normals only within about 110 m.
CANYON_DENSITY_HLSL = r"""
// How much grows here, 0..1. The same sum of sines as FApexCanyonKit::Growth: change both.
float dn = 0.6 * sin(P.x * 0.00021 + 1.3 + 1.7 * sin(P.y * 0.00013 + 0.4)) * sin(P.y * 0.00017 + 2.1 + 1.3 * sin(P.x * 0.00016))
         + 0.4 * sin(P.x * 0.00071 + 0.8 * sin(P.y * 0.00052)) * sin(P.y * 0.00063 + 0.9);
// Dry washes (vertex red, AApexScenery::WashAt): brush crowds the banks, the bed is swept sand.
float bank = smoothstep(0.10, 0.36, VC.r) * (1.0 - smoothstep(0.50, 0.66, VC.r));
float dens = saturate(0.26 + 0.46 * VC.a + 0.52 * dn + 0.62 * bank - 0.8 * smoothstep(0.56, 0.74, VC.r));
// The town (its street is world X, y = 0): two back lanes, cross lanes and trodden forecourts, bare of growth. The same lines
// as FApexCanyonKit::Trampled.
float bare = 0.0;
float2 laneD = float2(1e5, 1e5);
float outx = max(max(TownX0 - P.x, P.x - TownX1), 0.0);
[branch] if (outx < 42000.0 && abs(P.y) < 26000.0)
{
    float ay = abs(P.y);
    float inside = outx <= 0.0 ? 1.0 : 0.0;
    float w1 = 75.0 * sin(P.x * 0.0021) + 35.0 * sin(P.x * 0.0053 + 1.0);
    // Past the last house the back lanes run on as dirt tracks that drift away from the road.
    float w2 = 75.0 * sin(P.x * 0.0017 + 2.0) + 35.0 * sin(P.x * 0.0047) + outx * 0.30 + saturate(outx / 9000.0) * 900.0 * sin(P.x * 0.00031 + (P.y > 0.0 ? 0.0 : 2.0));
    float cx = (frac((P.x + (P.y > 0.0 ? 1200.0 : 5600.0)) / 9300.0) - 0.5) * 9300.0 + 90.0 * sin(P.y * 0.0019);
    float l1 = inside > 0.5 ? ay - 3950.0 - w1 : 1e5;
    float l2 = ay - 8300.0 - w2;
    laneD = float2(abs(l1) < abs(l2) ? l1 : l2, inside > 0.5 && ay > 1300.0 && ay < 8400.0 ? cx : 1e5);
    float ends = 1.0 - smoothstep(34000.0, 42000.0, outx);
    float lane = 1.0 - smoothstep(150.0, 320.0, min(abs(laneD.x), abs(laneD.y)));
    float yard = smoothstep(1250.0, 1450.0, ay) * (1.0 - smoothstep(2200.0, 3000.0, ay)) * 0.96;
    // The forecourts run on past the town, behind the grandstands and the paddock.
    yard *= smoothstep(TownX0 - 9000.0, TownX0 - 7000.0, P.x) * (1.0 - smoothstep(TownX1, TownX1 + 2500.0, P.x));
    bare = max(lane * ends, yard);
    dens *= 1.0 - 0.92 * bare;
}
"""

TERRAIN_HLSL = r"""
float3 N = normalize(Nws);
float3 P = WP;
float3 toCam = Cam - P;
float dist = length(toCam);
float3 V = toCam / max(dist, 1.0);
float2 px0 = ddx(P.xy), px1 = ddy(P.xy);
float jpx = length(fwidth(P));
float nearK = 1.0 - smoothstep(6000.0, 11000.0, dist);
float3 b57 = BlendM.Sample(BlendMSampler, P.yx / 5700.0 + 0.31).rgb;
float3 b310 = BlendM.Sample(BlendMSampler, P.xy / 31000.0 + 0.17).rgb;
""" + CANYON_DENSITY_HLSL + r"""
// --- cover
float2 ug = P.xy / GravelTile;
float2 us = float2(P.y, -P.x) / SoilTile;
float4 gv = GravelBC.Sample(GravelBCSampler, ug);
float4 so = SoilBC.Sample(SoilBCSampler, us);
float wg = saturate((b57.b - 0.5) * 1.5 + (b310.r - 0.5) * 1.1 + VC.a * ShoulderGravel + 0.18);
float gb = saturate(((gv.a + wg) - (so.a + 1.0 - wg)) / 0.36 + 0.5);
float4 c = lerp(so, gv, gb);
// Drifted sand: the beds of the washes, and thin veils elsewhere that lie between the stones and have no edge of their own.
float fine = b57.g * 0.6 + b57.r * 0.4;
float bed = smoothstep(0.52, 0.74, VC.r + (fine - 0.5) * 0.30);
float veil = smoothstep(0.42, 0.95, b310.b * 0.55 + fine * 0.45 - VC.a * 0.05);
float ws = max(bed * 0.95, veil * 0.42) * SandAmount;
float sb = smoothstep(-0.20, 0.20, ws * 1.25 - 0.10 - c.a) * 0.9;
float2 uw = P.xy / SandTile;
float2 gw0 = px0 / SandTile, gw1 = px1 / SandTile;
float2 sandN = float2(0.0, 0.0);
[branch] if (sb > 0.004)
{
    c.rgb = lerp(c.rgb, SandBC.SampleGrad(SandBCSampler, uw, gw0, gw1).rgb * SandTint, sb);
    [branch] if (nearK > 0.0) { sandN = (SandN.SampleGrad(SandNSampler, uw, gw0, gw1).xy * 2.0 - 1.0) * SandNormalStrength; }
}
float3 alb = c.rgb * GroundTint;
alb *= 1.0 + (b57.g - 0.5) * 0.26 + (b310.g - 0.5) * 0.24;
alb *= lerp(float3(1.05, 0.97, 0.90), float3(0.97, 1.02, 1.06), b310.r * 0.6 + b57.b * 0.4);
// Silt and wet-weather crust along the foot of the banks; pale gravel bars in the beds.
alb *= 1.0 - 0.20 * bank * (1.0 - bed);
alb *= 1.0 + 0.16 * bed * smoothstep(0.45, 0.62, b57.r);
float rough = lerp(0.95, 0.9, sb);
// --- growth
float4 sc = ScrubM.Sample(ScrubMSampler, P.xy / 6400.0);
float thr = 1.0 - 0.75 * dens;
float flatK = smoothstep(0.88, 0.95, N.z);
float avg = saturate(jpx / 45.0 - 0.5);
float foot = lerp(smoothstep(thr - 0.07, thr + 0.07, sc.r), dens * dens * 0.10, avg) * flatK;
float shade = lerp(smoothstep(thr - 0.16, thr + 0.12, sc.g), dens * dens * 0.20, avg) * flatK;
float farK = smoothstep(FarPlants0, FarPlants1, dist);
// Seen at a low angle a thin stand of grass hides most of the ground behind it.
float graze = farK * dens * saturate(1.0 - V.z * 3.0) * 0.55 * flatK;
alb = lerp(alb, lerp(LitterColor * (0.7 + 0.6 * c.a), GrassColor * lerp(0.85, 1.15, b57.r), farK), max(foot * lerp(0.62, 0.9, farK), graze));
alb *= 1.0 - PlantShade * shade * (1.0 - 0.45 * graze);
// --- trodden ground: fine pale dust, wheel lines down the lanes
[branch] if (bare > 0.01)
{
    float dust = saturate(bare * 1.25 - (c.a - 0.42) * 0.9 - (b57.r - 0.5) * 0.7);
    alb = lerp(alb, DustColor * (0.86 + 0.32 * c.a) * (1.0 + (b57.g - 0.5) * 0.25), dust * 0.78);
    float2 wl = abs(abs(laneD) - 78.0);
    float2 wr = 1.0 - smoothstep(12.0 + jpx * 0.4, 34.0 + jpx, wl);
    alb *= 1.0 - 0.20 * max(wr.x, wr.y) * saturate(1.5 - jpx / 40.0) * bare;
    // Forecourts: the wheel lines of everything that has turned in, pulled along and backed out; tread bars close up.
    float lat = abs(P.y) + 170.0 * sin(P.x * 0.0011) + 60.0 * sin(P.x * 0.0033 + 1.0);
    float turn = abs(P.y) * 0.62 + (P.y > 0.0 ? P.x : -P.x) * 0.55 + 240.0 * sin(P.y * 0.0021);
    float2 tk = abs(abs(frac(float2(lat / 470.0, turn / 1730.0)) - 0.5) * float2(470.0, 1730.0) - 82.0);
    float2 tr = 1.0 - smoothstep(9.0 + jpx * 0.4, 20.0 + jpx, tk);
    tr *= float2(smoothstep(0.46, 0.60, b57.r), smoothstep(0.44, 0.58, b57.b));
    float bars = lerp(1.0, 0.55 + 0.45 * sin((P.x + P.y) * 0.62), saturate(1.0 - jpx / 3.0));
    alb *= 1.0 - 0.26 * max(tr.x, tr.y) * bars * saturate(1.5 - jpx / 30.0) * bare;
}
// --- two-track where trucks have driven beside the road. The vertex alpha is the distance to the centreline (12 m at 1,
// 42 m at 0), so the ruts follow the road; noise makes them wander, stop and split.
[branch] if (VC.a > 0.3 && VC.a < 0.97 && bare < 0.5)
{
    float rd = 1200.0 + (1.0 - VC.a) * 3000.0;
    float wob = (b57.r - 0.5) * 380.0 + (b310.b - 0.5) * 760.0;
    float2 car = abs(float2(rd - 2080.0 - wob, rd - 2420.0 - wob * 0.35));
    float2 d2 = abs(car - 84.0);
    float2 rut = 1.0 - smoothstep(9.0 + jpx * 0.4, 26.0 + jpx, d2);
    rut *= float2(smoothstep(0.47, 0.55, b310.g), smoothstep(0.54, 0.60, b57.b * 0.4 + b310.r * 0.6));
    float r = max(rut.x, rut.y * 0.8) * saturate(1.4 - jpx / 45.0) * (0.55 + 0.9 * c.a);
    alb = lerp(alb, alb * (1.0 - RutAmount), r);
    rough -= 0.10 * r;
}
// --- detail normal
float2 t = (sc.ba * 2.0 - 1.0) * UndulationStrength;
[branch] if (nearK > 0.0)
{
    float2 gn = GravelN.SampleGrad(GravelNSampler, ug, px0 / GravelTile, px1 / GravelTile).xy * 2.0 - 1.0;
    float2 sn = SoilN.SampleGrad(SoilNSampler, us, float2(px0.y, -px0.x) / SoilTile, float2(px1.y, -px1.x) / SoilTile).xy * 2.0 - 1.0;
    float2 dtl = lerp(lerp(float2(-sn.y, sn.x), gn, gb) * GroundNormalStrength, sandN, sb);
    t += dtl * nearK;
}
// --- steep ground
// Where a flat meets a scarp the smoothed normal still points up: the ground's projection from above would smear down the face.
float faceZ = abs(normalize(cross(ddx(P), ddy(P))).z);
float steep = 1.0 - smoothstep(StrataNzMin, StrataNzMax, min(N.z, faceZ + 0.10) + (b57.r - 0.5) * 0.10);
float zz = P.z / 1200.0;
float2 cx = float2(P.y / 4200.0, -zz), cy = float2(P.x / 4200.0, -zz);
float2 g0 = ddx(cx), g1 = ddy(cx), g2 = ddx(cy), g3 = ddy(cy);
float pzx = ddx(P.z) / 17000.0, pzy = ddy(P.z) / 17000.0;
float2 fx = float2(length(px0), abs(ddx(P.z))) / GravelTile, fy = float2(length(px1), abs(ddy(P.z))) / GravelTile;
[branch] if (steep > 0.01)
{
    float2 w = N.xy * N.xy + 1e-4;
    w /= w.x + w.y;
    float wn = (b57.g - 0.5) * 2.0;
//JOINTS
    zz += wn * 0.12;
    float fzx = 1.0 - clamp(frac(zz + faultX / 1200.0), 0.0045, 0.9955);
    float fzy = 1.0 - clamp(frac(zz + faultY / 1200.0), 0.0045, 0.9955);
    float3 st = StrataBC.SampleGrad(StrataBCSampler, float2(cx.x, fzx), g0, g1).rgb * w.x
              + StrataBC.SampleGrad(StrataBCSampler, float2(cy.x, fzy), g2, g3).rgb * w.y;
    // The kit's raw palette (white, violet, red) reads as candy stripes at road scale: pull every band toward one sunburnt
    // sandstone hue, keeping most of its brightness step.
    float ul = dot(st, float3(0.2126, 0.7152, 0.0722));
    float2 cyc = frac(sin(floor(zz) * float2(12.9898, 78.233) + 1.7) * float2(43758.55, 24634.63));   // see the rock master
    st = lerp(st, UnifyColor * pow(max(ul, 1e-3) / 0.28, lerp(UnifyContrast, 0.22, cyc.x)), lerp(StrataUnify, 0.92, cyc.x));
    st *= lerp(0.88, 1.06, cyc.y);
    // Rubble grain laid on the face itself (the ground's own projection would smear down it).
    float2 uf = abs(N.x) > abs(N.y) ? float2(P.y, -P.z) : float2(P.x, -P.z);
    float dl = dot(GravelBC.SampleGrad(GravelBCSampler, uf / GravelTile * 0.55, fx * 0.55, fy * 0.55).rgb, float3(0.2126, 0.7152, 0.0722)) / 0.214;
    st *= 0.6 + 0.4 * dl;
    st *= 1.0 - 0.8 * max(crackX * w.x, crackY * w.y);
    // Below about 60 degrees the bank is a slide of broken rock, not bedded cliff.
    float slide = smoothstep(0.38, 0.62, N.z + (b57.b - 0.5) * 0.45);
    st = lerp(st, RubbleColor * (0.30 + 0.70 * dl * dl) * (0.75 + 0.5 * b57.r), slide);
    // Gullies: water has cut runnels straight down every bank; darker, coarser rubble in them, pale crests between. The runnels
    // lie along the slope whichever way it faces: across it is measured along the nearer two of four directions.
    float az = atan2(N.y, N.x) * 1.27324;                         // eighths of a turn
    float k0 = floor(az);
    float kf = smoothstep(0.3, 0.7, az - k0);
    float2 t0, t1;
    sincos(k0 * 0.785398, t0.y, t0.x);
    sincos((k0 + 1.0) * 0.785398, t1.y, t1.x);
    t0 = float2(-t0.y, t0.x) / 3100.0;
    t1 = float2(-t1.y, t1.x) / 3100.0;
    float2 ga = float2(dot(P.xy, t0), P.z / 17000.0), gy = float2(dot(P.xy, t1), P.z / 17000.0);
    float2 gax = float2(dot(px0, t0), pzx), gay = float2(dot(px1, t0), pzy), gbx = float2(dot(px0, t1), pzx), gby = float2(dot(px1, t1), pzy);
    float gu = lerp(BlendM.SampleGrad(BlendMSampler, ga, gax, gay).r, BlendM.SampleGrad(BlendMSampler, gy, gbx, gby).r, kf);
    float gf = lerp(BlendM.SampleGrad(BlendMSampler, ga * 3.7 + 0.4, gax * 3.7, gay * 3.7).g, BlendM.SampleGrad(BlendMSampler, gy * 3.7 + 0.4, gbx * 3.7, gby * 3.7).g, kf);
    float cut = 1.0 - smoothstep(0.0, 0.11, abs(gu - 0.5));
    st *= (1.0 - GullyAmount * cut) * lerp(0.80, 1.18, smoothstep(0.35, 0.65, gf));
    alb = lerp(alb, st, steep);
    rough = lerp(rough, 0.9, steep);
}
OutN = normalize(N + float3(t, 0.0));
return float4(max(alb * Tint, 0.0), rough);
"""

TERRAIN_HLSL = TERRAIN_HLSL.replace("//JOINTS", joints_hlsl("X", "P.y") + joints_hlsl("Y", "P.x"))

# ----------------------------------------------------------------------------------------- HLSL: adobe

# Mud plaster: the crust texture of the desert floor (straw, grit, hairline cracks) at wall scale, limewash in the instance's
# tint (custom data 0-2), older patches, run-off stains, soil splashed up the foot, and bricks where the plaster has gone.
# UV: 1 unit = 2 m, V counts down from 1 at the wall's foot (the importer flips V). Three samples, one normal.
ADOBE_HLSL = r"""
float h = (1.0 - UV.y) * 2.0;                 // metres above the foot
float u = UV.x * 2.0;
float2 q = floor(OP.xy / 700.0) * 0.173;      // every house its own stains
float2 ut = UV * 0.80;
float3 mud = SoilBC.Sample(SoilBCSampler, ut).rgb;
float d = dot(mud, float3(0.2126, 0.7152, 0.0722)) / 0.231;
float3 b0 = BlendM.Sample(BlendMSampler, float2(u, h) / 7.5 + q).rgb;
float3 b1 = BlendM.Sample(BlendMSampler, float2(u / 2.6, h / 26.0) + q.yx + 0.37).rgb;
float px = max(length(ddx(UV)), length(ddy(UV))) * 200.0;      // cm per pixel
float wall = 1.0 - smoothstep(0.5, 0.8, abs(Nws.z));
float3 wash = float3(I0, I1, I2);
float3 c = Plaster * wash * (0.52 + 0.48 * d);
// Repairs in another bucket of mud, and wash worn thin.
c = lerp(c, Plaster * float3(0.86, 0.80, 0.74) * (0.52 + 0.48 * d), smoothstep(0.46, 0.80, b0.r) * 0.38);
c *= 0.92 + 0.16 * b0.b;
// Run-off below the parapet and under every sill.
c *= 1.0 - 0.24 * smoothstep(0.50, 0.75, b1.g) * wall * smoothstep(0.2, 1.6, h);
// Bare bricks: more of them low down, where the damp gets in.
float br = smoothstep(0.765, 0.785, b0.g + 0.12 * (1.0 - saturate(h / 1.1)) + (d - 1.0) * 0.05) * wall;
float2 bk = float2(u / 0.36, h / 0.115);
bk.x += 0.5 * step(1.0, fmod(floor(bk.y), 2.0));
float2 bf = abs(frac(bk) - 0.5) * 2.0;
float mortar = saturate(max(smoothstep(0.86, 0.94, bf.x), smoothstep(0.70, 0.84, bf.y))) * saturate(1.6 - px / 3.0);
float3 brick = float3(0.30, 0.175, 0.10) * lerp(1.0, wash, 0.6) * (0.85 + 0.35 * frac(sin(dot(floor(bk), float2(12.98, 78.2))) * 4375.5)) * (0.6 + 0.4 * d);
c = lerp(c, lerp(brick, brick * 0.45, mortar), br);
// Soil splashed up the wall by rain.
float sp = (1.0 - smoothstep(0.10, 0.75, h + (b0.g - 0.5) * 0.9)) * wall;
c = lerp(c, float3(0.30, 0.18, 0.095) * (0.5 + 0.5 * d), sp * 0.72);
float2 n = SoilN.Sample(SoilNSampler, ut).xy * 2.0 - 1.0;
OutN = normalize(float3(n * NormalStrength * (1.0 + br), 1.0));
return float4(max(c, 0.0), 0.93);
"""

# ----------------------------------------------------------------------------------------- HLSL: foliage

FOL_BASE_HLSL = r"""
// Desert growth is dusty: most of the paint's green goes, each plant leans toward straw, sage or olive (custom data 4, seeded),
// and the foot of every plant is dark (stems and old growth shade each other; VC.r climbs from 0 at the root).
float l = dot(BC.rgb, float3(0.2126, 0.7152, 0.0722));
float h = frac(Var * 7.0 + 0.13);
float3 dry = l * lerp(float3(1.42, 1.02, 0.50), float3(1.06, 1.06, 0.66), h);
float3 c = lerp(BC.rgb, dry, Dust) * lerp(0.78, 1.16, Var);
c *= Brightness * lerp(RootShade, 1.0, smoothstep(0.0, 0.55, VC.r));
return c * lerp(float3(1.0, 1.0, 1.0), Tint, TintAmount);
"""
FOL_MASK_HLSL = r"""
// Cards seen edge-on fade out instead of reading as slivers (flora MANIFEST).
float f = abs(dot(normalize(V), normalize(Nws)));
float fade = lerp(1.0, smoothstep(EdgeFadeMin, EdgeFadeMax, f), EdgeFade);
return BC.a * fade;
"""
FOL_SSS_HLSL = "return BC.rgb * SubsurfaceColor * SubsurfaceAmount;"
FOL_ROUGH_HLSL = "return saturate(ORM.g * Roughness);"
FOL_AO_HLSL = "return lerp(1.0, ORM.r, AOAmount);"
FOL_WPO_HLSL = r"""
// Flora vertex colour: R = sway weight (0 at the root), G = phase, B = flutter (cards). Pivot-free sway.
float ph = VC.g * 6.2831853 + dot(OP.xy, float2(0.0013, 0.0017));
float k = Wind * WindAmount;
float sway = sin(Time * SwaySpeed + ph) * 0.7 + sin(Time * SwaySpeed * 2.3 + ph * 1.7) * 0.3;
float3 dir = normalize(float3(WindDir.xy, 0.0) + 1e-4);
float3 o = dir * (VC.r * sway * SwayAmp * k);
o += normalize(Nws) * (VC.b * sin(Time * FlutterSpeed + VC.g * 31.0) * FlutterAmp * k);
// Small plants shrink into the ground before their draw distance (custom data 7 = that distance in metres, 0 = never), so
// nothing pops: the terrain paints the same spots from there on.
float grow = CullM > 0.5 ? 1.0 - smoothstep(CullM * 66.0, CullM * 88.0, length(OP - Cam)) : 1.0;
return lerp(OP - WP, o, grow);
"""


# ----------------------------------------------------------------------------------------- textures baked for this game

OWN_TEX_DIR = "/Game/NeonApex/Materials/World/CanyonTex"
# name -> (folder in Game/SourceArt, sRGB, compression, texture group, V clamp)
OWN_TEXTURES = {
    "T_CanyonG_Gravel_BC": ("CanyonGround", True, "TC_BC7", "TEXTUREGROUP_WORLD", False),
    "T_CanyonG_Gravel_N": ("CanyonGround", False, "TC_BC7", "TEXTUREGROUP_WORLD", False),
    "T_CanyonG_Soil_BC": ("CanyonGround", True, "TC_BC7", "TEXTUREGROUP_WORLD", False),
    "T_CanyonG_Soil_N": ("CanyonGround", False, "TC_BC7", "TEXTUREGROUP_WORLD", False),
    "T_CanyonG_Scrub_M": ("CanyonGround", False, "TC_BC7", "TEXTUREGROUP_WORLD", False),
    "T_CanyonG_Verge_BC": ("CanyonGround", True, "TC_BC7", "TEXTUREGROUP_WORLD", False),
    "T_CanyonG_Verge_N": ("CanyonGround", False, "TC_NORMALMAP", "TEXTUREGROUP_WORLD_NORMAL_MAP", False),
    "T_CanyonG_Verge_ORM": ("CanyonGround", False, "TC_MASKS", "TEXTUREGROUP_WORLD", False),
}
# The race camp kit's paint atlases (copies of the asset kit's files; their normals are OpenGL).
for _n in ("Racecamp_BC", "Racecamp_N", "Racecamp_ORM", "Racecamp_E", "BalloonA_BC", "BalloonB_BC", "BalloonC_BC", "Balloon_N", "Balloon_ORM"):
    _k = _n.rsplit("_", 1)[1]
    OWN_TEXTURES["T_Canyon_" + _n] = ("CanyonCamp", _k in ("BC", "E"), {"N": "TC_NORMALMAP", "ORM": "TC_MASKS"}.get(_k, "TC_BC7"),
                                      "TEXTUREGROUP_WORLD_NORMAL_MAP" if _k == "N" else "TEXTUREGROUP_WORLD", False)


def rock_pieces():
    """Game/SourceArt/CanyonRock/rock_pieces.json, written by build_rock.py: name -> {size_cm, mesa}."""
    import json
    import os
    f = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()), "SourceArt", "CanyonRock", "rock_pieces.json")
    try:
        with open(f, "r", encoding="utf-8") as fh:
            return json.load(fh)
    except (OSError, ValueError) as exc:
        error("rock_pieces.json: {}".format(exc))
        return {}


def rock_textures():
    t = {}
    for n, d in rock_pieces().items():
        t["T_CanyonR_{}_N".format(n)] = ("CanyonRock/textures", False, "TC_BC7" if d["mesa"] else "TC_NORMALMAP", "TEXTUREGROUP_WORLD", False)
        t["T_CanyonR_{}_M".format(n)] = ("CanyonRock/textures", False, "TC_BC7", "TEXTUREGROUP_WORLD", False)
    return t


def import_own_textures(ctx, table):
    """Textures from Game/SourceArt that are not part of the asset kit: imported when missing or older than the file, then
    found by name like the kit's."""
    import os
    src_root = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()), "SourceArt")
    content = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir())
    for name, (folder, srgb, comp, group, clamp_v) in sorted(table.items()):
        src = next((f for f in (os.path.join(src_root, folder, name + e) for e in (".png", ".exr")) if os.path.isfile(f)), None)
        path = "{}/{}".format(OWN_TEX_DIR, name)
        disk = os.path.join(content, path[len("/Game/"):] + ".uasset")
        if src and (not os.path.isfile(disk) or os.path.getmtime(disk) < os.path.getmtime(src)):
            task = unreal.AssetImportTask()
            task.set_editor_property("filename", src)
            task.set_editor_property("destination_path", OWN_TEX_DIR)
            task.set_editor_property("destination_name", name)
            task.set_editor_property("automated", True)
            task.set_editor_property("replace_existing", True)
            task.set_editor_property("save", False)
            unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
            tex = unreal.load_asset(path)
            if tex is None:
                error("import of {} failed".format(src))
                continue
            for prop, value in (("srgb", srgb), ("compression_settings", getattr(unreal.TextureCompressionSettings, comp)),
                                ("lod_group", getattr(unreal.TextureGroup, group)), ("max_texture_size", 8192),
                                ("address_x", unreal.TextureAddress.TA_WRAP),
                                ("address_y", unreal.TextureAddress.TA_CLAMP if clamp_v else unreal.TextureAddress.TA_WRAP)):
                tex.set_editor_property(prop, value)
            tex.set_editor_property("flip_green_channel", comp == "TC_NORMALMAP" and not name.startswith(("T_CanyonR_", "T_CanyonG_")))   # object-space maps stay as baked
            if not EAL.save_asset(path, only_if_is_dirty=False):
                error("save failed for {}".format(path))
            log("  imported {}".format(name))
        tex = unreal.load_asset(path)
        if tex is None:
            error("{} missing and no source file".format(name))
            continue
        ctx.imported.cache[name] = tex


# ----------------------------------------------------------------------------------------- graph helpers

def tex_object(w, param, candidates, fallback_path):
    """TextureObjectParameter for a Custom node (sampled as <Pin>.Sample(<Pin>Sampler, uv)). Records its sampler type."""
    name, tex = w.ctx.imported.first_texture(candidates)
    if tex is None:
        tex = unreal.load_asset(fallback_path)
        msg = "{}: no texture for {} (tried {}); engine fallback".format(w.mat.get_name(), param, ", ".join(candidates))
        if any(c in PENDING_GROUP_TEXTURES for c in candidates):
            log(msg + " (its group is not imported yet)")
        else:
            AWM.missing(w.ctx, msg)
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


def world_space_normal(mat):
    AWM.S.set_prop(mat, "tangent_space_normal", False, required=False)  # UE-API-CHECK: bTangentSpaceNormal


def extra_output(node, name, n):
    """A second output on a Custom node (an inout parameter of that name in its HLSL)."""
    co = unreal.CustomOutput()
    co.set_editor_property("output_name", name)
    co.set_editor_property("output_type", AWM.S.out_type(n))
    node.set_editor_property("additional_outputs", [co])


def split_rgb_a(w, src):
    """(rgb, a) component masks of a float4 Custom output."""
    rgb = w.g.expr(unreal.MaterialExpressionComponentMask, *w.pos(0), r=True, g=True, b=True, a=False)
    w.link_any(src, rgb, ("", "Input"))
    alpha = w.g.expr(unreal.MaterialExpressionComponentMask, *w.pos(0), r=False, g=False, b=False, a=True)
    w.link_any(src, alpha, ("", "Input"))
    return rgb, alpha


def p(w, name, default):
    return (name, w.scalar(name, default))


# ----------------------------------------------------------------------------------------- masters

RUBBLE = (0.40, 0.205, 0.115)   # fallen rock: the wall's hue, a little greyer and darker

def build_rock(ctx, mat, w):
    AWM.configure_world(mat, blend="opaque", shading="lit", nanite=True)
    world_space_normal(mat)
    AWM.S.set_prop(mat, "used_with_static_lighting", False, required=False)
    wp, nws, vc = w.wp(), w.vnormal(), w.vcolor()
    t_warp = tex_object(w, "StrataWarp_M", ("T_Canyon_StrataWarp_M",), ENGINE_GREY)
    t_dbc = tex_object(w, "DetailBC", ("T_Canyon_RockDetail_BC",), ENGINE_WHITE)
    t_dn = tex_object(w, "DetailN", ("T_Canyon_RockDetail_N",), ENGINE_FLAT_N)
    t_blend = tex_object(w, "BlendM", ("T_Canyon_SandRock_Blend_M",), ENGINE_GREY)
    t_sbc = tex_object(w, "StrataBC", ("T_Canyon_Strata_BC",), ENGINE_WHITE)
    t_var = tex_object(w, "VarnishM", ("T_Canyon_Varnish_M",), ENGINE_GREY)
    t_sand = tex_object(w, "SandBC", ("T_Canyon_Sand_BC",), ENGINE_WHITE)
    t_sandn = tex_object(w, "SandN", ("T_Canyon_Sand_N",), ENGINE_FLAT_N)

    t_strn = tex_object(w, "StrataN", ("T_Canyon_Strata_N",), ENGINE_FLAT_N)
    offz = w.scalar("StrataOffsetZ", 0.0)
    period = w.scalar("StrataPeriod", 1200.0)
    tile_u = w.scalar("StrataTileU", 4200.0)
    doff = w.scalar("DetailOffset", 100.0)
    dtile = w.scalar("DetailTile", 400.0)
    tsharp = w.scalar("TriplanarSharpness", 3.0)
    lummean = w.scalar("DetailLumMean", 0.2902)
    sand_tile = w.scalar("SandTile", 400.0)
    bomb_tile = w.scalar("SandBombTile", 1300.0)
    bomb_rot = w.scalar("SandBombRotation", 8.0)
    bomb_scale = w.scalar("SandBombScale", 1.0)
    rubble = w.scalar("RubbleAmount", 0.0)

    near = w.scalar("NearDetail", 1.0)
    near_tile = w.scalar("NearTile", 97.0)
    terms = w.custom("CanyonRockTerms", ROCK_TERMS_HLSL, [
        ("Cam", w.cam()), ("NearDetail", near), ("NearTile", near_tile),
        ("WP", wp), ("Nws", nws), ("VC", vc), ("Warp", t_warp), ("DetailBC", t_dbc), ("BlendM", t_blend),
        ("StrataOffsetZ", offz), p(w, "StrataWarp", 35.0), p(w, "StrataWarpTile", 4800.0),
        p(w, "StrataWarpGroundFade", 100.0), ("DetailTile", dtile), ("DetailOffset", doff), ("TriplanarSharpness", tsharp),
        ("DetailLumMean", lummean), p(w, "SandNzMin", 0.68), p(w, "SandNzMax", 0.92), p(w, "SandBreakup", 0.22),
        p(w, "SandBreakupTile", 1600.0), p(w, "SandHeightInfluence", 0.4), p(w, "SandSharpness", 1.7),
        p(w, "SandGateMin", 0.55), p(w, "SandGateMax", 0.75), p(w, "SandTrueNormalMargin", 0.12),
        p(w, "SandAmount", 1.0)], 4, col=3)
    color = w.custom("CanyonRockColor", ROCK_COLOR_HLSL, [
        ("WP", wp), ("Nws", nws), ("VC", vc), ("T", terms), ("StrataBC", t_sbc), ("Varnish", t_var),
        ("BlendM", t_blend), ("SandBC", t_sand),
        ("StrataPeriod", period), ("StrataTileU", tile_u), ("StrataOffsetZ", offz), p(w, "StrataBlendSharpness", 2.0),
        p(w, "StrataTopU", 0.2777), p(w, "VarnishTileU", 3400.0), p(w, "VarnishOffset", 150.0), ("FlatMin", w.scalar("StrataTopFlatNzMin", 0.8)),
        ("FlatMax", w.scalar("StrataTopFlatNzMax", 0.97)), ("TopBias", w.scalar("StrataTopBias", 5.0)),
        p(w, "DetailAlbedoStrength", 0.55), ("DetailLumMean", lummean), p(w, "RoughnessOffset", 0.0),
        p(w, "MacroTile", 4800.0), p(w, "MacroStrength", 0.12), p(w, "VarnishStrength", 0.9),
        ("VarnishColor", w.vector("VarnishColor", "#2B1B15")),
        p(w, "VarnishDarken", 0.25), p(w, "VarnishRoughness", 0.58),
        ("SandTile", sand_tile), ("SandBombTile", bomb_tile), ("SandBombRotation", bomb_rot),
        ("SandBombScale", bomb_scale), ("SandTint", w.vector("SandTint", (1.0, 1.0, 1.0))),
        p(w, "StrataUnify", 0.90), p(w, "UnifyContrast", 0.34), p(w, "CycleTone", 1.0), ("UnifyColor", w.vector("UnifyColor", (0.46, 0.205, 0.105))),
        p(w, "JointWidth", 1100.0), p(w, "JointFault", 0.0), p(w, "JointStrength", 0.6), p(w, "HueVariation", 1.0),
        ("RubbleAmount", rubble), ("RubbleColor", w.vector("RubbleColor", RUBBLE)),
        p(w, "SandRoughness", 0.9), ("Tint", w.vector("Tint", (1.0, 1.0, 1.0))), p(w, "Saturation", 1.0)], 4, col=1)
    normal = w.custom("CanyonRockNormal", ROCK_NORMAL_HLSL, [
        ("Cam", w.cam()), ("NearDetail", near), ("NearTile", near_tile), ("WP", wp), ("Nws", nws), ("T", terms), ("DetailN", t_dn), ("SandN", t_sandn), ("BlendM", t_blend),
        ("StrataN", t_strn), ("StrataPeriod", period), ("StrataTileU", tile_u), ("StrataOffsetZ", offz),
        p(w, "StrataNormalStrength", 1.0), ("DetailOffset", doff),
        ("DetailTile", dtile), ("TriplanarSharpness", tsharp), p(w, "DetailNormalStrength", 1.5),
        ("SandTile", sand_tile), ("SandBombTile", bomb_tile), ("SandBombRotation", bomb_rot),
        ("RubbleAmount", rubble),
        ("SandBombScale", bomb_scale), p(w, "SandNormalStrength", 1.0)], 3, col=1)
    mask, rmask = split_rgb_a(w, color)
    w.out(mask, "MP_BASE_COLOR")
    w.out(rmask, "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.35), "MP_SPECULAR")
    w.out(w.scalar("Metallic", 0.0), "MP_METALLIC")
    w.out(normal, "MP_NORMAL")


def instance_axis(w, axis):
    """The object's X / Y / Z axis in the world, worked out per vertex (instances included)."""
    v = w.g.expr(unreal.MaterialExpressionConstant3Vector, *w.pos(7))
    v.set_editor_property("constant", unreal.LinearColor(*[1.0 if i == axis else 0.0 for i in range(3)] + [0.0]))
    t = w.g.expr(unreal.MaterialExpressionTransform, *w.pos(6))
    t.set_editor_property("transform_source_type", unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_INSTANCE)
    t.set_editor_property("transform_type", unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD)
    w.link_any(v, t, ("", "Input"))
    return t


def build_face(ctx, mat, w, full_n=False):
    AWM.configure_world(mat, blend="opaque", shading="lit", nanite=False)
    world_space_normal(mat)
    AWM.S.set_prop(mat, "used_with_static_lighting", False, required=False)
    xy = w.custom("FaceAxes", "return float4(X.xy, Y.xy);", [("X", instance_axis(w, 0)), ("Y", instance_axis(w, 1))], 4, col=5)
    xyi = w.g.expr(unreal.MaterialExpressionVertexInterpolator, *w.pos(4))
    w.link_any(xy, xyi, ("", "VS", "Input"))
    zs = w.custom("FaceScaleZ", "return length(Z);", [("Z", instance_axis(w, 2))], 1, col=5)
    zsi = w.g.expr(unreal.MaterialExpressionVertexInterpolator, *w.pos(4))
    w.link_any(zs, zsi, ("", "VS", "Input"))
    first = "T_CanyonR_Mesa_Anvil" if full_n else "T_CanyonR_Cliff_40m_P30_A"
    node = w.custom("CanyonFace", FACE_HLSL.replace("FULL_N", "1" if full_n else "0"), [
        ("UV", w.uv(0)), ("WP", w.wp()), ("Nws", w.vnormal()), ("VC", w.vcolor()), ("Cam", w.cam()), ("XY", xyi), ("Zs", zsi), ("Var", w.cd(4)),
        ("BakeN", tex_object(w, "BakeN", (first + "_N",), ENGINE_WHITE if full_n else ENGINE_FLAT_N)),
        ("BakeM", tex_object(w, "BakeM", (first + "_M",), ENGINE_WHITE)),
        ("DetailBC", tex_object(w, "DetailBC", ("T_Canyon_RockDetail_BC",), ENGINE_WHITE)),
        ("DetailN", tex_object(w, "DetailN", ("T_Canyon_RockDetail_N",), ENGINE_FLAT_N)),
        ("BlendM", tex_object(w, "BlendM", ("T_Canyon_SandRock_Blend_M",), ENGINE_GREY)),
        ("Size", w.custom("FaceSize", "return float2(SizeU, SizeV);", [p(w, "SizeU", 4100.0), p(w, "SizeV", 4000.0)], 2, col=4)),
        p(w, "MacroTile", 9000.0), p(w, "MacroStrength", 0.12), p(w, "InstanceTone", 0.25),
        ("RockColor", w.vector("RockColor", (0.46, 0.205, 0.105))), ("PaleColor", w.vector("PaleColor", (0.62, 0.36, 0.205))),
        ("DeepColor", w.vector("DeepColor", (0.31, 0.115, 0.062))), ("VarnishColor", w.vector("VarnishColor", (0.115, 0.058, 0.042))),
        ("DustColor", w.vector("DustColor", (0.47, 0.30, 0.175))), p(w, "DustAmount", 1.0), p(w, "FootDust", 160.0),
        p(w, "DetailTile", 400.0), p(w, "NearRatio", 4.1), p(w, "DetailLumMean", 0.2902), p(w, "DetailAlbedo", 0.8), p(w, "DetailNormal", 1.1),
        p(w, "VarnishStrength", 0.72), p(w, "CrackStrength", 0.72), p(w, "OcclusionInColor", 0.45),
        ("Tint", w.vector("Tint", (1.0, 1.0, 1.0)))], 4, col=1)
    outs = []
    for name, n in (("OutN", 3), ("Ao", 1)):
        co = unreal.CustomOutput()
        co.set_editor_property("output_name", name)
        co.set_editor_property("output_type", AWM.S.out_type(n))
        outs.append(co)
    node.set_editor_property("additional_outputs", outs)
    rgb, rough = split_rgb_a(w, node)
    w.out(rgb, "MP_BASE_COLOR")
    w.out(rough, "MP_ROUGHNESS")
    w.out((node, "Ao"), "MP_AMBIENT_OCCLUSION")
    w.out(w.scalar("Specular", 0.3), "MP_SPECULAR")
    w.out((node, "OutN"), "MP_NORMAL")


def build_face_mesa(ctx, mat, w):
    build_face(ctx, mat, w, True)


def build_sand(ctx, mat, w):
    AWM.configure_world(mat, blend="opaque", shading="lit", nanite=True)
    world_space_normal(mat)
    wp, nws = w.wp(), w.vnormal()
    t_sand = tex_object(w, "SandBC", ("T_Canyon_Sand_BC",), ENGINE_WHITE)
    t_sandn = tex_object(w, "SandN", ("T_Canyon_Sand_N",), ENGINE_FLAT_N)
    t_blend = tex_object(w, "BlendM", ("T_Canyon_SandRock_Blend_M",), ENGINE_GREY)
    t_dune = tex_object(w, "DuneN", ("T_Canyon_DuneRipple_N",), ENGINE_FLAT_N)
    sand_tile = w.scalar("SandTile", 400.0)
    bomb_tile = w.scalar("SandBombTile", 1300.0)
    bomb_rot = w.scalar("SandBombRotation", 8.0)
    bomb_scale = w.scalar("SandBombScale", 1.0)
    color = w.custom("CanyonSandColor", SAND_COLOR_HLSL, [
        ("WP", wp), ("Nws", nws), ("SandBC", t_sand), ("BlendM", t_blend), ("SandTile", sand_tile),
        ("SandBombTile", bomb_tile), ("SandBombRotation", bomb_rot), ("SandBombScale", bomb_scale),
        p(w, "MacroTile", 4000.0), p(w, "MacroStrength", 0.34), p(w, "PatchTile", 800.0),
        ("PatchTint", w.vector("PatchTint", (0.86, 0.74, 0.66))), p(w, "PatchStrength", 0.35),
        p(w, "Roughness", 0.9), ("Tint", w.vector("Tint", (1.0, 1.0, 1.0)))], 4, col=1)
    tangent = w.g.expr(unreal.MaterialExpressionVertexTangentWS, *w.pos(7))
    normal = w.custom("CanyonSandNormal", SAND_NORMAL_HLSL, [
        ("WP", wp), ("Nws", nws), ("UV", w.uv(0)), ("TangentWS", tangent), ("SandN", t_sandn), ("BlendM", t_blend),
        ("DuneN", t_dune), ("SandTile", sand_tile), ("SandBombTile", bomb_tile), ("SandBombRotation", bomb_rot),
        ("SandBombScale", bomb_scale), p(w, "RippleNormalStrength", 1.0), p(w, "DuneNormalStrength", 0.0)], 3, col=1)
    mask, rmask = split_rgb_a(w, color)
    w.out(mask, "MP_BASE_COLOR")
    w.out(rmask, "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.35), "MP_SPECULAR")
    w.out(normal, "MP_NORMAL")


def build_foliage(ctx, mat, w):
    AWM.configure_world(mat, blend="masked", shading="lit", two_sided=True, nanite=True)
    AWM.S.set_prop(mat, "shading_model", AWM.S.enum_value(unreal.MaterialShadingModel, "MSM_TWO_SIDED_FOLIAGE"))
    AWM.S.set_prop(mat, "opacity_mask_clip_value", 0.4, required=False)
    AWM.S.set_prop(mat, "tangent_space_normal", True, required=False)
    uv = w.uv(0)
    bc = w.tex("FoliageBC", ("T_Canyon_Foliage_BC",), uv, (0.43, 0.47, 0.28, 1.0))
    nrm = w.tex("FoliageN", ("T_Canyon_Foliage_N",), uv, (0.0, 0.0, 1.0, 1.0))
    orm = w.tex("FoliageORM", ("T_Canyon_Foliage_ORM",), uv, (1.0, 0.62, 0.0, 1.0))
    cam = w.g.expr(unreal.MaterialExpressionCameraVectorWS, *w.pos(7))
    # The instance's own pivot (ObjectPositionWS is the whole component's).
    zero = w.g.expr(unreal.MaterialExpressionConstant3Vector, *w.pos(7))
    opos = w.g.expr(unreal.MaterialExpressionTransformPosition, *w.pos(6))
    opos.set_editor_property("transform_source_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_INSTANCE)
    opos.set_editor_property("transform_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_WORLD)
    w.link_any(zero, opos, ("", "Input"))
    base = w.custom("FoliageBase", FOL_BASE_HLSL, [
        ("BC", bc), ("Var", w.cd(4)), ("VC", w.vcolor()), p(w, "Dust", 0.40), p(w, "Brightness", 0.66), p(w, "RootShade", 0.36),
        ("Tint", w.vector("Tint", (1.0, 1.0, 1.0))), p(w, "TintAmount", 0.0)], 3, col=1)
    maskv = w.custom("FoliageMask", FOL_MASK_HLSL, [
        ("BC", bc), ("V", cam), ("Nws", w.vnormal()), p(w, "EdgeFade", 1.0), p(w, "EdgeFadeMin", 0.05),
        p(w, "EdgeFadeMax", 0.3)], 1, col=1)
    sss = w.custom("FoliageSSS", FOL_SSS_HLSL, [
        ("BC", bc), ("SubsurfaceColor", w.vector("SubsurfaceColor", (0.8, 0.78, 0.5))),
        p(w, "SubsurfaceAmount", 0.35)], 3, col=1)
    rough = w.custom("FoliageRough", FOL_ROUGH_HLSL, [("ORM", orm), p(w, "Roughness", 1.0)], 1, col=1)
    ao = w.custom("FoliageAO", FOL_AO_HLSL, [("ORM", orm), p(w, "AOAmount", 1.0)], 1, col=1)
    wpo = w.custom("FoliageWind", FOL_WPO_HLSL, [
        ("VC", w.vcolor()), ("OP", opos), ("WP", w.wp()), ("Cam", w.cam()), ("CullM", w.cd(7)), ("Nws", w.vnormal()), ("Time", w.time()), ("Wind", w.mpc("WindStrength")),
        p(w, "WindAmount", 1.0), p(w, "SwaySpeed", 1.3), p(w, "SwayAmp", 6.0), p(w, "FlutterSpeed", 7.0),
        p(w, "FlutterAmp", 0.8), ("WindDir", w.vector("WindDir", (1.0, 0.35, 0.0)))], 3, col=1)
    w.out(base, "MP_BASE_COLOR")
    w.out(maskv, "MP_OPACITY_MASK")
    w.out(sss, "MP_SUBSURFACE_COLOR")
    w.out(rough, "MP_ROUGHNESS")
    w.out(ao, "MP_AMBIENT_OCCLUSION")
    w.out(w.custom("FoliageNormal", "return normalize(N.xyz);", [("N", nrm)], 3, col=1), "MP_NORMAL")
    w.out(wpo, "MP_WORLD_POSITION_OFFSET")


GRASS_HLSL = r"""
// Bunch grass: dark at the root, straw in the middle, bleached tips; a few blades still green, every tuft its own bucket.
float t = 1.0 - UV.y;
float3 mid = lerp(MidColor, float3(0.235, 0.215, 0.085), step(0.80, frac(Var * 3.7 + 0.2)) * 0.8);
float3 c = lerp(RootColor, mid, smoothstep(0.0, 0.42, t));
c = lerp(c, TipColor, smoothstep(0.55, 1.0, t));
c *= lerp(0.74, 1.18, frac(UV.x * 5.3 + Var)) * lerp(0.82, 1.12, Var);
// Blades are lit as the mound they form, not each as a card: mostly the ground's normal, a little of their own.
OutN = normalize(normalize(Nws) * 0.45 + float3(0.0, 0.0, 1.0));
return float4(c, 0.35 + 0.65 * t);
"""


def build_grass(ctx, mat, w):
    AWM.configure_world(mat, blend="opaque", shading="lit", two_sided=True, nanite=False)
    AWM.S.set_prop(mat, "shading_model", AWM.S.enum_value(unreal.MaterialShadingModel, "MSM_TWO_SIDED_FOLIAGE"))
    world_space_normal(mat)
    node = w.custom("GrassBlades", GRASS_HLSL, [
        ("UV", w.uv(0)), ("Var", w.cd(4)), ("Nws", w.vnormal()), ("RootColor", w.vector("RootColor", (0.105, 0.070, 0.034))),
        ("MidColor", w.vector("MidColor", (0.34, 0.245, 0.105))), ("TipColor", w.vector("TipColor", (0.52, 0.41, 0.215)))], 4, col=1)
    extra_output(node, "OutN", 3)
    rgb, ao = split_rgb_a(w, node)
    w.out(rgb, "MP_BASE_COLOR")
    w.out(ao, "MP_AMBIENT_OCCLUSION")
    w.out(w.custom("GrassSSS", "return C * 0.55;", [("C", rgb)], 3, col=1), "MP_SUBSURFACE_COLOR")
    w.out(w.scalar("Roughness", 0.75), "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.2), "MP_SPECULAR")
    w.out((node, "OutN"), "MP_NORMAL")
    zero = w.g.expr(unreal.MaterialExpressionConstant3Vector, *w.pos(7))
    opos = w.g.expr(unreal.MaterialExpressionTransformPosition, *w.pos(6))
    opos.set_editor_property("transform_source_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_INSTANCE)
    opos.set_editor_property("transform_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_WORLD)
    w.link_any(zero, opos, ("", "Input"))
    vc = w.custom("GrassSway", "float t = 1.0 - UV.y; return float3(t * t, UV.x, 0.0);", [("UV", w.uv(0))], 3, col=3)
    w.out(w.custom("GrassWind", FOL_WPO_HLSL, [
        ("VC", vc), ("OP", opos), ("WP", w.wp()), ("Cam", w.cam()), ("CullM", w.cd(7)), ("Nws", w.vnormal()), ("Time", w.time()), ("Wind", w.mpc("WindStrength")),
        p(w, "WindAmount", 1.0), p(w, "SwaySpeed", 1.7), p(w, "SwayAmp", 7.0), p(w, "FlutterSpeed", 7.0), p(w, "FlutterAmp", 0.0),
        ("WindDir", w.vector("WindDir", (1.0, 0.35, 0.0)))], 3, col=1), "MP_WORLD_POSITION_OFFSET")


def build_rock_far(ctx, mat, w):
    AWM.configure_world(mat, blend="opaque", shading="lit", nanite=True)
    world_space_normal(mat)
    color = w.custom("CanyonRockFar", ROCK_FAR_HLSL, [
        ("Var", w.cd(4)), p(w, "InstanceTone", 0.0),
        ("WP", w.wp()), ("Nws", w.vnormal()), ("VC", w.vcolor()),
        ("Warp", tex_object(w, "StrataWarp_M", ("T_Canyon_StrataWarp_M",), ENGINE_GREY)),
        ("StrataBC", tex_object(w, "StrataBC", ("T_Canyon_Strata_BC",), ENGINE_WHITE)),
        ("Varnish", tex_object(w, "VarnishM", ("T_Canyon_Varnish_M",), ENGINE_GREY)),
        ("DetailBC", tex_object(w, "DetailBC", ("T_Canyon_RockDetail_BC",), ENGINE_WHITE)),
        ("BlendM", tex_object(w, "BlendM", ("T_Canyon_SandRock_Blend_M",), ENGINE_GREY)),
        p(w, "StrataOffsetZ", 0.0), p(w, "StrataPeriod", 1200.0), p(w, "StrataTileU", 4200.0),
        p(w, "StrataTopU", 0.2777), p(w, "StrataWarp", 35.0), p(w, "StrataWarpTile", 4800.0),
        p(w, "VarnishTileU", 3400.0), p(w, "VarnishOffset", 150.0), p(w, "VarnishStrength", 0.9),
        ("VarnishColor", w.vector("VarnishColor", "#2B1B15")),
        p(w, "VarnishDarken", 0.25), p(w, "DetailTile", 400.0), p(w, "DetailLumMean", 0.2902),
        p(w, "DetailAlbedoStrength", 0.33), p(w, "MacroTile", 4800.0), p(w, "MacroStrength", 0.12),
        p(w, "StrataUnify", 0.90), p(w, "UnifyContrast", 0.34), p(w, "CycleTone", 1.0), ("UnifyColor", w.vector("UnifyColor", (0.46, 0.205, 0.105))),
        p(w, "JointWidth", 1100.0), p(w, "JointFault", 0.0), p(w, "JointStrength", 0.6), p(w, "HueVariation", 1.0),
        p(w, "RubbleAmount", 0.0), p(w, "RubbleForce", 0.0), ("RubbleColor", w.vector("RubbleColor", RUBBLE)),
        p(w, "SandAmount", 1.0), ("SandFarColor", w.vector("SandFarColor", "#C99A6A")),
        ("Tint", w.vector("Tint", (1.0, 1.0, 1.0))), p(w, "Saturation", 1.0)], 4, col=1)
    rgb, rough = split_rgb_a(w, color)
    w.out(rgb, "MP_BASE_COLOR")
    w.out(rough, "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.35), "MP_SPECULAR")
    w.out(w.custom("CanyonRockFarN", "return normalize(Nws);", [("Nws", w.vnormal())], 3, col=1), "MP_NORMAL")


def build_terrain(ctx, mat, w):
    AWM.configure_world(mat, blend="opaque", shading="lit", nanite=False)
    world_space_normal(mat)
    vc = w.vcolor()
    # The colour node's output is a float3, so ask for RGBA explicitly (alpha = road proximity).
    vca = w.custom("TerrainVC", "return float4(C, A);", [("C", vc), ("A", (vc, "A"))], 4, col=5)
    node = w.custom("CanyonTerrain", TERRAIN_HLSL, [
        ("WP", w.wp()), ("Nws", w.vnormal()), ("VC", vca), ("Cam", w.cam()),
        ("BlendM", tex_object(w, "BlendM", ("T_Canyon_SandRock_Blend_M",), ENGINE_GREY)),
        ("GravelBC", tex_object(w, "GravelBC", ("T_CanyonG_Gravel_BC",), ENGINE_WHITE)),
        ("GravelN", tex_object(w, "GravelN", ("T_CanyonG_Gravel_N",), ENGINE_WHITE)),
        ("SoilBC", tex_object(w, "SoilBC", ("T_CanyonG_Soil_BC",), ENGINE_WHITE)),
        ("SoilN", tex_object(w, "SoilN", ("T_CanyonG_Soil_N",), ENGINE_WHITE)),
        ("ScrubM", tex_object(w, "ScrubM", ("T_CanyonG_Scrub_M",), ENGINE_WHITE)),
        ("SandBC", tex_object(w, "SandBC", ("T_Canyon_Sand_BC",), ENGINE_WHITE)),
        ("SandN", tex_object(w, "SandN", ("T_Canyon_Sand_N",), ENGINE_FLAT_N)),
        ("StrataBC", tex_object(w, "StrataBC", ("T_Canyon_Strata_BC",), ENGINE_WHITE)),
        p(w, "SandTile", 520.0), p(w, "GravelTile", 460.0), p(w, "SoilTile", 560.0),
        ("GroundTint", w.vector("GroundTint", (1.26, 1.30, 1.36))), ("SandTint", w.vector("SandTint", (0.92, 0.95, 0.98))),
        ("LitterColor", w.vector("LitterColor", (0.20, 0.135, 0.07))), ("GrassColor", w.vector("GrassColor", (0.36, 0.27, 0.115))),
        ("DustColor", w.vector("DustColor", (0.43, 0.285, 0.165))), p(w, "TownX0", 1e7), p(w, "TownX1", -1e7),
        p(w, "SandAmount", 1.0), p(w, "ShoulderGravel", 0.75), p(w, "PlantShade", 0.55), p(w, "FarPlants0", 6000.0), p(w, "FarPlants1", 10500.0),
        p(w, "SandNormalStrength", 0.8), p(w, "GroundNormalStrength", 1.0), p(w, "UndulationStrength", 0.075), p(w, "RutAmount", 0.42),
        p(w, "StrataUnify", 0.90), p(w, "UnifyContrast", 0.34), ("UnifyColor", w.vector("UnifyColor", (0.46, 0.205, 0.105))),
        p(w, "JointWidth", 1300.0), p(w, "JointFault", 40.0), ("RubbleColor", w.vector("RubbleColor", RUBBLE)),
        p(w, "GullyAmount", 0.5), p(w, "StrataNzMin", 0.80), p(w, "StrataNzMax", 0.90),
        ("Tint", w.vector("Tint", (1.0, 1.0, 1.0)))], 4, col=1)
    extra_output(node, "OutN", 3)
    rgb, rough = split_rgb_a(w, node)
    w.out(rgb, "MP_BASE_COLOR")
    w.out(rough, "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.25), "MP_SPECULAR")
    w.out((node, "OutN"), "MP_NORMAL")


def build_adobe(ctx, mat, w):
    AWM.configure_world(mat, blend="opaque", shading="lit", nanite=True)
    node = w.custom("CanyonAdobe", ADOBE_HLSL, [
        ("UV", w.uv(0)), ("Nws", w.vnormal()), ("OP", w.g.expr(unreal.MaterialExpressionObjectPositionWS, *w.pos(7))),
        ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)),
        ("SoilBC", tex_object(w, "SoilBC", ("T_CanyonG_Soil_BC",), ENGINE_WHITE)), ("SoilN", tex_object(w, "SoilN", ("T_CanyonG_Soil_N",), ENGINE_WHITE)),
        ("BlendM", tex_object(w, "BlendM", ("T_Canyon_SandRock_Blend_M",), ENGINE_GREY)),
        ("Plaster", w.vector("Plaster", (0.47, 0.315, 0.195))), p(w, "NormalStrength", 0.7)], 4, col=1)
    extra_output(node, "OutN", 3)
    rgb, rough = split_rgb_a(w, node)
    w.out(rgb, "MP_BASE_COLOR")
    w.out(rough, "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.25), "MP_SPECULAR")
    w.out((node, "OutN"), "MP_NORMAL")


# Overhead wires and moorings. A wire is thinner than a pixel from about 15 m on, and what is left of it breaks into dashes. The
# tube is pushed out until it covers MinPixels, and its opacity falls by as much as it was widened: a line that gets fainter with
# distance, never a dotted one. Radius must be the mesh's true radius (outpost wire 1.56 cm, pylon span 3 to 6 cm).
WIRE_WPO_HLSL = r"""
float px = length(P - Cam) * 2.0 * View.ViewSizeAndInvSize.z / max(View.ViewToClip[0][0], 0.1);
return normalize(Nws) * max(px * 0.5 * MinPixels - Radius, 0.0);
"""
WIRE_OPACITY_HLSL = r"""
float d = length(P - Cam);
float px = d * 2.0 * View.ViewSizeAndInvSize.z / max(View.ViewToClip[0][0], 0.1);
float cover = saturate(2.0 * Radius / max(px * MinPixels, 0.001));
return pow(cover, 0.7) * 0.92 * (1.0 - smoothstep(FadeStart, FadeEnd, d));
"""


def build_wire(ctx, mat, w):
    AWM.configure_world(mat, blend="translucent", shading="unlit")
    radius, minpx = w.scalar("Radius", 1.56), w.scalar("MinPixels", 1.9)
    w.out(w.vector("Color", (0.012, 0.010, 0.009)), "MP_EMISSIVE_COLOR")
    w.out(w.custom("WireOpacity", WIRE_OPACITY_HLSL, [("P", w.wp()), ("Cam", w.cam()), ("Radius", radius), ("MinPixels", minpx),
                                                     p(w, "FadeStart", 45000.0), p(w, "FadeEnd", 110000.0)], 1, col=1), "MP_OPACITY")
    w.out(w.custom("WireWiden", WIRE_WPO_HLSL, [("P", w.wp()), ("Cam", w.cam()), ("Nws", w.vnormal()), ("Radius", radius), ("MinPixels", minpx)], 3, col=1),
          "MP_WORLD_POSITION_OFFSET")


MASTERS = ((ROCK, build_rock), (ROCK_FAR, build_rock_far), (SAND, build_sand), (TERRAIN, build_terrain), (ADOBE, build_adobe),
           (FOLIAGE, build_foliage), (GRASS, build_grass), (FACE, build_face), (FACE_MESA, build_face_mesa), (WIRE, build_wire))
REUSED = (KIT_SURFACE, KIT_MASKED, NEON, ROAD_DECAL)


def register_existing_master(ctx, name):
    """ctx.masters entry for a master built earlier in this setup run (city kit / road detail scripts)."""
    path = AWM.asset_obj_path(AWM.WORLD_DIR, name)
    if not EAL.does_asset_exist(path.split(".")[0]):
        return False
    mat = EAL.load_asset(path)
    if mat is None:
        return False
    tex = {}
    try:
        for pname in MEL.get_texture_parameter_names(mat):
            st = None
            try:
                t = MEL.get_material_default_texture_parameter_value(mat, pname)
                st = AWM.sampler_for(t) if t is not None else None
            except Exception:  # noqa: BLE001
                st = None
            tex[str(pname)] = st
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

ROCK_TEX = {"StrataBC": "T_Canyon_Strata_BC", "VarnishM": "T_Canyon_Varnish_M", "StrataWarp_M": "T_Canyon_StrataWarp_M",
            "DetailBC": "T_Canyon_RockDetail_BC", "DetailN": "T_Canyon_RockDetail_N", "BlendM": "T_Canyon_SandRock_Blend_M",
            "SandBC": "T_Canyon_Sand_BC", "SandN": "T_Canyon_Sand_N"}
SAND_TEX = {"SandBC": "T_Canyon_Sand_BC", "SandN": "T_Canyon_Sand_N", "BlendM": "T_Canyon_SandRock_Blend_M"}


def kit_surface(name, bc=None, n=None, orm=None, rough=1.0, color=(1.0, 1.0, 1.0), normal=1.0, req=None, metal=0.0,
                metal_scale=0.0, e=None, emis=0.0, masked=False, clip=0.4, spec=0.4, macro=0.0):
    """City-kit surface MI without its city extras (no wetness, streaks or grime in the desert)."""
    s = {"UVScale": 1.0, "BaseTexAmount": 1.0 if bc else 0.0, "ORMAmount": 1.0 if orm else 0.0, "Roughness": rough,
         "Metallic": metal, "MetallicScale": metal_scale, "AOAmount": 1.0, "Specular": spec, "EmissiveStrength": emis,
         "NeonResponse": 0.0, "WetAmount": 0.0, "StreakAmount": 0.0, "MacroVariation": macro, "GrimeAmount": 0.0}
    t = {}
    if bc:
        t["KitBC"] = bc
    if orm:
        t["KitORM"] = orm
    if e:
        t["KitE"] = e
    v = {"Color": color}
    if masked:      # netting and chain-link only: they turn into a dithered veil once a wire is under a pixel
        s.update({"AlphaClip": clip, "MaskFromEmissive": 0.0, "SubsurfaceAmount": 0.0, "Opacity": 1.0, "NetFade": 1.0, "NetTexels": 1024.0, "NetGain": 0.3})
        v["NetMin"] = (-1000.0, -1000.0, 0.0)
    else:
        s.update({"NormalStrength": normal if n else 0.0, "NormalUVScale": 1.0})
        if n:
            t["KitN"] = n
    return AWM.mi(name, KIT_MASKED if masked else KIT_SURFACE, s, v, t, {"UseKitE": bool(e)}, req)


def tset(base, *parts):
    """("T_Canyon_X_BC", "T_Canyon_X_N", "T_Canyon_X_ORM") for kit_surface(*tset("X"))."""
    return tuple("T_Canyon_{}_{}".format(base, k) for k in (parts or ("BC", "N", "ORM")))


# Textures of canyon groups still pending review (ground): a fallback for them is expected, not a warning.
PENDING_GROUP_TEXTURES = ("T_Canyon_DuneRipple_N", "T_Canyon_DecalSand_BC", "T_Canyon_DecalMud_BC")
FAR_TEX = {k: ROCK_TEX[k] for k in ("StrataBC", "VarnishM", "StrataWarp_M", "DetailBC", "BlendM")}
TERRAIN_TEX = {"StrataBC": "T_Canyon_Strata_BC", "BlendM": "T_Canyon_SandRock_Blend_M", "SandBC": "T_Canyon_Sand_BC", "SandN": "T_Canyon_Sand_N",
               "GravelBC": "T_CanyonG_Gravel_BC", "GravelN": "T_CanyonG_Gravel_N", "SoilBC": "T_CanyonG_Soil_BC", "SoilN": "T_CanyonG_Soil_N",
               "ScrubM": "T_CanyonG_Scrub_M"}


BOULDERS = "environment_canyon_boulders"


def mi_specs():
    m = AWM.mi
    specs = [
        # Hoodoos and the arch: bands that belong to the walls round them, not a layer cake.
        m("MI_W_Canyon_Rock", ROCK, {"CycleTone": 0.35, "UnifyContrast": 0.20, "StrataUnify": 0.93}, None, dict(ROCK_TEX)),
        # Close-up trim (README): same strata colour, full detail, stronger normal, no sand, varnish 0.5.
        m("MI_W_Canyon_RockDetail", ROCK, {"DetailAlbedoStrength": 0.9, "DetailNormalStrength": 1.5, "VarnishStrength": 0.5,
                                           "SandAmount": 0.0}, None, dict(ROCK_TEX)),
        # Distance variant (materials.json M_Canyon_Rock_Far): bound to LOD2+ of the formations
        # (apex_bind_slots.py) and set by the C++ placement on far instances.
        m("MI_W_Canyon_Rock_Far", ROCK_FAR, {"CycleTone": 0.35, "UnifyContrast": 0.20, "StrataUnify": 0.93}, None, dict(FAR_TEX)),
        m("MI_W_Canyon_RockFar", ROCK_FAR, {"MacroStrength": 0.18, "InstanceTone": 1.0}, None, dict(FAR_TEX)),
        # A fallen block is one piece of one bed: no strata across it, no joints ruled through it, a coarse broken face.
        m(AWM.slot_mi_name("M_Canyon_Rock", BOULDERS), ROCK, {"CycleTone": 0.0, "StrataUnify": 0.97, "UnifyContrast": 0.12, "JointStrength": 0.0, "VarnishStrength": 0.7,
                                                               "DetailAlbedoStrength": 0.75, "DetailNormalStrength": 1.25}, None, dict(ROCK_TEX)),
        # Terrain grid + ground ring (AApexScenery::CreateMaterials).
        m("MI_W_Canyon_Terrain", TERRAIN, {"TownX0": -12000.0, "TownX1": 27500.0}, None, dict(TERRAIN_TEX)),
        # The verge's loose stones: the far rock's shader with its colour knocked back to weathered buff.
        m("MI_W_Canyon_Stone", ROCK_FAR, {"InstanceTone": 1.0, "SandAmount": 0.5, "VarnishStrength": 0.4, "JointStrength": 0.0, "Saturation": 0.40, "DetailTile": 170.0,
                                          "DetailAlbedoStrength": 0.8}, {"Tint": (0.98, 0.94, 0.88)}, dict(FAR_TEX)),
        m("MI_W_Canyon_GrassBlades", GRASS, {}),
        # The town's utility wires (this replaces the city kit's instance of that name: its radius was twice the mesh's, so the wires
        # were never widened within 45 m) and the pylons' spans.
        m("MI_W_Canyon_Cable", WIRE, {"Radius": 1.56}),
        m("MI_W_Canyon_Span", WIRE, {"Radius": 4.5}),
        m("MI_W_Canyon_Sand", SAND, {}, None, dict(SAND_TEX)),
        m(AWM.slot_mi_name("M_Canyon_Sand", GROUND), SAND, {"DuneNormalStrength": 0.55}, {"Tint": (0.80, 0.78, 0.76)},
          dict(SAND_TEX, DuneN="T_Canyon_DuneRipple_N")),
        m("MI_W_Canyon_Foliage", FOLIAGE, {}, None,
          {"FoliageBC": "T_Canyon_Foliage_BC", "FoliageN": "T_Canyon_Foliage_N", "FoliageORM": "T_Canyon_Foliage_ORM"}),
        kit_surface("MI_W_Canyon_Cactus", "T_Canyon_Cactus_BC", "T_Canyon_Cactus_N", "T_Canyon_Cactus_ORM", color=(0.92, 0.72, 0.80)),
        kit_surface("MI_W_Canyon_DeadWood", "T_Canyon_DeadWood_BC", "T_Canyon_DeadWood_N", "T_Canyon_DeadWood_ORM"),
        m("MI_W_Canyon_Decal", ROAD_DECAL, {"Opacity": 1.0, "RoughnessScale": 1.0}, None,
          {"DecalBC": "T_Canyon_DecalSand_BC", "DecalN": "T_Canyon_DecalSand_N", "DecalORM": "T_Canyon_DecalSand_ORM"},
          None, "tex:T_Canyon_DecalSand_BC"),
        # Sand and gravel over the road's edge (SourceArt/CanyonGround/bake_verge.py).
        m("MI_W_Canyon_DecalVerge", ROAD_DECAL, {"Opacity": 1.0, "RoughnessScale": 1.0, "NormalStrength": 1.0}, None,
          {"DecalBC": "T_CanyonG_Verge_BC", "DecalN": "T_CanyonG_Verge_N", "DecalORM": "T_CanyonG_Verge_ORM"}, None, None),
        m("MI_W_Canyon_DecalMud", ROAD_DECAL, {"Opacity": 0.55, "RoughnessScale": 1.0}, None,
          {"DecalBC": "T_Canyon_DecalMud_BC", "DecalN": "T_Canyon_DecalMud_N", "DecalORM": "T_Canyon_DecalMud_ORM"},
          None, "tex:T_Canyon_DecalMud_BC"),
    ]
    n = AWM.slot_mi_name
    # ---- walls and mesas with baked maps: one instance per piece
    for name, d in sorted(rock_pieces().items()):
        specs.append(m("MI_W_CanyonR_" + name, FACE_MESA if d["mesa"] else FACE, dict({"SizeU": d["size_cm"][0], "SizeV": d["size_cm"][1]}, **d.get("params", {})), None,
                       {"BakeN": "T_CanyonR_{}_N".format(name), "BakeM": "T_CanyonR_{}_M".format(name)}))
    # ---- roadside kit
    specs += [
        kit_surface(n("M_Canyon_RustSteel", ROADSIDE), *tset("RustSteel"), metal_scale=1.0, req=ROADSIDE),
        kit_surface(n("M_Canyon_Concrete", ROADSIDE), *tset("Concrete"), req=ROADSIDE),
        kit_surface(n("M_Canyon_Timber", ROADSIDE), *tset("Timber"), req=ROADSIDE),
        kit_surface(n("M_Canyon_SignFace", ROADSIDE), *tset("SignAtlas"), metal_scale=1.0, req=ROADSIDE),
        kit_surface(n("M_Canyon_Netting", ROADSIDE), "T_Canyon_Netting_BC", None, "T_Canyon_Netting_ORM", metal_scale=1.0, color=(1.7, 1.5, 1.3),
                    masked=True, clip=0.33, req=ROADSIDE),
    ]
    # ---- desert outpost (the town at the start). Paint slots: one chipped-paint set, tinted (texture mean 0.69).
    paint = tset("PaintedMetal")
    tint = lambda h: tuple(c / 0.69 for c in AWM.lin(h)[:3])  # noqa: E731
    specs += [
        kit_surface(n("M_Canyon_WoodWeathered", OUTPOST), *tset("WoodWeathered"), macro=0.25, req=OUTPOST),
        kit_surface(n("M_Canyon_RustMetal", OUTPOST), *tset("RustMetal"), metal_scale=1.0, req=OUTPOST),
        kit_surface(n("M_Canyon_PaintCream", OUTPOST), *paint, color=tint("#D9CCB0"), metal_scale=0.5, macro=0.2, req=OUTPOST),
        kit_surface(n("M_Canyon_PaintRed", OUTPOST), *paint, color=tint("#B8402F"), metal_scale=0.5, macro=0.2, req=OUTPOST),
        kit_surface(n("M_Canyon_PaintTeal", OUTPOST), *paint, color=tint("#3F8C8A"), metal_scale=0.5, macro=0.2, req=OUTPOST),
        m(n("M_Canyon_Stucco", OUTPOST), ADOBE, {}, None, {"SoilBC": "T_CanyonG_Soil_BC", "SoilN": "T_CanyonG_Soil_N", "BlendM": "T_Canyon_SandRock_Blend_M"}, None, OUTPOST),
        kit_surface(n("M_Concrete", OUTPOST), *tset("Concrete"), macro=0.35, req=OUTPOST),
        kit_surface(n("M_Canyon_Signs", OUTPOST), *tset("Signs"), e="T_Canyon_Signs_E", emis=2.2, req=OUTPOST),
        kit_surface(n("M_Glass", OUTPOST), color=(0.1, 0.13, 0.12), rough=0.15, spec=0.8, req=OUTPOST),
        kit_surface(n("M_SteelGalv", OUTPOST), color=(0.36, 0.36, 0.37), rough=0.55, metal=0.8, req=OUTPOST),
        kit_surface(n("M_Canyon_Rubber", OUTPOST), color=(0.012, 0.011, 0.01), rough=0.9, req=OUTPOST),
        kit_surface(n("M_Steel", OUTPOST), color=(0.36, 0.36, 0.37), rough=0.5, metal=0.8, req=OUTPOST),
        # Race camp: canvas, paint and flags a season in the sun (knocked back from the atlas's fresh colours).
        kit_surface(n("M_Canyon_Racecamp", OUTPOST), *tset("Racecamp"), color=(0.74, 0.72, 0.70), metal_scale=1.0, macro=0.25,
                    e="T_Canyon_Racecamp_E", emis=3.0, req=OUTPOST),
    ]
    specs += [kit_surface(n("M_Canyon_Balloon" + c, OUTPOST), "T_Canyon_Balloon{}_BC".format(c), "T_Canyon_Balloon_N", "T_Canyon_Balloon_ORM",
                          color=(0.85, 0.83, 0.82), req=OUTPOST) for c in "ABC"]
    specs += [
    ]
    # ---- solar farm. The reused slots get their own dry versions: the track kit's are tuned for the wet harbor.
    specs += [
        kit_surface(n("M_Canyon_SolarGlow", SOLAR), *tset("SolarGlow"), e="T_Canyon_SolarGlow_E", emis=60.0, req=SOLAR),
        kit_surface(n("M_Canyon_Mirror", SOLAR), *tset("Mirror"), metal_scale=1.0, spec=0.5, req=SOLAR),
        kit_surface(n("M_Canyon_SolarPanel", SOLAR), *tset("SolarPanel"), metal_scale=1.0, spec=0.5, req=SOLAR),
        kit_surface(n("M_Canyon_SolarCladding", SOLAR), *tset("SolarCladding"), metal_scale=0.6, macro=0.3, req=SOLAR),
        kit_surface(n("M_Canyon_Insulator", SOLAR), *tset("Insulator"), req=SOLAR),
        kit_surface(n("M_Canyon_ChainLink", SOLAR), "T_Canyon_ChainLink_BC", None, "T_Canyon_ChainLink_ORM", metal_scale=1.0,
                    masked=True, clip=0.4, req=SOLAR),
        kit_surface(n("M_Concrete", SOLAR), "T_Canyon_Concrete_BC", "T_Canyon_Concrete_N", "T_Canyon_Concrete_ORM",
                    macro=0.35, req=SOLAR),
        kit_surface(n("M_ConcreteDark", SOLAR), "T_Canyon_Concrete_BC", "T_Canyon_Concrete_N", "T_Canyon_Concrete_ORM",
                    color=(0.55, 0.52, 0.5), macro=0.35, req=SOLAR),
        kit_surface(n("M_SteelGalv", SOLAR), color=(0.42, 0.42, 0.42), rough=0.5, metal=0.8, req=SOLAR),
        kit_surface(n("M_SteelMid", SOLAR), color=(0.2, 0.2, 0.21), rough=0.5, metal=0.7, req=SOLAR),
        kit_surface(n("M_SteelDark", SOLAR), color=(0.07, 0.07, 0.075), rough=0.55, metal=0.5, req=SOLAR),
        AWM.mi(n("M_Roof_AviationLight", SOLAR), NEON, {"EmissiveStrength": 60.0, "BlinkHz": 0.7, "BlinkDuty": 0.5,
                                                         "BlinkLow": 0.05}, {"Color": (1.0, 0.03, 0.01)}, None, None, SOLAR),
    ]
    return specs


# ----------------------------------------------------------------------------------------- coverage

def canyon_groups(ctx):
    return sorted(g for g in ctx.imported.groups if g.startswith(CANYON_PREFIX) and g not in SKIP_GROUPS)


def coverage(ctx):
    total = 0
    per = {}
    for group, asset, slots in ctx.imported.mesh_slots():
        if not group.startswith(CANYON_PREFIX) or group in SKIP_GROUPS:
            continue
        g = per.setdefault(group, {"slots": 0, "missing": {}})
        for slot in slots:
            g["slots"] += 1
            if AWM.mi_exists(ctx, AWM.slot_mi_name(slot, group)) or AWM.mi_exists(ctx, AWM.slot_mi_name(slot)):
                continue
            g["missing"].setdefault(slot, []).append(asset)
    for group in sorted(per):
        g = per[group]
        unbound = sum(len(v) for v in g["missing"].values())
        total += unbound
        log("coverage {}: {} slots, {} unbound".format(group, g["slots"], unbound))
        for slot, assets in sorted(g["missing"].items()):
            warn("UNBOUND {} {} -> {} (used by {}{})".format(group, slot, AWM.slot_mi_name(slot, group),
                                                              ", ".join(assets[:3]),
                                                              " +{}".format(len(assets) - 3) if len(assets) > 3 else ""))
    return total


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
    groups = canyon_groups(ctx)
    if not groups:
        log("no canyon kit group imported; nothing to do")
        return 0
    log("canyon materials starting ({})".format(", ".join(groups)))
    try:
        ctx.mpc = EAL.load_asset("{}/{}".format(awm.WORLD_DIR, awm.MPC_NAME))
    except Exception:  # noqa: BLE001
        ctx.mpc = None
    if ctx.mpc is None:
        warn("MPC_ApexWorld missing: foliage wind uses its default strength")

    import_own_textures(ctx, dict(OWN_TEXTURES, **rock_textures()))
    fol = ctx.imported.texture("T_Canyon_Foliage_BC")
    if fol is not None and not fol.get_editor_property("do_scale_mips_for_alpha_coverage"):
        # Without this the small mips lose their leaves and a bush 40 m away is a few pale dots.
        fol.set_editor_property("do_scale_mips_for_alpha_coverage", True)
        fol.set_editor_property("alpha_coverage_thresholds", unreal.Vector4(0.0, 0.0, 0.0, 0.4))
        EAL.save_loaded_asset(fol, False)
    for name in REUSED:
        if not register_existing_master(ctx, name):
            warn("{} not found (built by the city kit / road detail scripts); its canyon MIs are skipped".format(name))

    for name, builder in MASTERS:
        try:
            if not awm.build_master(ctx, name, builder):
                error("{} did not build cleanly".format(name))
        except Exception as exc:  # noqa: BLE001
            error("{}: {}\n{}".format(name, exc, traceback.format_exc()))

    made = attempted = 0
    for spec in mi_specs():
        if spec["name"] == AWM.slot_mi_name("M_Canyon_Sand", GROUND) and GROUND not in ctx.imported.groups:
            log("{}: skipped until {} is imported (MI_W_Canyon_Sand covers the slot meanwhile)".format(spec["name"], GROUND))
            continue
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
    log("canyon material instances: {}/{} saved".format(made, attempted))

    try:
        unbound = coverage(ctx)
        log("coverage total: {} unbound canyon slot uses".format(unbound))
        if unbound:
            error("{} canyon material slot uses have no MI".format(unbound))
    except Exception as exc:  # noqa: BLE001
        warn("coverage report failed: {}".format(exc))
    if ctx.imported.missing:
        log("textures referenced but not imported: {}".format(", ".join(sorted(ctx.imported.missing))))
    log("done: {} errors, {} warnings".format(len(ERRORS), len(WARNINGS)))
    return len(ERRORS)


if __name__ == "__main__":
    rc = main()
    if rc:
        unreal.log_error("APEX_CANYON: FAILED ({} errors)".format(rc))
        raise RuntimeError("apex_canyon_materials failed with {} errors".format(rc))
    unreal.log("APEX_CANYON: OK")
