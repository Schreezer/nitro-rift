"""NITRO RIFT materials for what passes close to the lens: side traffic, race traffic, spectators, barriers, boost pads.

  M_Apex_LifeContact   contact shadow under side-traffic cars (AApexWorldLife::UpdateLane)
  M_Apex_CarContact    what every racer and civilian car does to the road under it (ApexCarGround): drawn after the lights
  M_Apex_Traffic       civilian cars: one slot per body, one sheet per vehicle (SourceArt/TrafficCars). The car's own colour goes
                       where the sheet says paint: Color x instance custom data 0..2. Glass is a picture of the cabin that slides
                       with the eye. MI_Traffic_<Name> sits on the mesh itself; UApexAssetRegistry sets colour and lamps.
  M_Apex_Spectators    masked cards of SourceArt/Crowd: instance data 4 picks a standing person, UV1 = (random, movement)
  M_Apex_Barrier       cast concrete of the track walls (SourceArt/Barrier), see BARRIER_* for the vertex layout AApexTrack writes
  M_Apex_BoostPad      one plate: rubber deck, steel frame, LED arrows that run towards the driver's exit
  M_Apex_TrackPaint    DBuffer paint on the asphalt (start line)

Imports its textures and meshes from Game/SourceArt when they are missing or older than their source.
Run on its own: -run=pythonscript -script=<this file>, or import it and call main(). main(only=("traffic", "crowd", "barrier", "pads", "contact"))
"""
import json
import os
import sys
import traceback

import unreal

import apex_surface_detail as DETAIL

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

MASTER = "M_Apex_LifeContact"
ERRORS = []
AWM = None
IMP = None
EAL = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
TRAFFIC = ("Sedan", "Hatchback", "Taxi", "Van", "BoxTruck", "Bus", "Police")
TRAFFIC_DIR, CROWD_DIR, TRACK_DIR = "/Game/NeonApex/Traffic", "/Game/NeonApex/Crowd", "/Game/NeonApex/Barrier"

# D: 0 in the middle of the quad, 1 at its edge. A 4.8 x 2.0 m car in a 6.0 x 3.2 m quad covers 0.80 x 0.63 of it.
CONTACT_HLSL = """
float2 D = abs(UV - 0.5) * 2.0;
float2 Body = 1.0 - smoothstep(float2(0.62, 0.42), float2(1.0, 1.0), D);
float Core = Body.x * Body.y;
float2 T = (D - float2(0.47, 0.50)) / float2(0.13, 0.13);
float Tyre = exp(-dot(T, T));
return saturate(0.86 * sqrt(Core) + 0.5 * Tyre * Core);
"""


# A box round the car's footprint, drawn after the lighting: it takes light away from whatever is on the road there (lamps, sun,
# headlight pools, the road's own analytic reflections and its mirror image), which a DBuffer decal cannot do: that one only
# blackens the asphalt's colour, and on a wet road at night nearly all the light is reflection. Everything is in car space, cm:
# x forward, y right, z above the plane the tyres stand on.
CAR_CONTACT_HLSL = r"""
float3 S = float3(BoxX, BoxY, BoxZ) * 0.02;
float3 O = float3(OffsetX, 0.0, OffsetZ);
float3 L = CamL + (PixL - CamL) * SceneT;                 // the road seen through this pixel, in the box (-50..50)
float3 P = L * S + O;
float3 C = CamL * S + O;
float2 e = abs(L.xy) * 0.02;
// The road only: up the first centimetres of a tyre, and nothing above that. Under a car in the air the road may curve up out of
// the plane of the box, and there is no tyre to keep clear of.
float keep = (1.0 - smoothstep(4.0 + 0.10 * Height, 15.0 + 0.22 * Height, P.z)) * smoothstep(-60.0, -22.0, P.z) * smoothstep(1.0, 0.86, e.x) * smoothstep(1.0, 0.86, e.y);
if (keep < 0.002) { return float4(0.0, 0.0, 0.0, 0.0); }
float up = saturate(Height / 220.0);
float2 hs = float2(HalfL, HalfW);

// The part of the sky and street the body hides from this point: a plate at floor height. Close to the road it is black with an
// edge a hand wide; as the car rises the same formula makes it wide, soft and pale.
float grow = lerp(lerp(12.0, 3.0, Day), 0.0, up);                           // by day half the sky reaches the road at the bumper's edge
float plate = lerp(15.0, 18.0, Day) + Height;          // the tail hangs higher than the sills, and by day it is the tail one sees under
float hh = plate * plate;
float2 a = -(hs + grow) - P.xy, b = (hs + grow) - P.xy;
float2 f = 0.5 * (b / sqrt(b * b + hh) - a / sqrt(a * a + hh));
float body = saturate(f.x * f.y);
body = lerp(body, smoothstep(0.02, lerp(0.88, 0.99, Day), body), 1.0 - up) * lerp(lerp(0.97, 0.955, Day), 0.80, up);
float2 q = abs(P.xy) - (hs - 40.0);
float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - 40.0;      // distance to the outline
float wall = 0.34 * (1.0 - max(d, 0.0) / sqrt(d * d + 3600.0)) * saturate(1.0 - Height / 60.0);

// Tyres: black where they stand.
bool front = P.x > 0.5 * (FrontX + RearX);
float2 w = float2(P.x - (front ? FrontX : RearX), abs(P.y) - (front ? FrontY : RearY));
float touch = front ? (P.y < 0.0 ? Contact.x : Contact.y) : (P.y < 0.0 ? Contact.z : ContactRR);
float2 wq = max(abs(w) - float2(13.0, max(TyreHalfW - 1.0, 2.0)), 0.0) * float2(1.0 / 17.0, 1.0 / 11.0);
float tyre = exp(-dot(wq, wq)) * touch * 0.985;

// By day the sun is most of the light, and its shadow lies elsewhere: a car in the air only takes a little sky away.
float dark = 1.0 - (1.0 - body) * (1.0 - wall);
dark *= lerp(1.0, 0.30 * (1.0 - smoothstep(150.0, 420.0, Height)), Day * smoothstep(6.0, 60.0, Height));

// A wet road mirrors the car: a dark, soft standing shape under it, and the lamps in it. Follow the mirrored ray to the car.
float3 V = normalize(P - C);
float3 R = float3(V.xy, max(-V.z, 0.0));
float graze = saturate(1.15 - 1.25 * R.z);
float2 rr = float2(abs(R.x) < 1e-3 ? 1e-3 : R.x, abs(R.y) < 1e-3 ? 1e-3 : R.y);
float2 t0 = (-hs - P.xy) / rr, t1 = (hs - P.xy) / rr;
float2 tn = min(t0, t1), tf = max(t0, t1);
float enter = max(max(tn.x, tn.y), 0.0);
float inside = saturate((min(tf.x, tf.y) - enter) / 45.0);
// The further from the car, the more the rough road smears its image: straight-edged columns of dark ran down to the camera.
float smear = 14.0 + 0.16 * enter;
inside *= (1.0 - smoothstep(HalfW - 2.0 * smear, HalfW, abs(P.y + R.y * enter))) / (1.0 + enter / 700.0);
float mirror = inside * (1.0 - smoothstep(0.55, 1.25, R.z * enter / BodyZ)) * Wet * graze * Mirror * (1.0 - up) * (1.0 - up);
dark = 1.0 - (1.0 - saturate(dark)) * (1.0 - tyre) * (1.0 - mirror);

float3 light = float3(0.0, 0.0, 0.0);
if (TailStrength + GlowStrength > 0.004)
{
    // Asphalt grain, so the light lies in the road. Gone before it is finer than a pixel.
    float2 W = CamW.xy + (PixW.xy - CamW.xy) * SceneT;                   // the light moves with the car, the stones do not
    float2 gp = W * 0.42;
    float2 gi = floor(gp), gf = frac(gp);
    gf = gf * gf * (3.0 - 2.0 * gf);
#define APEX_GH(o) frac(sin(dot(fmod(gi + (o), 289.0), float2(12.9898, 78.233))) * 43758.5453)
    float grain = lerp(lerp(APEX_GH(float2(0, 0)), APEX_GH(float2(1, 0)), gf.x), lerp(APEX_GH(float2(0, 1)), APEX_GH(float2(1, 1)), gf.x), gf.y);
#undef APEX_GH
    float k = lerp(1.0, 0.70 + 0.60 * grain, saturate(1.0 - length(P - C) / 2600.0));
    if (R.x > 0.02 && TailStrength > 0.0)
    {
        float t = max((-HalfL - P.x) / R.x, 0.0);
        float zr = R.z * t, yr = P.y + R.y * t;
        float lat = max(abs(abs(yr) - LampY) - LampHalf, 0.0) / (9.0 + 0.05 * t);
        float lamp = LampZ + Height;                                        // in the air the lamps stand higher in the mirror
        float rise = (zr - lamp) / (LampZ * (zr > lamp ? 1.15 : 0.80) + 0.4 * Height);
        float run = exp(-rise * rise) + 0.35 * exp(-zr / LampZ) * (1.0 - up);           // lit from the tyre line on, hottest where the lamp stands in the mirror
        float2 tp = W * float2(0.021, 0.027);
        float torn = 0.72 + 0.28 * sin(tp.x * 1.7 + sin(tp.y * 2.3) * 1.6) * sin(tp.y * 1.9 - tp.x * 0.8);
        float from = 1.0 - smoothstep(-HalfL + 20.0, -HalfL + 90.0, P.x);
        light += TailColor * (TailStrength * k * graze * from * lerp(0.25, 1.0, Wet) * (exp(-lat * lat) * run * torn * StreakGain
                 + exp(-pow(abs(yr) / (HalfW * 1.15), 4.0)) * exp(-zr / (LampZ * 1.6)) * WashGain * (1.0 - up)));
    }
    // Underglow: along the sills, starting outside the shadow. Glow touching the bodywork reads as a hovercraft.
    float sill = smoothstep(0.35, 0.95, abs(P.y) / max(HalfW, 1.0)) * lerp(0.10, 1.0, smoothstep(HalfL + 10.0, HalfL - 70.0, abs(P.x)));
    light += GlowColor * (GlowStrength * GlowGain * k * sill * smoothstep(6.0, 40.0, d) * exp(-max(d - 24.0, 0.0) / 26.0));
}
return float4(light, dark) * keep;
"""


