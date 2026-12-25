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
  M_Apex_NitroJet     nitro exhaust: a ray-marched volume on an engine cube, one per group of pipes. White needles with shock cells at
                      the pipes, then one flame that tears, whips and comes apart. Right from every angle, and it stops at the road
                      and the bodywork. Driven by UApexVehicleFXComponent::UpdateJets (tier colours, size in cm, Ignite).
  M_Apex_FXGlow       unlit additive card: the glow on the bumper round the pipes, or (Road 1) the jet's light on the asphalt.
  M_Apex_Spark        unlit additive spark cards. Instance data: 0 heat, 1 kind (0 streak, 1 flash), 2 gain, 3 opacity.
  M_Apex_ShockWall    the shock front: a thin smooth lens (Amount) and the dust that follows it (Dusty), on SM_FX_ShockWall.
  M_Apex_CarDamage    overlay for wrecked bodies: bare metal in scrapes, primer in chips, soot where it is crushed (body space).
  M_Apex_CarSweep     overlay for a car put back on the road: a band of light from nose to tail, then a fading rim (Ghost).
  M_Apex_RoadMark     skid marks and the gouges of a wreck: quads just over the road that multiply its light (instance data: 3 opacity,
                      4 kind, 0 rubber, 1 gouge). No depth fade: it would fade them away altogether.
  M_Apex_SmokeCard    unlit translucent tyre smoke / dust card: a soft hole on to one endless billow field (T_FX_SmokeSheet, baked by
                      SourceArt/Smoke/bake_smoke_sheet.py), lit by the sun or the nearest street lamp and by the car's own lamps.
                      Instance data: 0-2 tint, 3 opacity, 4 card number + life, 5 roll.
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
SMOKE_MASTER = "M_Apex_SmokeCard"
SMOKE_TEXTURE = "T_FX_SmokeSheet"
GLOW_MASTER = "M_Apex_FXGlow"
SPARK_MASTER = "M_Apex_Spark"
SHOCK_MASTER = "M_Apex_ShockWall"
DAMAGE_MASTER = "M_Apex_CarDamage"
SWEEP_MASTER = "M_Apex_CarSweep"
ROAD_MARK_MASTER = "M_Apex_RoadMark"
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

