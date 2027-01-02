"""Materials of the cinematic pass: the sun shafts and daylight trees of the canyon groves, and what they share with older masters.

  M_Apex_SunShaft                                soft additive column of lit dust (AApexGroveLight, Medium and iOS)
  MI_W_environment_canyon_grove__Street_Leaves   the street trees' leaves in low sun: cottonwood green-gold, light through them
  MI_W_environment_canyon_grove__Street_Bark     dry grey bark

Runs last of the world scripts in apex_setup.py. On its own it also rebuilds, in place, the masters whose graphs this pass changed
(water mirror, close-up surface detail) and nothing else; their instances keep their values:

    UnrealEditor-Cmd Game/NeonApex.uproject -run=pythonscript -script=<this file> -AllowCommandletRendering -unattended -nosplash

The last log line is "APEX_CINEMATIC: OK" or "APEX_CINEMATIC: FAILED (<n> errors)".
"""
import os
import traceback

import unreal

PREFIX = "[apex_cinematic]"
EAL = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
GROVE = "environment_canyon_grove"
CAR_MASTERS = ("M_Apex_Chrome", "M_Apex_CarTrim", "M_Apex_Tire", "M_Apex_Rim", "M_Apex_Caliper", "M_Apex_BrakeDisc", "M_Apex_CarInterior")
ERRORS = []
AWM = None
# APEX_CINEMATIC_ONLY=<master,...> in the environment: a standalone run rebuilds only these.
ONLY = [n for n in os.environ.get("APEX_CINEMATIC_ONLY", "").split(",") if n]


def wanted(name):
    return not ONLY or name in ONLY


def log(msg):
    unreal.log("{} {}".format(PREFIX, msg))


def error(msg):
    ERRORS.append(msg)
    unreal.log_error("{} ERROR: {}".format(PREFIX, msg))


# The engine cylinder: 100 cm across and high about its middle, stretched along the light. P = position in it, N and V in the world.
SHAFT_HLSL = r"""
float along = P.z * 0.01 + 0.5;                                  // 1 at the leaves, 0 at the ground
float facing = abs(dot(normalize(N), normalize(V)));
float soft = facing * facing * (3.0 - 2.0 * facing);              // thick in the middle, nothing at the outline
float side = 1.0 - smoothstep(0.35, 0.75, abs(dot(normalize(N), normalize(Sun))));   // the end caps are not part of the beam
float ends = smoothstep(1.0, 0.86, along) * smoothstep(0.0, 0.55, along);
// Slow drifts of dust along the beam, different in each one.
float dust = 0.78 + 0.22 * sin(along * 23.0 + Rnd * 40.0 + Time * 0.35) * sin(along * 9.0 - Time * 0.22 + Rnd * 17.0);
float dist = length(WP - Cam);
float seen = saturate((dist - 350.0) / 1400.0) * saturate((25000.0 - dist) / 9000.0);
// Forward scattering: a beam is brightest looking towards the sun.
float toward = saturate(dot(-normalize(V), -normalize(Sun)));
float phase = 0.25 + 1.35 * pow(toward, 4.0);
return Color * (Strength * soft * side * ends * dust * seen * phase * lerp(0.45, 1.0, Rnd));
"""


def build_sun_shaft(ctx, mat, w):
    AWM.configure_world(mat, blend="additive", shading="unlit", two_sided=False)
    AWM.S.set_prop(mat, "used_with_instanced_static_meshes", True)
    local = w.g.expr(unreal.MaterialExpressionLocalPosition, *w.pos(7))
    cam_v = w.g.expr(unreal.MaterialExpressionCameraVectorWS, *w.pos(7))
    glow = w.custom("SunShaft", SHAFT_HLSL,
                    [("P", local), ("N", w.vnormal()), ("V", cam_v), ("WP", w.wp()), ("Cam", w.cam()), ("Time", w.time()),
                     ("Rnd", w.cd(0, 0.5)), ("Color", w.vector("Color", (1.0, 0.70, 0.40))), ("Strength", w.scalar("Strength", 2.2)),
                     ("Sun", w.vector("SunDirection", (0.864, 0.459, -0.208)))], 3, col=1)
    # Soft where it meets the ground and the trunks.
    fade = w.g.expr(unreal.MaterialExpressionDepthFade, *w.pos(2), fade_distance_default=180.0)
    w.out(w.custom("SoftShaft", "return Glow * Fade;", [("Glow", glow), ("Fade", fade)], 3, col=1), "MP_EMISSIVE_COLOR")