def error(msg):
    ERRORS.append(msg)
    unreal.log_error("APEX_LIFE: " + msg)


def log(msg):
    unreal.log("APEX_LIFE: " + msg)


def build(ctx, mat, w):
    S = AWM.S
    S.configure(mat, blend="translucent", shading="lit")
    S.set_prop(mat, "material_domain", S.enum_value(unreal.MaterialDomain, "MD_DEFERRED_DECAL"))
    S.set_prop(mat, "used_with_instanced_static_meshes", True, required=False)
    op = w.custom("LifeContact", CONTACT_HLSL, [("UV", w.uv(0))], 1, col=2)
    w.out(w.custom("LifeContactBase", "return float3(0.003, 0.003, 0.004) + 0.0 * O;", [("O", op)], 3, col=1), "MP_BASE_COLOR")
    w.out(w.scalar("ShadowRoughness", 1.0), "MP_ROUGHNESS")
    w.out(w.scalar("ShadowSpecular", 0.0), "MP_SPECULAR")
    w.out(w.scalar("ShadowMetallic", 0.0), "MP_METALLIC")
    w.out(op, "MP_OPACITY")


def build_car_contact(ctx, mat, w):
    S = AWM.S
    AWM.configure_world(mat, blend="translucent", shading="unlit", two_sided=False, nanite=False)
    S.set_prop(mat, "blend_mode", S.enum_value(unreal.BlendMode, "BLEND_ALPHA_COMPOSITE"))
    import apex_vfx_materials as vfx
    vfx.AWM = AWM
    ratio = w.custom("ContactT", "return D / max(P, 1.0);", [("D", w.g.expr(unreal.MaterialExpressionSceneDepth, *w.pos(5))),
                                                             ("P", w.g.expr(unreal.MaterialExpressionPixelDepth, *w.pos(5)))], 1, col=3)
    names = (("BoxX", 495.0), ("BoxY", 225.0), ("BoxZ", 40.0), ("OffsetX", -160.0), ("OffsetZ", -20.0), ("HalfL", 225.0), ("HalfW", 95.0), ("BodyZ", 115.0),
             ("FrontX", 135.0), ("RearX", -135.0), ("FrontY", 82.0), ("RearY", 82.0), ("TyreHalfW", 13.0), ("Height", 0.0), ("Day", 0.0), ("Mirror", 0.60),
             ("LampY", 62.0), ("LampZ", 74.0), ("LampHalf", 9.0), ("GlowStrength", 0.0), ("TailStrength", 0.0), ("GlowGain", 0.24), ("StreakGain", 0.55), ("WashGain", 0.05))
    m = w.custom("CarContact", CAR_CONTACT_HLSL,
                 [("CamL", vfx.local_point(w, w.cam())), ("PixL", vfx.local_point(w, w.wp())), ("SceneT", ratio),
                  ("Contact", w.vector("TyreContact", (1.0, 1.0, 1.0))), ("ContactRR", w.scalar("TyreContactRR", 1.0)), ("Wet", w.mpc("Wetness")),
                  ("CamW", w.cam()), ("PixW", w.wp()), ("GlowColor", w.vector("GlowColor", (0.0, 0.9, 1.0))), ("TailColor", w.vector("TailColor", (1.0, 0.03, 0.02)))]
                 + [(n, w.scalar(n, v)) for n, v in names], 4, col=2)
    w.out(w.custom("ContactLight", "return M.rgb;", [("M", m)], 3, col=1), "MP_EMISSIVE_COLOR")
    w.out(w.custom("ContactDark", "return M.a;", [("M", m)], 1, col=1), "MP_OPACITY")


# ------------------------------------------------------------------------------------------------ traffic