JET_HLSL = r"""
#define NOISE(uv) Texture2DSampleLevel(NoiseTex, NoiseTexSampler, uv, 0.0)
// The jet as a volume inside its box (engine cube): cm, x runs from the pipe mouths, y along the row of pipes, z across it.
float3 S = float3(max(Len, 1.0), max(Wide + 2.0 * Span, 1.0), max(Wide, 1.0));
float3 a = CamL * 0.01 * S + float3(S.x * 0.5, 0.0, 0.0);
float3 d = PixL * 0.01 * S + float3(S.x * 0.5, 0.0, 0.0) - a;
float dist = length(d);
float2 lim = float2(max(0.0, min(-a.x / d.x, (S.x - a.x) / d.x)), min(SceneT, max(-a.x / d.x, (S.x - a.x) / d.x)));
// Only the slice of the ray inside the elliptic tube that holds the flame is marched.
float sq = S.z / S.y;
float2 ay = float2(a.y * sq, a.z), dy = float2(d.y * sq, d.z);
float qa = max(dot(dy, dy), 1e-4);
float qb = dot(ay, dy) / qa;
float disc = qb * qb - (dot(ay, ay) - S.z * S.z * 0.25) / qa;
if (disc <= 0.0) { return float4(0.0, 0.0, 0.0, 0.0); }
disc = sqrt(disc);
lim = float2(max(lim.x, -qb - disc), min(lim.y, -qb + disc));
if (lim.y <= lim.x) { return float4(0.0, 0.0, 0.0, 0.0); }
float ign = saturate(Ignite);
float t = frac(T * 0.02) * 50.0 + Seed * 7.0;
int steps = (int)clamp(Steps, 3.0, 24.0);
float dt = (lim.y - lim.x) / float(steps);
float k = lim.x + dt * (0.24 + 0.52 * Dither);
float cell = Pipe * 4.6;                 // one shock cell, cm
float body = 0.0, hot = 0.0, far = 0.0, heat = 0.0;
for (int i = 0; i < steps; ++i, k += dt)
{
    float3 p = a + d * k;
    float x = saturate(p.x / S.x);
    p.z -= Bow * 4.0 * x * (1.0 - x);                     // a stack's jet leaves steeply and is bent back by the wind
    // The tail whips about: slow and wide, quick and small on top.
    p.yz += float2(sin(t * 21.0 - p.x * 0.026) + 0.6 * sin(t * 37.0 - p.x * 0.051), 0.7 * cos(t * 26.0 - p.x * 0.031) + 0.5 * sin(t * 43.0 - p.x * 0.06)) * (Pipe * Whip * x * x);
    // The pipes blow side by side, each its own white needle with shock cells, and burn together a hand behind the bumper.
    float n0 = clamp(floor(p.y / Pitch + 0.5 * Count), 0.0, Count - 1.0) - 0.5 * (Count - 1.0);
    float rp = length(float2(p.y - n0 * Pitch, p.z)) / Pipe;
    float near = saturate(k * dist / 160.0 - 0.5);      // melts away in front of the lens
    float ph = p.x / cell;
    float f = abs(frac(ph) - 0.5) * 2.0;                 // 1 at the pinch, 0 in the belly
    float fall = exp(-ph / Diamonds * 2.6) * saturate(Diamonds + 1.0 - ph);
    float jet = exp(-rp * rp * lerp(1.5, 3.4, f)) * fall;
    float dia = saturate(1.0 - f * f * 1.3 - rp * rp * 1.9) * fall;
    // The flame: a flat sheet that swells, tears and comes apart in tongues. One read of cloud (r) and filaments (b).
    float side = p.y - p.z * lerp(1.0, 0.22, saturate(Span * 0.3));      // a single pipe is seen from any side: its tongues run across both
    float3 n = NOISE(float2(side / 62.0 + 0.07 * sin(t * 13.0 - p.x * 0.033) + Seed, p.x / 400.0 - t * 2.6)).rgb;
    float half_w = Span * lerp(1.0, 0.45, x);
    float rad = Pipe * (1.0 + Swell * sqrt(x) * (1.1 - 0.6 * x));
    float q = length(float2(max(abs(p.y) - half_w, 0.0), p.z)) / rad;
    float gulp = sin(t * 61.0 - p.x * 0.055) * 0.6 + sin(t * 97.0 - p.x * 0.023 + 1.7) * 0.4;        // it burns in gulps that run down the plume
    float burn = n.r * 0.70 + n.b * 0.85 + 0.20 * gulp * x;
    float den = saturate((burn + 0.42 * exp(-x * 7.0) - lerp(0.10, 1.02, pow(x, 0.62)) - q * q * 0.42) * 2.2 + 0.10) * saturate(1.5 - q) * saturate((1.0 - x) * 5.0);
    den *= saturate(p.x / Pipe) * near;
    body += den;
    far += den * x;
    heat += den * den * saturate(1.0 - x * 1.5) * saturate(burn * 1.6 - q * 0.6);
    hot += (jet * 1.1 + dia * DiamondStrength * 2.4) * near;
}
float path = dt * dist / Pipe;           // optical depth in pipe radii: the same flame from the side, from behind, from above
float B = 1.0 - exp(-body * path * 0.55);
float H = hot * ign * path * 0.30 + heat * path * 0.20;
H = 1.7 * (1.0 - exp(-H / 1.7));                          // straight down the barrel it is bright, not a white hole
float age = saturate(far / max(body, 1e-3) * 1.7 - 0.12);
float3 col = lerp(EdgeColor, TipColor, age);
float3 c = col * (B * B * BodyGain * lerp(1.0, 0.62, age)) + lerp(col, CoreColor, saturate(H * 0.95 - 0.08)) * (H * CoreGain);
return float4(c * (Intensity * ign), saturate(B * 0.6 + H) * Cover * ign);
#undef NOISE
"""

GLOW_HLSL = r"""
float2 q = UV * 2.0 - 1.0;
if (Road > 0.5)
{
    // Light of the jet on the asphalt: long along the flow, broken by the grain; U runs from the pipe to the tip.
    float2 gi = floor(WP.xy * 0.4), gf = frac(WP.xy * 0.4);
    gf = gf * gf * (3.0 - 2.0 * gf);
    #define GH(o) frac(sin(dot(fmod(gi + (o), 289.0), float2(12.9898, 78.233))) * 43758.5453)
    float grain = lerp(lerp(GH(float2(0, 0)), GH(float2(1, 0)), gf.x), lerp(GH(float2(0, 1)), GH(float2(1, 1)), gf.x), gf.y);
    #undef GH
    float along = smoothstep(0.0, 0.22, UV.x) * pow(saturate(1.0 - UV.x), 1.5) * 1.6;
    float off = abs(q.y) - Split;                               // Split > 0: side pipes, a pool of light along each flank
    float wash = exp(-off * off * lerp(7.0, 22.0, saturate(Split * 4.0))) * smoothstep(1.0, 0.7, abs(q.y));
    float streak = exp(-off * off * 90.0) * Wet;                 // a wet road mirrors the core
    float lick = 0.35 + 1.3 * NoiseA;                          // the flame above it gutters, so its light does too
    return EdgeColor * (Intensity * Ignite * along * lick * (wash * (0.70 + 0.5 * grain) + streak * (0.6 + 0.7 * grain)));
}
// What the flame throws back on the bumper round the pipes: a broad uneven glow, no disc.
float r = length(q);
float rag = 0.45 + 1.1 * NoiseA;
float halo = exp(-r * r * 5.5) * smoothstep(1.0, 0.55, r);
return lerp(EdgeColor, CoreColor, 0.25 * halo) * (halo * 0.20 * rag * Intensity * Ignite);
"""