def register(ctx, name):
    import apex_canyon_materials as canyon
    canyon.AWM = AWM
    if not canyon.register_existing_master(ctx, name):
        error("{} is missing: run the whole apex_setup.py first".format(name))
        return False
    return True


def grove_specs():
    n = AWM.slot_mi_name
    return [
        AWM.mi(n("M_Street_Leaves", GROVE), "M_Apex_TreeLeaf", {"Inside": 0.34, "NormalStrength": 0.9, "Roughness": 0.55, "Specular": 0.22},
               {"Color": (0.60, 0.57, 0.27), "Translucency": (0.98, 0.80, 0.26)}),
        AWM.mi(n("M_Street_Bark", GROVE), "M_Apex_KitSurface", {"Roughness": 0.95, "Specular": 0.3, "WetAmount": 0.0, "NormalStrength": 1.2,
                                                               "ORMAmount": 0.0, "MetallicScale": 0.0, "DetailAmount": 0.0},
               {"Color": (1.25, 1.15, 1.02)}, {"KitBC": "T_Tree_Bark_BC", "KitN": "T_Tree_Bark_N"}),
    ]


def rebuild_masters(ctx):
    """Standalone runs only: the older masters this pass changed."""
    import apex_car_materials as car
    import apex_city_kit_materials as kit
    import apex_life_materials as life
    kit.AWM = life.AWM = AWM
    for name in ("T_Barrier_BC", "T_Barrier_N", "T_Barrier_ORM", "T_Barrier_Wear", "T_Barrier_Paint"):
        ctx.imported.cache[name] = EAL.load_asset("{}/{}".format(life.TRACK_DIR, name))
    for name, builder in (("M_Apex_Water", AWM.build_water), ("M_Apex_Surface", AWM.build_surface), ("M_Apex_KitSurface", kit.build_kit_surface),
                          ("M_Apex_Barrier", life.build_barrier)):
        if wanted(name) and not AWM.build_master(ctx, name, builder):
            error("{} did not build cleanly".format(name))
    if not any(wanted(n) for n in CAR_MASTERS):
        return
    cars, _doc = car.load_cars()
    for c in cars:
        car.scan_car_meshes(c)
    refs = car.master_texture_refs(cars, car.plan_slots(cars))
    car.resolve_engine_fallbacks(refs)
    builders = dict(car.MASTERS)
    for name in CAR_MASTERS:
        if wanted(name) and not car.build_material(name, builders[name], refs[name]):
            error("{} did not build cleanly".format(name))
    ERRORS.extend(car.ERRORS)


def main(standalone=False):
    global AWM
    del ERRORS[:]
    try:
        import apex_world_materials as awm
        if getattr(awm, "S", None) is None:
            import apex_setup
            awm.S = apex_setup
        AWM = awm
        ctx = awm.Ctx()
        ctx.mpc = EAL.load_asset("{}/{}".format(awm.WORLD_DIR, awm.MPC_NAME))
        for name in ("T_Tree_Bark_BC", "T_Tree_Bark_N", "T_Tree_Leaves_BC", "T_Tree_Leaves_N"):
            path = "/Game/NeonApex/Trees/{}".format(name)
            if EAL.does_asset_exist(path):
                ctx.imported.cache[name] = EAL.load_asset(path)
        if standalone:
            rebuild_masters(ctx)
        if not awm.build_master(ctx, "M_Apex_SunShaft", build_sun_shaft):
            error("M_Apex_SunShaft did not build cleanly")
        if register(ctx, "M_Apex_TreeLeaf") and register(ctx, "M_Apex_KitSurface"):
            for spec in grove_specs():
                if not awm.build_mi(ctx, spec):
                    error("{} failed".format(spec["name"]))
    except Exception as exc:  # noqa: BLE001
        error("{}\n{}".format(exc, traceback.format_exc()))
    (unreal.log if not ERRORS else unreal.log_error)("APEX_CINEMATIC: {}".format("OK" if not ERRORS else "FAILED ({} errors)".format(len(ERRORS))))
    return len(ERRORS)


if __name__ == "__main__":
    if main(standalone=True):
        raise RuntimeError("apex_cinematic_materials failed")