# The cabin lies behind the glass: slide its picture against the eye. Black print, seals and pillars (darker than any part of the
# cabin) stay where they are, on the glass.
TRAFFIC_SLIDE_HLSL = r"""
float3 v = mul(Parameters.TangentToWorld, Parameters.CameraVector);
float2 o = -v.xy / max(v.z, 0.4) * SlideCm * PxPerCm / 2048.0;
float g = 1.0 - smoothstep(0.045, 0.075, M.g);
return UV + o * g;
"""
TRAFFIC_BASE_HLSL = r"""
float glass = 1.0 - smoothstep(0.045, 0.075, M.g);
float l0 = dot(C.rgb, 0.3333), l1 = dot(D.rgb, 0.3333);
float slide = glass * smoothstep(0.0078, 0.0092, l0) * smoothstep(0.0078, 0.0092, l1) * step(M.a, 0.2);
float3 c = lerp(C.rgb, D.rgb, slide);
c *= 1.0 - 0.62 * glass * step(M.a, 0.2);              // tinted: a lamp on the pane must not turn the cabin into a lit wall
float3 body = 0.80 * Color * float3(I0, I1, I2);
c = lerp(c, body, C.a);
// One of 32 number plates over the painted one: a race car is told which (PlateCell), a batch takes it from its paint.
float2 pa = (UV - PlateA.xy) / (PlateA.z * float2(23.0, 5.2)), pb = (UV - PlateB.xy) / (PlateB.z * float2(23.0, 5.2));
bool rear = all(abs(pb) < 1.0);
if (rear || all(abs(pa) < 1.0))
{
    float2 q = (rear ? pb : pa) * 0.5 + 0.5;
    float n = PlateCell >= 0.0 ? PlateCell : floor(frac(sin(dot(float3(I0, I1, I2), float3(78.233, 37.719, 11.135))) * 4375.85) * 32.0);
    float2 k = float2(0.25, 0.125);
    float2 g = k / ((rear ? PlateB.z : PlateA.z) * float2(46.0, 10.4));
    c = Plates.SampleGrad(PlatesSampler, (float2(fmod(n, 4.0), floor(n * 0.25)) + clamp(q, 0.02, 0.98)) * k, ddx(UV) * g, ddy(UV) * g).rgb;
}
return c * lerp(1.0, M.r, 0.55);
"""
TRAFFIC_ROUGH_HLSL = "float g = M.g * lerp(1.0, 0.72, C.a); return clamp(g + Dust * (1.0 - g) * step(0.1, M.g), 0.04, 1.0);"
TRAFFIC_EMIS_HLSL = r"""
float glass = (1.0 - smoothstep(0.045, 0.075, M.g)) * step(M.a, 0.2);
float2 pb = (UV - PlateB.xy) / (PlateB.z * float2(23.0, 5.2));
float plate = all(abs(pb) < 1.0) ? PlateLight * NightEnv * saturate(LampGain) * (1.35 - 0.35 * saturate(pb.y * PlateDown + 1.0)) : 0.0;     // the number plate under its two lamps
return C.rgb * (M.a * LampGain) + City + Base * (glass * NightEnv * CabinLight + plate);   // dashboard and street light in the cabin
"""
# The same streets the racers mirror (apex_car_materials.NIGHT_ENV_HLSL), so civilian paint and glass are as wet as theirs at night.
TRAFFIC_CITY_HLSL = r"""
float glass = (1.0 - smoothstep(0.045, 0.075, M.g)) * step(M.a, 0.2);
float gloss = saturate(C.a + glass);
if (gloss < 0.02) { return float3(0.0, 0.0, 0.0); }
float coatF = 0.065 + 0.935 * pow(1.0 - nvN, 4.0);
float3 r = City.Sharp(nR, cP) * (coatF * (C.a * 0.95 + glass * 0.65));
if (nR.z < 0.06) { r += City.Soft(float3(nR.xy, abs(nR.z) * 0.6), cP) * ((coatF + 0.08) * 1.2 * C.a * smoothstep(0.06, -0.12, nR.z)); }
r += City.Soft(nR, cP) * lerp(float3(0.04, 0.04, 0.04), Color * float3(I0, I1, I2), 0.5) * (0.34 * C.a * lerp(0.35, 1.0, pow(1.0 - nvN, 1.5)));
r = lerp(r, dot(r, float3(0.30, 0.45, 0.25)) * float3(1.0, 0.96, 0.92), 0.45 * C.a + 0.50 * glass);   // the car keeps its own colour, and one sign does not dye a whole pane
return r * (NightEnv * M.r * lerp(1.0, 0.5, C.a));
"""


def build_traffic(ctx, mat, w):
    AWM.configure_world(mat, shading="lit")
    uv = w.uv(0)
    c = w.tex("SheetC", ("T_Traffic_Sedan_C",), uv, (0.3, 0.3, 0.3, 1.0))
    m = w.tex("SheetM", ("T_Traffic_Sedan_M",), uv, (1.0, 0.3, 0.0, 0.0))
    n = w.tex("SheetN", ("T_Traffic_Sedan_N",), uv, (0.0, 0.0, 1.0, 1.0))
    suv = w.custom("CabinSlide", TRAFFIC_SLIDE_HLSL, [("UV", uv), ("M", m), ("SlideCm", w.scalar("SlideCm", 11.0)),
                                                      ("PxPerCm", w.scalar("PxPerCm", 4.0))], 2, col=5)
    d = w.tex("SheetC", ("T_Traffic_Sedan_C",), suv, (0.3, 0.3, 0.3, 1.0))
    tint = [("Color", w.vector("Color", (0.62, 0.63, 0.65))), ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2))]
    plates = w.g.expr(unreal.MaterialExpressionTextureObject, *w.pos(3))
    tex = texture(ctx, TRAFFIC_DIR, "TrafficCars", "T_Traffic_Plates", "TC_DEFAULT", True)
    plates.set_editor_property("texture", tex)
    AWM.S.set_prop(plates, "sampler_type", AWM.sampler_for(tex))
    base = w.custom("TrafficBase", TRAFFIC_BASE_HLSL,
                    [("C", c), ("D", d), ("M", m), ("UV", uv), ("Plates", plates), ("PlateCell", w.scalar("PlateCell", -1.0)),
                     ("PlateA", w.vector("PlateA", (-1.0, -1.0, 0.001))), ("PlateB", w.vector("PlateB", (-1.0, -1.0, 0.001)))] + tint, 3, col=1)
    w.out(base, "MP_BASE_COLOR")
    w.out(w.custom("TrafficMetal", "return M.b;", [("M", m)], 1, col=1), "MP_METALLIC")
    w.out(w.custom("TrafficRough", TRAFFIC_ROUGH_HLSL, [("C", c), ("M", m), ("Dust", w.scalar("Dust", 0.0))], 1, col=1), "MP_ROUGHNESS")
    w.out(w.custom("TrafficNormal", "return normalize(float3(N.xy, max(N.z, 0.1)));", [("N", n)], 3, col=1), "MP_NORMAL")
    w.out(w.custom("TrafficAO", "return M.r;", [("M", m)], 1, col=1), "MP_AMBIENT_OCCLUSION")
    w.out(w.custom("TrafficGloss", "return 0.5 + 0.5 * C.a;", [("C", c)], 1, col=1), "MP_SPECULAR")
    import apex_car_materials as car
    night = w.scalar("NightEnv", 0.0)
    city = w.custom("TrafficCity", "if (NightEnv <= 0.001) { return float3(0.0, 0.0, 0.0); }\n" + car.NIGHT_ENV_HLSL + TRAFFIC_CITY_HLSL,
                    [("NightEnv", night), ("WP", w.wp()), ("CamV", w.cam()), ("VN", w.vnormal()), ("C", c), ("M", m)] + tint, 3, col=2)
    w.out(w.custom("TrafficLamps", TRAFFIC_EMIS_HLSL, [("City", city), ("Base", base), ("NightEnv", night), ("CabinLight", w.scalar("CabinLight", 0.8)), ("UV", uv), ("PlateLight", w.scalar("PlateLight", 0.55)), ("PlateDown", w.scalar("PlateDown", 1.0)),
                                                       ("PlateB", w.vector("PlateB", (-1.0, -1.0, 0.001))), ("C", c), ("M", m), ("LampGain", w.scalar("LampGain", 12.0))], 3, col=1), "MP_EMISSIVE_COLOR")