SPARK_HLSL = r"""
// One card per spark. U runs from the cold tail to the head. Heat 1 = just struck (white), 0 = dull red.
float y = abs(UV.y * 2.0 - 1.0);
if (Kind > 0.5)
{
    // Where metal strikes: a hot point in a soft glow. No rays: any straight edge on it reads as a paper cut-out.
    float2 q = UV * 2.0 - 1.0;
    float r = length(q);
    float g = exp(-r * r * 90.0) * 2.6 + exp(-r * r * 9.0) * 0.30;
    return float3(1.0, 0.62, 0.30) * (g * smoothstep(1.0, 0.5, r) * Alpha * Gain * Strength);
}
float u = saturate(UV.x);
float w = lerp(0.30, 1.0, u * u) * sqrt(saturate((1.0 - u) * 5.0));   // a needle: thin towards the tail, the head drawn to a point
float n = min(y / max(w, 0.02), 1.0);
float across = exp(-4.5 * n * n) * (1.0 - n * n);                      // soft-edged: a hard bright edge comes out of the upscaler as a saw
float along = pow(u, 1.7) * smoothstep(1.0, 0.94, u);
if (Gain > 1.5 && Gain < 1.6)
{
    // Not fire: a water drop, a chip of glass, a fleck torn off the jet. A short soft dash, no head and no tail.
    float dash = saturate(1.0 - y * y - pow(abs(UV.x * 2.0 - 1.0), 3.0));
    return float3(0.62, 0.82, 1.0) * (dash * (0.05 + 0.5 * Heat) * Alpha * Strength);
}
float t = saturate(Heat * lerp(0.62, 1.12, u));
float3 c = float3(1.0, 0.10 + 0.82 * t * t, 0.01 + 0.80 * pow(t, 4.0)) * (0.10 + 1.6 * t * t);
return c * (across * along * Alpha * Gain * Strength);
"""

SHOCK_HLSL = r"""

// Returns (offset.x, offset.y, veil, lip). V: 0 on the road, 1 at the lip of the wave.
float v = saturate(UV.y);
// A pressure front is a thin smooth lens: one bump, no noise in the bend, or straight edges behind it come out torn.
// Seen edge-on a cylinder has a hard side: everything on it fades to nothing there.
float face = smoothstep(0.08, 0.55, abs(dot(normalize(N), normalize(Cam))));
float band = v * v * (1.0 - v) * (1.0 - v) * 16.0;
band *= band * face;
float2 dir = normalize(mul((float3x3)ResolvedView.TranslatedWorldToView, N).xy + 1e-4);
float2 off = float2(dir.x, -dir.y) * band;
float lip = exp(-pow((v - 0.55) * 9.0, 2.0)) * 0.4 * face;
// What it lifts off the road follows it, low and soft.
float veil = pow(1.0 - v, 1.6) * smoothstep(0.0, 0.12, v) * smoothstep(0.25, 0.8, NoiseA * 0.7 + NoiseB * 0.3) * face;
return float4(off * Amount, veil * Dusty, lip * Amount);
"""

DAMAGE_HLSL = r"""
#define NT(uv) Texture2DSampleBias(NoiseTex, NoiseTexSampler, uv, 0.0)
// Paint that has been dragged over a road. Returns bare metal / primer / soot shares. LP = body space, cm. Where the wreck is crushed
// (nose, tail, left door) and what sticks out far enough to scrape (roof, flanks) follows build_wrecks.py.
float u = saturate((LP.x - Nose + 82.0) / 82.0);
float v = saturate((Tail + 62.0 - LP.x) / 62.0);
float door = exp(-pow((LP.x - 5.0) / 60.0, 2.0) - pow((LP.z - 0.45 * Top) / 30.0, 2.0)) * smoothstep(0.45, 0.8, -LP.y / HalfW);
float roof = smoothstep(0.80, 0.97, LP.z / Top);
float crushed = saturate(max(u * u * 1.2 + v * v * 1.1 + door + roof * 0.35, Whole));
float worn = saturate(roof + smoothstep(0.86, 0.98, abs(LP.y) / HalfW) * 0.7 + smoothstep(0.55, 1.0, u) * 0.6 + smoothstep(0.6, 1.0, v) * 0.3 + Whole * 0.5);
float3 p = LP * 0.01;
float flat = smoothstep(0.55, 0.80, LP.z / Top);         // deck and roof: lines side by side across the car; flanks and tail: stacked up
float drag = NT(float2(p.z * 2.4 * (1.0 - 0.6 * flat) + p.y * lerp(0.10, 1.9, flat), p.x * 0.16 + p.y * 0.13 + 0.31)).b;
float drag2 = NT(float2(p.z * 5.6 * (1.0 - 0.6 * flat) + p.y * lerp(0.2, 4.3, flat), p.x * 0.31 + p.y * 0.27)).b;
float patch = NT((p.xz + p.yy * 0.7) * 0.8 + 0.4).r;
float chip = NT((p.xy + p.zz * 0.6) * 2.3).r * 0.55 + NT((p.xz + p.yy) * 5.1).r * 0.45;
// Scratches run along the car, in bands where it touched; chips sit on the folds.
float lines = saturate(drag * 0.75 + drag2 * 0.55);
float metal = smoothstep(0.92, 1.10, lines + worn * 0.62 * smoothstep(0.30, 0.62, patch) + crushed * 0.07);
float chipped = smoothstep(0.80, 0.86, chip + crushed * 0.26);
metal = max(metal, smoothstep(0.92, 0.97, chip + crushed * 0.26));
float primer = saturate(chipped - metal);
float dirt = saturate(crushed * (0.25 + 0.75 * smoothstep(0.35, 0.7, 1.0 - patch)) * 0.85);
return float3(metal, primer, dirt) * Amount;
#undef NT
"""

