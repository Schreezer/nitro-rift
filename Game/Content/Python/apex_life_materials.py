"""NITRO RIFT world-life materials (ApexWorldLife): M_Apex_LifeContact, the contact shadow under side-traffic cars.

One instanced quad per car just above the road, drawn as a mesh decal into the DBuffer: a soft dark box under the body, darker
where the tyres stand, rough so the wet road's mirror ends at the car. No texture, no parameter per car: the C++ side
(AApexWorldLife::UpdateLane) scales the quad to the car plus 60 cm on every side.
Run on its own: -run=pythonscript -script=<this file>, or import it and call main().
"""
import os
import sys
import traceback

import unreal

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

MASTER = "M_Apex_LifeContact"
ERRORS = []
AWM = None

# D: 0 in the middle of the quad, 1 at its edge. A 4.8 x 2.0 m car in a 6.0 x 3.2 m quad covers 0.80 x 0.63 of it.
CONTACT_HLSL = """
float2 D = abs(UV - 0.5) * 2.0;
float2 Body = 1.0 - smoothstep(float2(0.62, 0.42), float2(1.0, 1.0), D);
float Core = Body.x * Body.y;
float2 T = (D - float2(0.47, 0.50)) / float2(0.13, 0.13);
float Tyre = exp(-dot(T, T));
return saturate(0.86 * sqrt(Core) + 0.5 * Tyre * Core);
"""


def error(msg):
    ERRORS.append(msg)
    unreal.log_error("APEX_LIFE: " + msg)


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


def main():
    global AWM
    del ERRORS[:]
    try:
        import apex_setup as setup
        import apex_world_materials as awm
        if getattr(awm, "S", None) is None:
            awm.S = setup
        AWM = awm
        ctx = awm.Ctx()
        if not awm.build_master(ctx, MASTER, build):
            error("{} did not build cleanly".format(MASTER))
    except Exception as exc:  # noqa: BLE001
        error("{}\n{}".format(exc, traceback.format_exc()))
    unreal.log("APEX_LIFE: {}".format("OK" if not ERRORS else "FAILED ({})".format(len(ERRORS))))
    return len(ERRORS)


if __name__ == "__main__":
    main()