# ------------------------------------------------------------------------------------------------ spectators

# Life = (random, movement + 2 at the top of the card).
SPEC_UV_HLSL = r"""
// A module of a stand (Phase = its number) is moved along the row of the sheet, so neighbours show other people.
float i = floor(max(Var, 0.0) + 0.5);
float k = floor(frac(Phase * 0.37) * 8.0);
return UV + float2((fmod(i, 8.0) + k) / 8.0, floor(i / 8.0) * 0.25);
"""
SPEC_RND_HLSL = "return frac(Life.x + Phase * 0.159155 + 0.37 * max(Var, 0.0));"
SPEC_BASE_HLSL = r"""
float a = frac(R * 7.31), b = frac(R * 23.17);
float3 t = lerp(0.62, 1.45, a * a) * lerp(float3(1.10, 0.97, 0.86), float3(0.90, 1.0, 1.14), b);
return BC.rgb * Color * t * float3(I0, I1, I2);
"""
SPEC_EMIS_HLSL = r"""
// Phone screens and torches; now and then one goes off as a flash.
float t = floor(Time * 9.0);
float flash = step(0.9965, frac(sin(R * 91.7 + t * 1.731) * 4375.85));
float g = saturate(N.b * 1.3 - 0.15);
return float3(0.80, 0.90, 1.0) * g * (Phones + Flash * flash) + Base * Fill;
"""
SPEC_WPO_HLSL = r"""
float top = step(1.5, Life.y);
float mv = Life.y - 2.0 * top;
float r1 = frac(R * 13.7), r2 = frac(R * 5.9);
float w = Time * lerp(5.0, 8.5, r1) + R * 40.0;
float jump = r2 > 0.45 ? abs(sin(w)) * 7.0 * mv * Excite : 0.0;
float sway = sin(Time * lerp(0.7, 1.9, r1) + R * 20.0) * lerp(1.2, 4.5, mv * Excite) * top;
return float3(sway, sway * 0.4, jump);
"""