ROAD_MARK_HLSL = r"""
// What a tyre or a dragged corner does to the light the road already has: rubber takes it away, bared stone gives more back. Data = 0 rubber,
// 1 gouge. The grain comes from the place on the road, so a line laid in pieces has no joints.
float y = abs(UV.y * 2.0 - 1.0);
float ends = saturate(min(UV.x, 1.0 - UV.x) / 0.066);     // pieces overlap by this much and fade across it
float broad = NOISE(WP.xy / 170.0).r;
float grain = NOISE(WP.xy / 31.0).r;
if (Data < 0.99)
{
    // A tread: heavy at both shoulders, light in the middle, two grooves, and rubber only on the high stones.
    float tread = lerp(0.55, 1.0, smoothstep(0.30, 0.80, y)) * smoothstep(1.0, 0.88, y) * (1.0 - 0.55 * exp(-pow((y - 0.34) * 16.0, 2.0)));
    float k = saturate(tread * (0.35 + 0.55 * broad + 0.55 * grain) * Alpha * ends);
    return lerp(float3(1.0, 1.0, 1.0), float3(0.30, 0.29, 0.29), k);
}
// Metal over asphalt: a handful of scratches side by side that come and go.
float run = (WP.x + WP.y) / 900.0;
float lines = NOISE(float2(UV.y * 0.40 + 0.13, run)).b * 0.75 + NOISE(float2(UV.y * 0.95 + 0.41, run * 1.7)).b * 0.45;
float cut = smoothstep(0.30, 0.50, lines + 0.25 * grain) * smoothstep(1.0, 0.7, y) * (0.5 + 0.8 * broad);
return lerp(float3(1.0, 1.0, 1.0), float3(2.1, 2.05, 2.0), saturate(cut * Alpha * ends));
"""

SWEEP_HLSL = r"""
// A band of light runs from nose to tail over the car; what it has not reached yet is only a thin shell of light.
// Leaning back: down the tail it runs from top to bottom; upright it lit the whole flat rear panel at once.
float x = dot(WP - CarPos, CarFwd) + (WP.z - CarPos.z);
float edge = lerp(Reach + 80.0, -Reach - 60.0, Progress);
float ahead = edge - x;                                   // > 0: still to be drawn, behind the band
float rim = pow(1.0 - saturate(abs(dot(normalize(N), normalize(V)))), 5.0);
float band = exp(-ahead * ahead / 90.0);
float trail = exp(min(ahead, 0.0) / 26.0) * step(ahead, 0.0);
float live = step(0.001, Progress) * step(Progress, 0.999);
float3 c = lerp(Tint, float3(1.0, 1.0, 1.0), 0.75) * (band * 1.3) + Tint * (trail * 0.30 + step(0.0, ahead) * (rim * 0.8 + 0.012));
return (c * live + Tint * (rim * Ghost)) * Strength;
"""

SMOKE_UV_HLSL = r"""
// Where this card looks into the endless billow field. Data = card number + life (0..1). Cards laid one after the other look at
// neighbouring places, so their billows run on from one to the next.
float2 o = float2(floor(Data + 0.0001) * 0.045, frac(floor(Data + 0.0001) * 0.618034) * 0.16);
return Fine > 0.5 ? UV * 1.05 + o.yx + 0.37 : UV * 0.42 + o;
"""

