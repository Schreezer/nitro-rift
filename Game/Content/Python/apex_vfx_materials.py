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
  M_Apex_NitroJet     nitro exhaust: a ray-marched volume on an engine cube (sheath, white core, shock diamonds, torn tip), so it
                      looks right from every angle and stops at the road and the bodywork. Driven by
                      UApexVehicleFXComponent::UpdateJets (tier colours, size in cm, Ignite).
  M_Apex_FXGlow       unlit additive card: the glow on a pipe mouth, or (Road 1) the jet's light on the asphalt.
  M_Apex_Spark        unlit additive spark cards. Instance data: 0 heat, 1 kind (0 streak, 1 flash), 2 gain, 3 opacity.
  M_Apex_ShockWall    the shock front: bends what is behind it, with a thin lit lip (SM_FX_ShockWall).
  M_Apex_CarDamage    overlay for wrecked bodies: bare metal in scrapes, primer in chips, soot where it is crushed (body space).
  M_Apex_CarSweep     overlay for a car put back on the road: a band of light from nose to tail, then a fading rim (Ghost).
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
GLOW_MASTER = "M_Apex_FXGlow"
SPARK_MASTER = "M_Apex_Spark"
SHOCK_MASTER = "M_Apex_ShockWall"
DAMAGE_MASTER = "M_Apex_CarDamage"
SWEEP_MASTER = "M_Apex_CarSweep"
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
// The jet as a volume inside its box (engine cube): cm, x runs from the pipe mouth, yz across. Ray from the lens through this pixel.
float3 S = float3(max(Len, 1.0), max(Wide, 1.0), max(Wide, 1.0));
float3 a = CamL * 0.01 * S + float3(S.x * 0.5, 0.0, 0.0);
float3 d = PixL * 0.01 * S + float3(S.x * 0.5, 0.0, 0.0) - a;
float dist = length(d);
float2 lim = float2(max(0.0, min(-a.x / d.x, (S.x - a.x) / d.x)), min(SceneT, max(-a.x / d.x, (S.x - a.x) / d.x)));
// Only the slice of the ray inside a cone that just holds the flame (2.2 pipe radii at the mouth, 0.9 at the tip) is marched.
float cn = -1.3 * Pipe / S.x, cm = 2.2 * Pipe + cn * a.x;
float qa = dot(d.yz, d.yz) - cn * cn * d.x * d.x;
if (qa < 1e-3 * dist * dist) { cn = 0.0; cm = 2.1 * Pipe; qa = max(dot(d.yz, d.yz), 1e-4); }   // straight down the barrel: a cylinder
float qb = (dot(a.yz, d.yz) - cn * cm * d.x) / qa;
float qc = (dot(a.yz, a.yz) - cm * cm) / qa;
float disc = qb * qb - qc;
if (disc <= 0.0) { return float4(0.0, 0.0, 0.0, 0.0); }
disc = sqrt(disc);
lim = float2(max(lim.x, -qb - disc), min(lim.y, -qb + disc));
if (lim.y <= lim.x) { return float4(0.0, 0.0, 0.0, 0.0); }
float ign = saturate(Ignite);
float t = frac(T * 0.02) * 50.0;
int steps = (int)clamp(Steps, 3.0, 14.0);
float dt = (lim.y - lim.x) / float(steps);
float k = lim.x + dt * (0.1 + 0.8 * Dither);
// The fine tear of the flame once per ray, where it passes closest to the axis; only the long streaks are read at every step.
float3 pm = a + d * clamp(-qb, lim.x, lim.y);
float fine = NOISE(float2((pm.z - pm.y * 0.7) / 44.0 + Seed * 1.7, pm.x / 640.0 - frac(t * 1.7))).b * 0.75;
float cell = Pipe * 5.6;                 // one shock cell, cm
float body = 0.0, hot = 0.0, tip = 0.0;
for (int i = 0; i < steps; ++i, k += dt)
{
    float3 p = a + d * k;
    float x = saturate(p.x / S.x);
    p.yz += float2(sin(t * 23.0 + Seed * 40.0 - x * 7.0), cos(t * 19.0 + Seed * 23.0 - x * 6.0)) * (Pipe * 0.6 * x * x);
    float r = length(p.yz);
    // Streaks drawn out along the flow (the packed noise runs along V), torn finer towards the tip.
    float2 nuv = float2((p.y + p.z * 0.6) / 58.0 + Seed, p.x / 380.0 - frac(t * 2.3));
    float turb = saturate(NOISE(nuv).g * 0.75 + fine);
    float ph = p.x / cell;
    float near = saturate(k * dist / 150.0 - 0.4);      // melts away in front of the lens
    float live = saturate((Diamonds - ph) * 0.7) * saturate(1.2 - x);
    // Swells out of the pipe, then a long taper to nothing. The outline stays straight: pinched at every cell it read as beads.
    float R = Pipe * lerp(0.95, 1.55, smoothstep(0.0, 0.10, x)) * lerp(1.0, 0.95 + 0.07 * abs(sin(ph * 3.14159)), live) * lerp(1.0, 0.10, smoothstep(0.04, 0.9, x));
    float q = r / R;
    float den = saturate(exp(-q * q * 1.9) * (0.15 + 0.35 * turb + 1.5 * turb * turb) - x * 0.42 - 0.06) * saturate(p.x / (Pipe * 0.8));
    float shell = exp(-(q - 0.80) * (q - 0.80) * 18.0);
    den *= (0.55 + 0.45 * shell) * (1.0 - 0.6 * x);
    float jet = exp(-q * q * 13.0) * pow(saturate(1.0 - x * 1.1), 1.3) * (0.7 + 0.9 * turb);
    // Shock diamonds: spindles in the core, each weaker than the one before.
    float f = abs(frac(ph) - 0.5) * 2.0;
    float dia = saturate(1.0 - f * 1.1 - q * 2.1) * live * pow(0.80, floor(ph));
    den *= near;
    body += den;
    tip += den * x;
    hot += (jet * 1.35 + dia * DiamondStrength * 3.0) * near;
}
float path = dt * dist / Pipe;           // optical depth in pipe radii: the same jet from the side, from behind, from above
float B = 1.0 - exp(-body * path * 0.80);
float H = hot * path * 0.34;
float3 col = lerp(EdgeColor, TipColor, saturate(tip / max(body, 1e-3) * 1.3));
float3 c = col * (B * BodyGain * 0.62) + lerp(col, CoreColor, saturate(H * 1.6)) * (H * CoreGain);
return float4(c * (Intensity * ign), saturate(B * 0.8 + H) * Cover * ign);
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
    float wash = exp(-q.y * q.y * 7.0) * smoothstep(1.0, 0.7, abs(q.y));
    float streak = exp(-q.y * q.y * 90.0) * Wet;                 // a wet road mirrors the core
    return EdgeColor * (Intensity * Ignite * along * (wash * (0.70 + 0.5 * grain) + streak * (0.6 + 0.7 * grain)));
}
// Pipe mouth: a small white-hot disc in a ragged coloured halo.
float r = length(q);
float rag = 0.8 + 0.4 * NoiseA;
float disc = exp(-r * r * 38.0);
float halo = exp(-r * r * 9.0 / rag) * smoothstep(1.0, 0.65, r);
return (CoreColor * (disc * 1.25) + EdgeColor * (halo * 0.32 * rag)) * (Intensity * Ignite);
"""

SPARK_HLSL = r"""
// One card per spark. U runs from the cold tail to the head. Heat 1 = just struck (white), 0 = dull red.
float y = abs(UV.y * 2.0 - 1.0);
if (Kind > 0.5)
{
    // Flash where metal strikes: a hot point with thin uneven rays.
    float2 q = UV * 2.0 - 1.0;
    float r = length(q);
    float a = atan2(q.y, q.x);
    float rays = pow(abs(sin(a * 3.0 + Heat * 40.0)), 24.0) * 0.7 + pow(abs(sin(a * 5.0 - Heat * 17.0)), 40.0);
    float g = exp(-r * r * 60.0) * 3.0 + exp(-r * 9.0) * 0.5 + rays * exp(-r * 5.5) * 0.6;
    return float3(1.0, 0.78, 0.50) * (g * smoothstep(1.0, 0.6, r) * Alpha * Gain * Strength);
}
float u = saturate(UV.x);
float w = lerp(0.30, 1.0, u * u) * sqrt(saturate((1.0 - u) * 5.0));   // a needle: thin towards the tail, the head drawn to a point
float across = saturate(1.0 - (y / max(w, 0.02)) * (y / max(w, 0.02)));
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
float n = NoiseA * 0.65 + NoiseB * 0.35;
float band = smoothstep(0.0, 0.25, v) * smoothstep(1.0, 0.62, v);
float2 dir = normalize(mul((float3x3)ResolvedView.TranslatedWorldToView, N).xy + 1e-4);
float2 off = float2(dir.x, -dir.y) * (band * (0.55 + 0.9 * n));
float lip = exp(-pow((v - 0.80) * 9.0, 2.0)) * (0.35 + 1.1 * n * n);
float veil = smoothstep(1.0, 0.1, v) * smoothstep(0.35, 0.75, n);
return float4(off * Amount, veil * Amount, lip * Amount);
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
                    ("Len", w.scalar("Len", 200.0)), ("Wide", w.scalar("Wide", 24.0)), ("Pipe", w.scalar("Pipe", 5.0)),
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
    uv = w.custom("GlowUV", "return UV * 0.23 + float2(0.0, -frac(T * 1.7));", [("UV", w.uv(0)), ("T", w.time())], 2, col=4)
    glow = w.custom("FXGlow", GLOW_HLSL,
                    [("UV", w.uv(0)), ("WP", w.wp()), ("NoiseA", swizzle(w, "GlowN", w.tex("Noise", ("T_VFX_Noise_Packed_M",), uv, (0.5, 0.5, 0.2, 1.0)), "return C.r;", 1)),
                     ("Wet", w.mpc("Wetness")), ("CoreColor", w.vector("CoreColor", (0.8, 0.92, 1.0))),
                     ("EdgeColor", w.vector("EdgeColor", (0.03, 0.3, 1.0))), ("Intensity", w.scalar("Intensity", 6.5)),
                     ("Ignite", w.scalar("Ignite", 1.0)), ("Road", w.scalar("Road", 0.0))], 3, col=2)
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
    m = w.custom("ShockWave", SHOCK_HLSL,
                 [("UV", w.uv(0)), ("N", w.vnormal()), ("NoiseA", noise("A", 9.0, 0.35, 1.1)), ("NoiseB", noise("B", 23.0, 0.9, 1.9)),
                  ("Amount", w.scalar("Amount", 1.0))], 4, col=3)
    fade = w.g.expr(unreal.MaterialExpressionDepthFade, *w.pos(3))
    S.set_prop(fade, "opacity_default", 1.0, required=False)
    S.set_prop(fade, "fade_distance_default", 30.0, required=False)
    w.out(w.custom("ShockGlow", "return Tint * (M.w * Glow * F) + Dust * (M.z * Veil * F);",
                   [("M", m), ("F", fade), ("Tint", w.vector("Tint", (0.6, 0.75, 1.0))), ("Glow", w.scalar("Glow", 1.0)),
                    ("Dust", w.vector("Dust", (0.1, 0.1, 0.1))), ("Veil", w.scalar("Veil", 0.2))], 3, col=2), "MP_EMISSIVE_COLOR")
    w.out(w.custom("ShockVeil", "return saturate(M.z * Veil * F);", [("M", m), ("F", fade), ("Veil", w.scalar("Veil", 0.2))], 1, col=2), "MP_OPACITY")
    w.out(w.custom("ShockBend", "return M.xy * (Bend * F);", [("M", m), ("F", fade), ("Bend", w.scalar("Bend", 0.022))], 2, col=2), "MP_REFRACTION")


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
    only = os.environ.get("APEX_VFX_ONLY", "").split(",") if os.environ.get("APEX_VFX_ONLY") else None    # quick rebuild of some masters
    if not only or "meshes" in only:
        import_fx_meshes()
    for name, builder in ((JET_MASTER, build_jet_master), (GLOW_MASTER, build_glow_master), (SPARK_MASTER, build_spark_master),
                          (SHOCK_MASTER, build_shock_master), (DAMAGE_MASTER, build_damage_master), (SWEEP_MASTER, build_sweep_master),
                          (GROUND_MASTER, build_ground_master), (SMOKE_MASTER, build_smoke_card_master)):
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
