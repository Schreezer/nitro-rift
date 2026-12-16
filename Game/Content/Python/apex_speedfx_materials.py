"""NITRO RIFT speed-FX particle material (UApexVehicleFXComponent light trails and speed streaks).

Called by apex_setup.main() after apex_vfx_materials (main() returns the number of errors). Safe to re-run.
Standalone: -run=pythonscript -script=<this file> -AllowCommandletRendering (borrows apex_setup's graph helpers through
apex_world_materials, like apex_vfx_materials.py). It builds one master and nothing else, so a standalone run never
touches the world, car or VFX-mesh materials.

Creates /Game/NeonApex/Materials/M_Apex_SpeedFXAdd:
  unlit, additive, translucent, used with instanced static meshes (UApexParticlePool draws through an ISM).
      soft     = pow(|dot(N, V)|, EdgePower)        a sphere stretched along X reads as a soft glowing tube
      Emissive = Color * EmissiveStrength * CD0..2 * CD3 * soft
  Per-instance custom data 0..2 tint and 3 fade (the pool writes R, G, B, opacity * fade when it is told the
  material reads custom data); on plain meshes every read is 1, so it is just Color * EmissiveStrength * soft.
  Additive: no depth write and no velocity, so motion blur never smears it and it costs one cheap translucent pass.
The C++ falls back to the opaque M_Apex_Emissive glow when this asset is missing.
"""

import traceback

import unreal

PREFIX = "[apex_speedfx]"
MASTER = "M_Apex_SpeedFXAdd"
FOLDER = "/Game/NeonApex/Materials"

AWM = None
ERRORS = []

SPEEDFX_HLSL = r"""
float soft = pow(saturate(abs(dot(normalize(N), normalize(V)))), max(EdgePower, 0.01));
return Color * Strength * float3(I0, I1, I2) * saturate(I3) * soft;
"""


def log(msg):
    unreal.log("{} {}".format(PREFIX, msg))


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


def build_speedfx_master(ctx, mat, w):
    S = AWM.S
    AWM.configure_world(mat, blend="additive", shading="unlit", two_sided=False, nanite=False)
    S.set_prop(mat, "disable_depth_test", False, required=False)
    cam = w.g.expr(unreal.MaterialExpressionCameraVectorWS, *w.pos(7))
    emis = w.custom("SpeedFXGlow", SPEEDFX_HLSL,
                    [("Color", w.vector("Color", (1.0, 1.0, 1.0))),
                     ("Strength", w.scalar("EmissiveStrength", 12.0)),
                     ("EdgePower", w.scalar("EdgePower", 1.6)),
                     ("N", w.vnormal()), ("V", cam),
                     ("I0", w.cd(0, 1.0)), ("I1", w.cd(1, 1.0)), ("I2", w.cd(2, 1.0)), ("I3", w.cd(3, 1.0))], 3, col=1)
    w.out(emis, "MP_EMISSIVE_COLOR")


def main():
    del ERRORS[:]
    try:
        awm = _bind_helpers()
    except Exception as exc:  # noqa: BLE001
        error("helpers: {}\n{}".format(exc, traceback.format_exc()))
        return len(ERRORS)
    ctx = awm.Ctx()
    if not awm.build_master(ctx, MASTER, build_speedfx_master, folder=FOLDER):
        error("{} did not build cleanly".format(MASTER))
    return len(ERRORS)


if __name__ == "__main__":
    rc = main()
    if rc:
        unreal.log_error("APEX_SPEEDFX: FAILED ({} errors)".format(rc))
    else:
        unreal.log("APEX_SPEEDFX: OK")