SMOKE_HLSL = r"""
// One card of the sheet. S1, S2 = the billow field (rg slope, b height, a broad) at two sizes.
float life = saturate(frac(Data + 0.0001));
float2 q = UV * 2.0 - 1.0;
float r2 = dot(q, q);
float2 sl = (S1.rg - 0.5) * 1.5 + (S2.rg - 0.5) * 0.9;
float h = S1.b * 0.62 + S2.b * 0.38;
// The round mask is only where the field is allowed to be; its edge is where the billows end, not a circle.
float room = 1.0 - r2;
float dens = saturate((room * 1.25 + (h - 0.5) * 1.5 + (S1.a - 0.5) * 0.7 - lerp(0.22, 0.72, life)) * 0.95) * saturate(room * 1.8);
// Light: the slope of the billows on a softly rounded sheet, turned from card space to the picture.
float sr = sin(Roll), cr = cos(Roll);
float2 n2 = sl + q * 0.35;
float3 n = float3(cr * n2.x + sr * n2.y, -sr * n2.x + cr * n2.y, 0.0);
n.z = sqrt(saturate(1.0 - dot(n.xy, n.xy) * 0.8)) * 0.8 + 0.2;
float wrap = saturate(dot(n, KeyView) * 0.5 + 0.5);
float thin = 1.0 - dens;
float back = saturate(-KeyView.z) * thin * thin * 0.9;      // against the light the thin edges glow
float crease = lerp(0.45, 1.25, h);
float3 lit = KeyColor * ((wrap * 1.0 + back) * crease) + AmbientColor * ((0.65 + 0.35 * n.y) * crease);
// The car's own lamps (or its flame) in the smoke.
float3 L = LampPos - WP;
lit += LampColor * (crease / (1.0 + dot(L, L) / (LampReach * LampReach)));
return float4(lit * float3(I0, I1, I2), dens);
"""