def build_spectators(ctx, mat, w):
    AWM.configure_world(mat, blend="masked", shading="lit", two_sided=True)
    AWM.S.set_prop(mat, "opacity_mask_clip_value", 0.42, required=False)
    var, life = w.cd(4, -1.0), w.uv(1)
    cuv = w.custom("SpectatorCell", SPEC_UV_HLSL, [("UV", w.uv(0)), ("Var", var), ("Phase", w.cd(5))], 2, col=5)
    rnd = w.custom("SpectatorRandom", SPEC_RND_HLSL, [("Life", life), ("Phase", w.cd(5)), ("Var", var)], 1, col=5)
    bc = w.tex("CrowdBC", ("T_Crowd_BC",), cuv, (0.05, 0.05, 0.06, 1.0))
    n = w.tex("CrowdN", ("T_Crowd_N",), cuv, (0.5, 0.5, 0.0, 1.0))
    base = w.custom("SpectatorBase", SPEC_BASE_HLSL, [("BC", bc), ("R", rnd), ("Color", w.vector("Color", (1.0, 1.0, 1.0))),
                                                      ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2))], 3, col=2)
    w.out(base, "MP_BASE_COLOR")
    w.out(w.scalar("Roughness", 0.85), "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.2), "MP_SPECULAR")
    w.out(w.custom("SpectatorMask", "return BC.a;", [("BC", bc)], 1, col=1), "MP_OPACITY_MASK")
    w.out(w.custom("SpectatorNormal", "float2 q = N.rg * 2.0 - 1.0; return normalize(float3(q * 0.8, sqrt(saturate(1.0 - dot(q, q))) + 0.25));", [("N", n)], 3, col=1), "MP_NORMAL")
    w.out(w.custom("SpectatorLight", SPEC_EMIS_HLSL, [("N", n), ("R", rnd), ("Time", w.time()), ("Base", base), ("Phones", w.scalar("Phones", 3.0)),
                                                      ("Flash", w.scalar("Flash", 60.0)), ("Fill", w.vector("Fill", (0.62, 0.52, 0.42)))], 3, col=1), "MP_EMISSIVE_COLOR")
    w.out(w.custom("SpectatorMove", SPEC_WPO_HLSL, [("Life", life), ("R", rnd), ("Time", w.time()), ("Excite", w.mpc("CrowdExcite"))], 3, col=1), "MP_WORLD_POSITION_OFFSET")


# ------------------------------------------------------------------------------------------------ barrier

# UV0 = (0..1 along one 4 m cast, height / 4 m), UV1.x = metres along the road / 32 (whole turns taken off per cast).
# Vertex colour: R tyre rubber, G lamp on this cast, B name cell / 255, A (variant + random) / 4.
BARRIER_UV_HLSL = "return float2((UV.x + floor(VC.a * 3.999)) * 0.25, 1.0 - UV.y);"
BARRIER_NAME_UV_HLSL = r"""
float c = round(VC.b * 255.0);
return float2((fmod(c, 2.0) + saturate(UV.x)) * 0.5, (floor(c * 0.5) + clamp(1.0 - (UV.y * 4.0 - 0.27) / 0.70, 0.01, 0.99)) / 8.0);
"""
BARRIER_BASE_HLSL = r"""
float rnd = frac(VC.a * 3.999);
float c = round(VC.b * 255.0);
float z = UV.y * 4.0;
float coping = step(3.84, z);
float3 k = BC.rgb * Color * lerp(0.86, 1.12, rnd);
// names and hazard stripes, over the concrete and under the dirt
float p = P * step(0.5, c) * (1.0 - coping) * step(abs(z - 0.62), 0.35);
float3 pc = c > 11.5 && c < 12.5 ? float3(0.52, 0.34, 0.03) : (rnd > 0.55 ? PaintA : PaintB);
k = lerp(k, pc * (0.75 + 0.5 * BC.g / 0.55), p * 0.86);
// coping paint, worn off by weather
k = lerp(k, CapColor * (0.7 + 0.9 * BC.g), BC.a * CapAmount * coping);
float inner = 1.0 - coping;
k = lerp(k, float3(0.055, 0.048, 0.040), Wear.b * 0.34 * inner);
k = lerp(k, float3(0.50, 0.48, 0.45) * Color, Wear.g * 0.75 * inner * saturate(VC.r * 1.4));
k = lerp(k, float3(0.016, 0.016, 0.017), Wear.r * 0.88 * inner * VC.r);
// blown sand or road dirt settles at the foot and on the coping
k = lerp(k, Dust, DustAmount * saturate(exp(-z * 5.5) * 1.3 + 0.35 * coping));
return k * lerp(0.6, 1.0, ORM.r);
"""
BARRIER_ROUGH_HLSL = r"""
float z = UV.y * 4.0;
float r = ORM.g * lerp(1.0, 0.82, Wear.r * VC.r);
return clamp(lerp(r, 0.38, Wet * exp(-z * 7.0) * 0.8), 0.3, 1.0);
"""
BARRIER_EMIS_HLSL = "return BC.rgb * WashColor * (ORM.b * VC.g * WashStrength) + Base * Bounce * ORM.r;"


def build_barrier(ctx, mat, w):
    AWM.configure_world(mat, shading="lit")
    uv0 = w.uv(0)
    buv = w.custom("BarrierUV", BARRIER_UV_HLSL, [("UV", uv0), ("VC", vcolor4(w))], 2, col=5)
    nuv = w.custom("BarrierNameUV", BARRIER_NAME_UV_HLSL, [("UV", uv0), ("VC", vcolor4(w))], 2, col=5)
    wuv = w.custom("BarrierWearUV", "return float2(U1.x, 1.0 - min(UV.y, 0.955));", [("U1", w.uv(1)), ("UV", uv0)], 2, col=5)
    bc = w.tex("BarrierBC", ("T_Barrier_BC",), buv, (0.3, 0.3, 0.28, 0.0))
    n = w.tex("BarrierN", ("T_Barrier_N",), buv, (0.0, 0.0, 1.0, 1.0))
    orm = w.tex("BarrierORM", ("T_Barrier_ORM",), buv, (1.0, 0.85, 0.0, 1.0))
    wear = w.tex("BarrierWear", ("T_Barrier_Wear",), wuv, (0.0, 0.0, 0.0, 1.0))
    names = w.tex("BarrierPaint", ("T_Barrier_Paint",), nuv, (0.0, 0.0, 0.0, 0.0))
    vc4 = vcolor4(w)
    base = w.custom("BarrierBase", BARRIER_BASE_HLSL,
                    [("BC", bc), ("ORM", orm), ("Wear", wear), ("P", (names[0], "R")), ("VC", vc4), ("UV", uv0), ("Color", w.vector("Color", (1.0, 1.0, 1.0))),
                     ("PaintA", w.vector("PaintA", (0.60, 0.60, 0.58))), ("PaintB", w.vector("PaintB", (0.60, 0.60, 0.58))),
                     ("CapColor", w.vector("CapColor", (0.55, 0.22, 0.05))), ("CapAmount", w.scalar("CapAmount", 0.0)),
                     ("Dust", w.vector("Dust", (0.10, 0.09, 0.08))), ("DustAmount", w.scalar("DustAmount", 0.2))], 3, col=1)
    rough = w.custom("BarrierRough", BARRIER_ROUGH_HLSL, [("ORM", orm), ("Wear", wear), ("VC", vc4), ("UV", uv0), ("Wet", w.mpc("Wetness"))], 1, col=1)
    normal = w.custom("BarrierNormal", "return normalize(float3(N.xy * Strength, max(N.z, 0.1)));", [("N", n), ("Strength", w.scalar("NormalStrength", 1.0))], 3, col=1)
    base, rough, normal = DETAIL.finish_world(w, base, rough, w.scalar("Metallic", 0.0), normal, 0.5)   # grit and pores beside the car
    w.out(base, "MP_BASE_COLOR")
    w.out(rough, "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.35), "MP_SPECULAR")
    w.out(normal, "MP_NORMAL")
    w.out(w.custom("BarrierAO", "return ORM.r;", [("ORM", orm)], 1, col=1), "MP_AMBIENT_OCCLUSION")
    w.out(w.custom("BarrierWash", BARRIER_EMIS_HLSL, [("BC", bc), ("ORM", orm), ("VC", vc4), ("WashColor", w.vector("WashColor", (1.0, 0.72, 0.42))),
                                                      ("WashStrength", w.scalar("WashStrength", 3.0)), ("Base", base), ("Bounce", w.vector("Bounce", (0.0, 0.0, 0.0)))], 3, col=1), "MP_EMISSIVE_COLOR")


def vcolor4(w):
    """The vertex colour with its alpha (the node's first output is only RGB)."""
    def make():
        vc = w.vcolor()
        x, y = w.pos(6)
        node = w.g.expr(unreal.MaterialExpressionAppendVector, x, y)
        w.link_any((vc, ""), node, ("A",))
        w.link_any((vc, "A"), node, ("B",))
        return node
    return w._cached("vc4", make)


# ------------------------------------------------------------------------------------------------ boost pad, start line

PAD_COMMON = r"""
float2 p = P.xy * 0.01 * float2(LengthCm, WidthCm);            // cm, x along the road
float2 h = 0.5 * float2(LengthCm, WidthCm);
float2 e = h - abs(p);                                          // distance to the edges
float edge = min(e.x, e.y);
float inside = smoothstep(17.0, 18.0, edge);
float px = max(fwidth(p.x) + fwidth(p.y), 0.02);
"""
PAD_ARROW = PAD_COMMON + r"""
// Arrows of round LEDs. a runs 0..1 from one arrow to the next; the light travels with the car.
float a = (p.x + abs(p.y) * 0.62) / PeriodCm;
float f = frac(a);
float band = smoothstep(0.0, 0.02, f - 0.10) * (1.0 - smoothstep(0.0, 0.02, f - 0.46));
float2 c = frac(p / 7.0) - 0.5;
float dotd = length(c) * 7.0;
float led = 1.0 - smoothstep(2.1, 2.1 + max(px, 0.35), dotd);
led = lerp(led, 0.28, saturate(px / 3.0));                      // far off the LEDs melt into an even glow
float wave = frac(a * 0.34 - Time * 1.15);
float run = 0.30 + 0.90 * exp(-wave * 3.2);
"""
PAD_EMIS_HLSL = PAD_ARROW + "return Color * (band * inside * led * run * Strength * (1.0 + 2.5 * FlashAmount));"
PAD_BASE_HLSL = PAD_ARROW + r"""
float3 rubber = float3(0.030, 0.031, 0.034);
// raised studs of the anti-slip deck
float2 s = frac(p / 5.0 + float2(0.0, 0.5) * step(0.5, frac(p.x / 10.0))) - 0.5;
float stud = (1.0 - smoothstep(0.24, 0.34, length(s))) * saturate(1.0 - px / 2.0);
float3 c2 = rubber * (1.0 + 0.7 * stud);
float n = frac(sin(dot(floor(p / 23.0), float2(12.9898, 78.233))) * 4375.5);
c2 *= 0.8 + 0.4 * n;
c2 = lerp(c2, float3(0.055, 0.052, 0.048), 0.5 * smoothstep(0.35, 0.0, abs(abs(p.y) / h.y - 0.42)));      // tyre tracks
c2 = lerp(c2, float3(0.10, 0.10, 0.11), band * inside * led * 0.6);
// frame: galvanised steel with hazard paint across both ends
float hz = step(0.5, frac((p.x + p.y) / 36.0));
float3 frame = lerp(float3(0.30, 0.31, 0.32), hz > 0.5 ? float3(0.55, 0.37, 0.03) : float3(0.02, 0.02, 0.02), step(e.x, 17.0));
float2 b = float2(frac(p.x / 60.0) - 0.5, frac(p.y / 60.0) - 0.5) * 60.0;
float bolt = (1.0 - smoothstep(1.6, 2.2, length(float2(e.x < e.y ? e.x - 8.5 : b.x, e.x < e.y ? b.y : e.y - 8.5))));
frame *= 1.0 - 0.6 * bolt;
return lerp(frame * (0.75 + 0.35 * n), c2, inside);
"""
PAD_ROUGH_HLSL = PAD_COMMON + "return lerp(0.42, 0.78, inside);"


def build_pad(ctx, mat, w):
    AWM.configure_world(mat, shading="lit")
    common = [("P", AWM.local_position(w)), ("LengthCm", w.scalar("LengthCm", 900.0)), ("WidthCm", w.scalar("WidthCm", 520.0))]
    arrow = common + [("PeriodCm", w.scalar("PeriodCm", 190.0)), ("Time", w.time())]
    w.out(w.custom("PadBase", PAD_BASE_HLSL, arrow, 3, col=1), "MP_BASE_COLOR")
    w.out(w.custom("PadRough", PAD_ROUGH_HLSL, common, 1, col=1), "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.4), "MP_SPECULAR")
    w.out(w.custom("PadGlow", PAD_EMIS_HLSL, arrow + [("Color", w.vector("Color", (0.0, 0.8, 1.0))), ("Strength", w.scalar("EmissiveStrength", 8.0)),
                                                      ("FlashAmount", w.scalar("FlashAmount", 0.0))], 3, col=1), "MP_EMISSIVE_COLOR")


# Chequered start line. UV0 = metres across and along; the paint is old where the tyres run.
START_HLSL = r"""
float2 c = floor(UV / Square);
float k = fmod(abs(c.x + c.y), 2.0);
float wear = N.g;
float2 f = abs(frac(UV / Square) - 0.5);
float edge = smoothstep(0.5, 0.485, max(f.x, f.y));
return saturate(smoothstep(0.32, 0.62, 0.30 + 0.62 * wear + 0.15) * edge * 0.9);
"""
START_COLOR_HLSL = r"""
float2 c = floor(UV / Square);
float k = fmod(abs(c.x + c.y), 2.0);
return k > 0.5 ? White : float3(0.012, 0.012, 0.013);
"""


def build_track_paint(ctx, mat, w):
    S = AWM.S
    S.configure(mat, blend="translucent", shading="lit")
    S.set_prop(mat, "material_domain", S.enum_value(unreal.MaterialDomain, "MD_DEFERRED_DECAL"))
    uv, sq = w.uv(0), w.scalar("Square", 0.75)
    n = w.tex("WearTex", ("T_Barrier_BC",), w.custom("PaintWearUV", "return float2(UV.x / 16.0, 0.75 + frac(UV.y / 4.0) * 0.2);", [("UV", uv)], 2, col=5), (0.3, 0.6, 0.3, 1.0))
    w.out(w.custom("PaintColor", START_COLOR_HLSL, [("UV", uv), ("Square", sq), ("White", w.vector("White", (0.62, 0.62, 0.60)))], 3, col=1), "MP_BASE_COLOR")
    w.out(w.scalar("Roughness", 0.55), "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.4), "MP_SPECULAR")
    w.out(w.custom("PaintOpacity", START_HLSL, [("UV", uv), ("Square", sq), ("N", n)], 1, col=1), "MP_OPACITY")


def build_board(ctx, mat, w):
    """Corner chevron boards: painted sheet; Reflect = light of the cars' lamps thrown straight back by the film (night)."""
    AWM.configure_world(mat, shading="lit")
    c = w.tex("BoardC", ("T_CornerBoard_C",), w.uv(0), (0.5, 0.3, 0.02, 1.0))
    n = w.tex("BoardN", ("T_CornerBoard_N",), w.uv(0), (0.0, 0.0, 1.0, 1.0))
    w.out(w.custom("BoardColor", "return C.rgb;", [("C", c)], 3, col=1), "MP_BASE_COLOR")
    w.out(w.scalar("Roughness", 0.42), "MP_ROUGHNESS")
    w.out(w.custom("BoardNormal", "return normalize(float3(N.xy, max(N.z, 0.1)));", [("N", n)], 3, col=1), "MP_NORMAL")
    w.out(w.custom("BoardReflect", "return C.rgb * (C.a * Reflect);", [("C", c), ("Reflect", w.scalar("Reflect", 0.0))], 3, col=1), "MP_EMISSIVE_COLOR")


# ------------------------------------------------------------------------------------------------ import

def source(*p):
    return os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()), "SourceArt", *p)


def stale(path, *srcs):
    if not EAL.does_asset_exist(path):
        return True
    disk = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir()), path[len("/Game/"):] + ".uasset")
    return not os.path.isfile(disk) or any(os.path.getmtime(disk) < os.path.getmtime(s) for s in srcs if os.path.isfile(s))