SMOKE_ALPHA_HLSL = r"""
// Nothing hangs in front of the lens: a puff that comes near fades out instead of showing its outline.
float a = M.a * saturate(I3) * Opacity;
return saturate(a * DF * smoothstep(NearFade * 0.35, NearFade, Depth));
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


def local_point(w, src):
    """World position -> the component's own space (engine cube: -50..50 along every side, whatever its scale)."""
    node = w.g.expr(unreal.MaterialExpressionTransformPosition, *w.pos(5))
    AWM.S.set_prop(node, "transform_source_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_WORLD)
    AWM.S.set_prop(node, "transform_type", unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_LOCAL)
    w.link_any(src, node, ("", "Input"))
    return node


def noise_object(w):
    _, tex = w.ctx.imported.first_texture(("T_VFX_Noise_Packed_M",))
    if tex is None:
        raise RuntimeError("T_VFX_Noise_Packed_M is not imported")
    node = w.g.expr(unreal.MaterialExpressionTextureObjectParameter, *w.pos(6))
    node.set_editor_property("parameter_name", "NoiseTex")
    node.set_editor_property("texture", tex)
    st = AWM.sampler_for(tex)
    if st is not None:
        AWM.S.set_prop(node, "sampler_type", st, required=False)
    return node


def swizzle(w, name, src, code, n):
    return w.custom(name, code, [("C", src)], n, col=1)


def build_jet_master(ctx, mat, w):
    """Ray-marched volume on an engine cube: right from every angle, and it stops at whatever it meets."""
    S = AWM.S
    AWM.configure_world(mat, blend="translucent", shading="unlit", two_sided=False, nanite=False)
    S.set_prop(mat, "blend_mode", S.enum_value(unreal.BlendMode, "BLEND_ALPHA_COMPOSITE"))
    scene_t = w.custom("JetSceneT", "return D / max(P, 1.0);",
                       [("D", w.g.expr(unreal.MaterialExpressionSceneDepth, *w.pos(5))),
                        ("P", w.g.expr(unreal.MaterialExpressionPixelDepth, *w.pos(5)))], 1, col=3)
    dither = w.custom("JetDither", "float2 q = Parameters.SvPosition.xy + 5.588238 * float(View.StateFrameIndexMod8);\n"
                      "return frac(52.9829189 * frac(dot(q, float2(0.06711056, 0.00583715))));", [], 1, col=3)
    jet = w.custom("NitroJet", JET_HLSL,
                   [("CamL", local_point(w, w.cam())), ("PixL", local_point(w, w.wp())), ("SceneT", scene_t), ("Dither", dither),
                    ("NoiseTex", noise_object(w)), ("T", w.time()),
                    ("Len", w.scalar("Len", 200.0)), ("Wide", w.scalar("Wide", 45.0)), ("Pipe", w.scalar("Pipe", 5.0)),
                    ("Span", w.scalar("Span", 0.0)), ("Pitch", w.scalar("Pitch", 14.0)), ("Count", w.scalar("Count", 1.0)),
                    ("Swell", w.scalar("Swell", 1.3)), ("Whip", w.scalar("Whip", 0.6)), ("Bow", w.scalar("Bow", 0.0)),
                    ("CoreColor", w.vector("CoreColor", (0.8, 0.92, 1.0))), ("EdgeColor", w.vector("EdgeColor", (0.03, 0.3, 1.0))),
                    ("TipColor", w.vector("TipColor", (0.10, 0.08, 1.0))),
                    ("Intensity", w.scalar("Intensity", 6.5)), ("Diamonds", w.scalar("Diamonds", 4.0)),
                    ("DiamondStrength", w.scalar("DiamondStrength", 0.6)), ("Seed", w.scalar("Seed", 0.0)),
                    ("BodyGain", w.scalar("BodyGain", 1.0)), ("CoreGain", w.scalar("CoreGain", 1.4)),
                    ("Cover", w.scalar("Cover", 0.35)), ("Ignite", w.scalar("Ignite", 1.0)), ("Steps", w.scalar("Steps", 8.0))], 4, col=2)
    w.out(swizzle(w, "JetRGB", jet, "return C.rgb;", 3), "MP_EMISSIVE_COLOR")
    w.out(swizzle(w, "JetA", jet, "return C.a;", 1), "MP_OPACITY")


def build_glow_master(ctx, mat, w):
    S = AWM.S
    AWM.configure_world(mat, blend="additive", shading="unlit", two_sided=True, nanite=False)
    uv = w.custom("GlowUV", "return UV * float2(0.45, 0.23) + float2(-frac(T * 2.3), -frac(T * 1.7));", [("UV", w.uv(0)), ("T", w.time())], 2, col=4)
    glow = w.custom("FXGlow", GLOW_HLSL,
                    [("UV", w.uv(0)), ("WP", w.wp()), ("NoiseA", swizzle(w, "GlowN", w.tex("Noise", ("T_VFX_Noise_Packed_M",), uv, (0.5, 0.5, 0.2, 1.0)), "return C.r;", 1)),
                     ("Wet", w.mpc("Wetness")), ("CoreColor", w.vector("CoreColor", (0.8, 0.92, 1.0))),
                     ("EdgeColor", w.vector("EdgeColor", (0.03, 0.3, 1.0))), ("Intensity", w.scalar("Intensity", 6.5)),
                     ("Ignite", w.scalar("Ignite", 1.0)), ("Road", w.scalar("Road", 0.0)), ("Split", w.scalar("Split", 0.0))], 3, col=2)
    fade = w.g.expr(unreal.MaterialExpressionDepthFade, *w.pos(3))
    S.set_prop(fade, "opacity_default", 1.0, required=False)
    S.set_prop(fade, "fade_distance_default", 6.0, required=False)
    w.out(w.custom("GlowFade", "return C * lerp(F, 1.0, Road);", [("C", glow), ("F", fade), ("Road", w.scalar("Road", 0.0))], 3, col=1),
          "MP_EMISSIVE_COLOR")


def build_spark_master(ctx, mat, w):
    AWM.configure_world(mat, blend="additive", shading="unlit", two_sided=True, nanite=False)
    w.out(w.custom("Spark", SPARK_HLSL,
                   [("UV", w.uv(0)), ("Heat", w.cd(0, 1.0)), ("Kind", w.cd(1, 0.0)), ("Gain", w.cd(2, 1.0)), ("Alpha", w.cd(3, 1.0)),
                    ("Strength", w.scalar("EmissiveStrength", 30.0))], 3, col=1), "MP_EMISSIVE_COLOR")


def build_shock_master(ctx, mat, w):
    S = AWM.S
    AWM.configure_world(mat, blend="translucent", shading="unlit", two_sided=True, nanite=False)
    S.set_prop(mat, "blend_mode", S.enum_value(unreal.BlendMode, "BLEND_ALPHA_COMPOSITE"))
    S.set_prop(mat, "refraction_method", S.enum_value(unreal.RefractionMode, "RM_2D_OFFSET", "RM_2DOFFSET", "RM_2_D_OFFSET"), required=False)
    t = w.time()

    def noise(tag, around, up, speed):
        uv = w.custom("ShockUV" + tag, "return float2(UV.x * A + frac(T * S * 0.13), UV.y * U - frac(T * S));",
                      [("UV", w.uv(0)), ("T", t), ("A", w.const(around)), ("U", w.const(up)), ("S", w.const(speed))], 2, col=5)
        return swizzle(w, "ShockN" + tag, w.tex("Noise" + tag, ("T_VFX_Noise_Packed_M",), uv, (0.5, 0.5, 0.2, 1.0)), "return C.r;", 1)
    cam = w.g.expr(unreal.MaterialExpressionCameraVectorWS, *w.pos(7))
    m = w.custom("ShockWave", SHOCK_HLSL,
                 [("UV", w.uv(0)), ("N", w.vnormal()), ("Cam", cam), ("NoiseA", noise("A", 5.0, 0.30, 0.6)), ("NoiseB", noise("B", 13.0, 0.7, 1.0)),
                  ("Amount", w.scalar("Amount", 1.0)), ("Dusty", w.scalar("Dusty", 1.0))], 4, col=3)
    fade = w.g.expr(unreal.MaterialExpressionDepthFade, *w.pos(3))
    S.set_prop(fade, "opacity_default", 1.0, required=False)
    S.set_prop(fade, "fade_distance_default", 30.0, required=False)
    w.out(w.custom("ShockGlow", "return Tint * (M.w * Glow * F) + Dust * (M.z * Veil * F);",
                   [("M", m), ("F", fade), ("Tint", w.vector("Tint", (0.6, 0.75, 1.0))), ("Glow", w.scalar("Glow", 1.0)),
                    ("Dust", w.vector("Dust", (0.1, 0.1, 0.1))), ("Veil", w.scalar("Veil", 0.2))], 3, col=2), "MP_EMISSIVE_COLOR")
    w.out(w.custom("ShockVeil", "return saturate(M.z * Veil * F);", [("M", m), ("F", fade), ("Veil", w.scalar("Veil", 0.2))], 1, col=2), "MP_OPACITY")
    w.out(w.custom("ShockBend", "return M.xy * (Bend * F);", [("M", m), ("F", fade), ("Bend", w.scalar("Bend", 0.012))], 2, col=2), "MP_REFRACTION")


def build_damage_master(ctx, mat, w):
    """Overlay on a wrecked body: bare metal, primer and soot over the car's own materials."""
    S = AWM.S
    AWM.configure_world(mat, blend="translucent", shading="lit", two_sided=False, nanite=False)
    S.set_prop(mat, "translucency_lighting_mode", S.enum_value(unreal.TranslucencyLightingMode, "TLM_SURFACE_PER_PIXEL_LIGHTING", "TLM_SURFACE"), required=False)
    m = w.custom("CarDamage", DAMAGE_HLSL, [("LP", local_point(w, w.wp())), ("NoiseTex", noise_object(w)), ("Nose", w.scalar("Nose", 235.0)),
                                            ("Tail", w.scalar("Tail", -230.0)), ("Top", w.scalar("Top", 110.0)), ("HalfW", w.scalar("HalfW", 100.0)),
                                            ("Whole", w.scalar("Whole", 0.0)), ("Amount", w.scalar("Amount", 1.0))], 3, col=3)
    w.out(w.custom("DamageBase", "float a = max(M.x + M.y + M.z, 1e-3);\nreturn (float3(0.42, 0.42, 0.44) * M.x + float3(0.10, 0.10, 0.105) * M.y + float3(0.03, 0.027, 0.024) * M.z) / a;",
                   [("M", m)], 3, col=2), "MP_BASE_COLOR")
    w.out(w.custom("DamageMetal", "return saturate(M.x * 1.2 - M.z * 0.3);", [("M", m)], 1, col=2), "MP_METALLIC")
    w.out(w.custom("DamageRough", "return lerp(0.85, 0.38, saturate(M.x));", [("M", m)], 1, col=2), "MP_ROUGHNESS")
    w.out(w.custom("DamageAlpha", "return saturate(M.x * 0.95 + M.y * 0.9 + M.z * 0.55);", [("M", m)], 1, col=2), "MP_OPACITY")


def build_road_mark_master(ctx, mat, w):
    """Skid marks and gouges: multiplies the road under it, straight into the scene colour."""
    S = AWM.S
    AWM.configure_world(mat, blend="translucent", shading="unlit", two_sided=True, nanite=False)
    S.set_prop(mat, "blend_mode", S.enum_value(unreal.BlendMode, "BLEND_MODULATE"))
    before = [n for n in dir(unreal.MaterialTranslucencyPass) if n.upper().replace("_", "") == "MTPBEFOREDOF"]
    if before:      # the later pass would need a full-screen buffer of its own for a multiplying material
        S.set_prop(mat, "translucency_pass", getattr(unreal.MaterialTranslucencyPass, before[0]), required=False)
    else:
        log("no before-DOF pass enum: road marks stay in the default pass")
    code = "#define NOISE(uv) Texture2DSample(NoiseTex, NoiseTexSampler, uv)\n" + ROAD_MARK_HLSL.strip() + "\n#undef NOISE"
    w.out(w.custom("RoadMark", code, [("UV", w.uv(0)), ("WP", w.wp()), ("NoiseTex", noise_object(w)), ("Data", w.cd(4, 0.0)), ("Alpha", w.cd(3, 1.0))], 3, col=2),
          "MP_EMISSIVE_COLOR")


def build_sweep_master(ctx, mat, w):
    """Overlay on a car that has just been put back on the road."""
    AWM.configure_world(mat, blend="additive", shading="unlit", two_sided=False, nanite=False)
    cam = w.g.expr(unreal.MaterialExpressionCameraVectorWS, *w.pos(7))
    w.out(w.custom("RespawnSweep", SWEEP_HLSL,
                   [("WP", w.wp()), ("N", w.vnormal()), ("V", cam), ("CarPos", w.vector("CarPos", (0.0, 0.0, 0.0))),
                    ("CarFwd", w.vector("CarFwd", (1.0, 0.0, 0.0))), ("Reach", w.scalar("Reach", 270.0)),
                    ("Progress", w.scalar("Progress", 0.0)), ("Ghost", w.scalar("Ghost", 0.0)),
                    ("Tint", w.vector("Tint", (0.1, 0.8, 1.0))), ("Strength", w.scalar("Strength", 4.0))], 3, col=2), "MP_EMISSIVE_COLOR")


def import_fx_meshes():
    """Game/SourceArt/Effects/meshes (build_wrecks.py) -> /Game/NeonApex/Effects."""
    import apex_import_assets as imp
    import apex_wheel_materials as wheels
    src = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()), "SourceArt", "Effects", "meshes")
    names = sorted(f[:-4] for f in os.listdir(src) if f.endswith(".fbx")) if os.path.isdir(src) else []
    if not names:
        error("no effect meshes in {}: run SourceArt/Effects/build_wrecks.py with Blender".format(src))
        return
    prev_dir, wheels.DIR = wheels.DIR, "/Game/NeonApex/Effects"
    prev = imp.force_legacy_fbx()
    try:
        for name in names:
            lods = [(1.0, 1.0), (0.35, 0.28), (0.1, 0.08)] if name.startswith("SM_Wreck") else [(1.0, 1.0), (0.4, 0.02)]
            if wheels.import_mesh(os.path.join(src, name + ".fbx"), name, lods) is None:
                error("import of {} failed".format(name))
    finally:
        imp.restore_fbx(prev)
        wheels.DIR = prev_dir


def import_smoke_sheet():
    """T_FX_SmokeSheet from Game/SourceArt/Smoke (bake_smoke_sheet.py there); re-imported when the PNG is newer."""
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
        error("smoke texture import failed: {}".format(src))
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
    sheet = import_smoke_sheet()
    if sheet is None:
        raise RuntimeError("no smoke texture")
    data, roll = w.cd(4, 0.35), w.cd(5, 0.0)

    def look(fine):
        uv = w.custom("SmokeUV{}".format(fine), SMOKE_UV_HLSL,
                      [("UV", w.uv(0)), ("Data", data), ("Fine", w.const(float(fine)))], 2, col=5)
        node = w.g.expr(unreal.MaterialExpressionTextureSampleParameter2D, *w.pos(4))
        node.set_editor_property("parameter_name", "SmokeSheet")
        node.set_editor_property("texture", sheet)
        S.set_prop(node, "sampler_type", S.enum_value(unreal.MaterialSamplerType, "SAMPLERTYPE_LINEAR_COLOR"))
        w.link_any(uv, node, ("UVs", "Coordinates"))
        return node, "RGBA"
    m = w.custom("SmokeLit", SMOKE_HLSL,
                 [("UV", w.uv(0)), ("S1", look(0)), ("S2", look(1)), ("Data", data), ("Roll", roll), ("WP", w.wp()),
                  ("KeyView", w.vector("KeyView", (0.0, 1.0, 0.0))),            # light in view axes: right, up, towards the lens
                  ("KeyColor", w.vector("KeyColor", (0.5, 0.5, 0.5))),
                  ("AmbientColor", w.vector("AmbientColor", (0.2, 0.2, 0.22))),
                  ("LampPos", w.vector("LampPos", (0.0, 0.0, 0.0))), ("LampColor", w.vector("LampColor", (0.0, 0.0, 0.0))),
                  ("LampReach", w.scalar("LampReach", 85.0)),
                  ("I0", w.cd(0, 1.0)), ("I1", w.cd(1, 1.0)), ("I2", w.cd(2, 1.0))], 4, col=2)
    w.out(w.custom("SmokeRGB", "return M.rgb;", [("M", m)], 3, col=1), "MP_EMISSIVE_COLOR")
    fade = w.g.expr(unreal.MaterialExpressionDepthFade, *w.pos(3))
    S.set_prop(fade, "opacity_default", 1.0, required=False)
    S.set_prop(fade, "fade_distance_default", 45.0, required=False)
    depth = w.g.expr(unreal.MaterialExpressionPixelDepth, *w.pos(3))
    w.out(w.custom("SmokeAlpha", SMOKE_ALPHA_HLSL,
                   [("M", m), ("I3", w.cd(3, 1.0)), ("Opacity", w.scalar("Opacity", 1.0)), ("DF", fade), ("Depth", depth),
                    ("NearFade", w.scalar("NearFade", 420.0))], 1, col=1), "MP_OPACITY")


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
    only = os.environ.get("APEX_VFX_ONLY", "").split(",") if os.environ.get("APEX_VFX_ONLY") else None    # quick rebuild of some masters
    if not only or "meshes" in only:
        import_fx_meshes()
    for name, builder in ((JET_MASTER, build_jet_master), (GLOW_MASTER, build_glow_master), (SPARK_MASTER, build_spark_master),
                          (SHOCK_MASTER, build_shock_master), (DAMAGE_MASTER, build_damage_master), (SWEEP_MASTER, build_sweep_master),
                          (ROAD_MARK_MASTER, build_road_mark_master),
                          (SMOKE_MASTER, build_smoke_card_master)):
        if only and name not in only:
            continue
        if not awm.build_master(ctx, name, builder):
            error("{} did not build cleanly".format(name))
    if only:
        return len(ERRORS)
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