def import_asset(src, folder, name, options=None):
    task = unreal.AssetImportTask()
    for k, v in (("filename", src), ("destination_path", folder), ("destination_name", name), ("automated", True), ("replace_existing", True), ("save", True)):
        task.set_editor_property(k, v)
    if options is not None:
        task.set_editor_property("options", options)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    a = EAL.load_asset("{}/{}".format(folder, name))
    if a is None:
        error("import of {} failed".format(src))
    return a


def texture(ctx, folder, sub, name, comp, srgb, **props):
    src, path = source(sub, "textures", name + ".png"), "{}/{}".format(folder, name)
    tex = EAL.load_asset(path) if EAL.does_asset_exist(path) else None
    if os.path.isfile(src) and stale(path, src):
        tex = import_asset(src, folder, name)
        if tex is not None:
            S = AWM.S
            S.set_prop(tex, "compression_settings", S.enum_value(unreal.TextureCompressionSettings, comp))
            S.set_prop(tex, "srgb", srgb)
            S.set_prop(tex, "flip_green_channel", False)
            cover = props.pop("coverage", None)
            if cover:
                S.set_prop(tex, "do_scale_mips_for_alpha_coverage", True, required=False)
                S.set_prop(tex, "alpha_coverage_thresholds", unreal.Vector4(0.0, 0.0, 0.0, cover), required=False)
            for k, v in props.items():
                S.set_prop(tex, k, v, required=False)
            EAL.save_loaded_asset(tex, only_if_is_dirty=False)
            log("texture " + name)
    if tex is None:
        error("texture {} is missing".format(name))
        return None
    ctx.imported.cache[name] = tex
    return tex


def mesh(folder, sub, name, lods=(), screens=(), material=None, slot_of=None, collision=False, reduce=()):
    """name.fbx or name_LOD0.fbx plus the other LODs. material: put on every slot that slot_of() does not name otherwise."""
    root = source(sub, "meshes")
    first = os.path.join(root, name + ("_LOD0" if lods else "") + ".fbx")
    rest = [os.path.join(root, "{}_LOD{}.fbx".format(name, i)) for i in lods]
    path = "{}/{}".format(folder, name)
    m = EAL.load_asset(path) if EAL.does_asset_exist(path) else None
    if stale(path, first, *rest):
        ui = unreal.FbxImportUI()
        S = AWM.S
        for k, v in (("import_mesh", True), ("import_as_skeletal", False), ("import_materials", False), ("import_textures", False), ("import_animations", False),
                     ("automated_import_should_detect_type", False)):
            S.set_prop(ui, k, v)
        S.set_prop(ui, "mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
        sm = ui.get_editor_property("static_mesh_import_data")
        for k, v in (("combine_meshes", True), ("auto_generate_collision", collision), ("generate_lightmap_u_vs", False), ("remove_degenerates", True),
                     ("convert_scene_unit", False), ("import_uniform_scale", 1.0), ("build_nanite", False)):
            S.set_prop(sm, k, v, required=False)
        S.set_prop(sm, "normal_import_method", unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS)
        if m is not None:                       # a second import on to a mesh with LODs keeps the old ones
            EAL.delete_asset(path)
        m = import_asset(first, folder, name, ui)
        if m is None:
            return None
        for i, f in zip(lods, rest):
            if not IMP.import_lod(m, i, f):
                error("{}: LOD{} was not imported".format(name, i))
        if screens:
            done = False
            for lib in IMP.lod_libraries():
                if not done and hasattr(lib, "set_lod_screen_sizes"):
                    try:
                        done = bool(lib.set_lod_screen_sizes(m, list(screens)))
                    except Exception as exc:  # noqa: BLE001
                        log("{}: screen sizes via {}: {}".format(name, type(lib).__name__, exc))
            if not done:
                error("{}: screen sizes not set".format(name))
        if reduce:                              # (share of the triangles, screen size) per level
            done = False
            for lib in IMP.lod_libraries():
                if done or not hasattr(lib, "set_lods"):
                    continue
                opts = unreal.StaticMeshReductionOptions() if hasattr(unreal, "StaticMeshReductionOptions") else unreal.EditorScriptingMeshReductionOptions()
                opts.set_editor_property("auto_compute_lod_screen_size", False)
                cls = unreal.StaticMeshReductionSettings if hasattr(unreal, "StaticMeshReductionSettings") else unreal.EditorScriptingMeshReductionSettings
                opts.set_editor_property("reduction_settings", [cls(percent_triangles=q, screen_size=s) for q, s in reduce])
                try:
                    done = lib.set_lods(m, opts) == len(reduce)
                except Exception as exc:  # noqa: BLE001
                    log("{}: set_lods via {}: {}".format(name, type(lib).__name__, exc))
            if not done:
                error("{}: no reduced LODs".format(name))
        log("mesh {}: {} LODs, slots {}".format(name, m.get_num_lods(), [str(q.material_slot_name) for q in m.static_materials]))
    for i, q in enumerate(m.static_materials):
        mm = (slot_of or {}).get(str(q.material_slot_name), material)
        if mm is not None:
            m.set_material(i, mm)
    EAL.save_loaded_asset(m, only_if_is_dirty=False)
    return m


def instance(folder, name, parent, tex=None, scalars=None, vectors=None):
    path = "{}/{}".format(folder, name)
    mi = EAL.load_asset(path) if EAL.does_asset_exist(path) else unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        name, folder, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    MEL.set_material_instance_parent(mi, EAL.load_asset("{}/{}".format(AWM.WORLD_DIR, parent)))
    MEL.clear_all_material_instance_parameters(mi)
    for k, t in (tex or {}).items():
        MEL.set_material_instance_texture_parameter_value(mi, k, t)
    for k, v in (scalars or {}).items():
        MEL.set_material_instance_scalar_parameter_value(mi, k, v)
    for k, v in (vectors or {}).items():
        MEL.set_material_instance_vector_parameter_value(mi, k, unreal.LinearColor(v[0], v[1], v[2], 1.0))
    MEL.update_material_instance(mi)
    EAL.save_asset(path, only_if_is_dirty=False)
    return mi


def master(ctx, name, builder):
    if not AWM.build_master(ctx, name, builder):
        error("{} did not build cleanly".format(name))


# ------------------------------------------------------------------------------------------------ steps

def do_traffic(ctx):
    sheets = {}
    for v in TRAFFIC:
        sheets[v] = {"SheetC": texture(ctx, TRAFFIC_DIR, "TrafficCars", "T_Traffic_{}_C".format(v), "TC_DEFAULT", True),
                     "SheetN": texture(ctx, TRAFFIC_DIR, "TrafficCars", "T_Traffic_{}_N".format(v), "TC_NORMALMAP", False),
                     "SheetM": texture(ctx, TRAFFIC_DIR, "TrafficCars", "T_Traffic_{}_M".format(v), "TC_DEFAULT", False)}
    master(ctx, "M_Apex_Traffic", build_traffic)
    kit = {"M_Tire": "MI_W_environment_props__Tire", "M_Rim": "MI_W_environment_props__Rim", "M_Trim": "MI_W_environment_props__Trim", "M_Chrome": "MI_W_environment_props__Chrome"}
    kit = {k: EAL.load_asset("{}/{}".format(AWM.WORLD_DIR, m)) for k, m in kit.items() if EAL.does_asset_exist("{}/{}".format(AWM.WORLD_DIR, m))}
    where = json.load(open(source("TrafficCars", "plates.json")))
    px = {"Van": 3.4, "BoxTruck": 2.6, "Bus": 2.2}
    for v in TRAFFIC:
        mi = instance(TRAFFIC_DIR, "MI_Traffic_" + v, "M_Apex_Traffic", sheets[v], {"PxPerCm": px.get(v, 4.0), "SlideCm": 11.0 if v not in px else 16.0},
                      {"PlateA": where[v][0], "PlateB": where[v][1]})
        mesh(TRAFFIC_DIR, "TrafficCars", "SM_Traffic_" + v, (1, 2), (1.0, 0.24, 0.055), mi, collision=True)
        mesh(TRAFFIC_DIR, "TrafficCars", "SM_Traffic_{}_Wrecked".format(v), material=mi, collision=True)
        mesh(TRAFFIC_DIR, "TrafficCars", "SM_Traffic_{}_Wheel".format(v), slot_of=kit, reduce=((1.0, 1.0), (0.4, 0.10), (0.12, 0.035)))
    # the turning wheels of the same names
    import apex_wheel_materials as wm
    src = wm.source_dir()
    wheels = json.load(open(os.path.join(src, "wheel_spin.json")))["wheels"]
    blur = EAL.load_asset(wm.DIR + "/M_Apex_WheelBlur")
    import math
    for v in TRAFFIC:
        n = "Traffic_{}_Wheel".format(v)
        cov = wm.import_texture(os.path.join(src, "T_{}_Cov.png".format(n)), "T_{}_Cov".format(n), "TC_BC7", False)
        nrm = wm.import_texture(os.path.join(src, "T_{}_Nrm.png".format(n)), "T_{}_Nrm".format(n), "TC_HDR", False)
        base = wm.import_mesh(os.path.join(src, "SM_{}_Base.fbx".format(n)), "SM_{}_Base".format(n), [(1.0, 1.0), (0.45, 0.12), (0.2, 0.05), (0.08, 0.02)])
        rim = wm.import_mesh(os.path.join(src, "SM_{}_Rim.fbx".format(n)), "SM_{}_Rim".format(n), [(1.0, 1.0), (0.4, 0.08), (0.15, 0.03)])
        if not (cov and nrm and base and rim):
            error("wheel art of {} is incomplete".format(v))
            continue
        mi = wm.instance("MI_WheelBlur_" + n, blur, {"CovTexture": cov, "NrmTexture": nrm},
                         {"GhostBand": float(max(0, min(6, round(math.log(0.4 * 360.0 / wheels[n]["spokes"] / 1.5, 2))))), "Spokes": float(wheels[n]["spokes"])})
        rim.set_material(0, mi)
        EAL.save_loaded_asset(rim, only_if_is_dirty=False)
    ERRORS.extend(wm.ERRORS)


def do_crowd(ctx):
    t = {"CrowdBC": texture(ctx, CROWD_DIR, "Crowd", "T_Crowd_BC", "TC_DEFAULT", True, coverage=0.42),
         "CrowdN": texture(ctx, CROWD_DIR, "Crowd", "T_Crowd_N", "TC_MASKS", False)}
    master(ctx, "M_Apex_Spectators", build_spectators)
    mi = instance(CROWD_DIR, "MI_Spectators", "M_Apex_Spectators", t)
    instance(CROWD_DIR, "MI_Spectators_Day", "M_Apex_Spectators", t, {"Phones": 0.0, "Flash": 0.0}, {"Color": (1.8, 1.75, 1.7), "Fill": (0.35, 0.36, 0.40)})
    for n in ("SM_Crowd_Card", "SM_Crowd_Plaza"):
        mesh(CROWD_DIR, "Crowd", n, material=mi)
    for n in ("SM_Crowd_Stand_A", "SM_Crowd_Stand_B"):
        mesh(CROWD_DIR, "Crowd", n, (1,), (1.0, 0.30), mi)


def do_barrier(ctx):
    t = {"BarrierBC": texture(ctx, TRACK_DIR, "Barrier", "T_Barrier_BC", "TC_DEFAULT", True),
         "BarrierN": texture(ctx, TRACK_DIR, "Barrier", "T_Barrier_N", "TC_NORMALMAP", False),
         "BarrierORM": texture(ctx, TRACK_DIR, "Barrier", "T_Barrier_ORM", "TC_MASKS", False),
         "BarrierWear": texture(ctx, TRACK_DIR, "Barrier", "T_Barrier_Wear", "TC_MASKS", False),
         "BarrierPaint": texture(ctx, TRACK_DIR, "Barrier", "T_Barrier_Paint", "TC_GRAYSCALE", False)}
    master(ctx, "M_Apex_Barrier", build_barrier)
    instance(TRACK_DIR, "MI_Barrier_Night", "M_Apex_Barrier", t,
             {"CapAmount": 0.75, "DustAmount": 0.15, "WashStrength": 5.0}, {"Color": (0.92, 0.95, 1.0), "CapColor": (0.42, 0.42, 0.40), "PaintB": (0.52, 0.34, 0.03), "WashColor": (1.0, 0.70, 0.40),
              "Bounce": (0.050, 0.044, 0.052)})             # what the lit street throws back at a wall no lamp points at
    instance(TRACK_DIR, "MI_Barrier_Day", "M_Apex_Barrier", t,
             {"CapAmount": 0.85, "DustAmount": 0.85, "WashStrength": 0.0},
             {"Color": (1.18, 1.02, 0.84), "CapColor": (0.40, 0.115, 0.035), "PaintA": (0.50, 0.46, 0.40), "PaintB": (0.36, 0.085, 0.03), "Dust": (0.42, 0.24, 0.125)})


def do_board(ctx):
    t = {"BoardC": texture(ctx, TRACK_DIR, "Barrier", "T_CornerBoard_C", "TC_DEFAULT", True),
         "BoardN": texture(ctx, TRACK_DIR, "Barrier", "T_CornerBoard_N", "TC_NORMALMAP", False)}
    master(ctx, "M_Apex_CornerBoard", build_board)
    instance(TRACK_DIR, "MI_CornerBoard_Night", "M_Apex_CornerBoard", t, {"Reflect": 0.55})
    instance(TRACK_DIR, "MI_CornerBoard_Day", "M_Apex_CornerBoard", t, {"Reflect": 0.0})


def main(only=("contact", "traffic", "crowd", "barrier", "board", "pads")):
    global AWM, IMP
    del ERRORS[:]
    prev = None
    try:
        import apex_setup as setup
        import apex_import_assets as imp
        import apex_world_materials as awm
        if getattr(awm, "S", None) is None:
            awm.S = setup
        AWM, IMP = awm, imp
        ctx = awm.Ctx()
        ctx.mpc = EAL.load_asset("{}/{}".format(awm.WORLD_DIR, awm.MPC_NAME))
        prev = imp.force_legacy_fbx()
        for step, fn in (("contact", lambda c: (master(c, MASTER, build), master(c, "M_Apex_CarContact", build_car_contact))), ("traffic", do_traffic), ("crowd", do_crowd), ("barrier", do_barrier), ("board", do_board),
                         ("pads", lambda c: (master(c, "M_Apex_BoostPad", build_pad), master(c, "M_Apex_TrackPaint", build_track_paint)))):
            if step not in only:
                continue
            try:
                fn(ctx)
                log("step {} done".format(step))
            except Exception as exc:  # noqa: BLE001
                error("{}: {}\n{}".format(step, exc, traceback.format_exc()))
    except Exception as exc:  # noqa: BLE001
        error("{}\n{}".format(exc, traceback.format_exc()))
    finally:
        if prev is not None:
            IMP.restore_fbx(prev)
    log("{}".format("OK" if not ERRORS else "FAILED ({})".format(len(ERRORS))))
    return len(ERRORS)


if __name__ == "__main__":
    main()
