"""NEON APEX content bootstrap (Unreal Editor Python). Safe to run any number of times.

Creates:
  /Game/NeonApex/Materials/M_Apex_Paint     clear-coat car paint      (Color, Metallic, Roughness, ClearCoat, ...)
  /Game/NeonApex/Materials/M_Apex_Emissive  unlit glow                (Color, EmissiveStrength; ISM custom data 0-3)
  /Game/NeonApex/Materials/M_Apex_Road      wet asphalt + lane paint  (Color, GlowColor, EmissiveStrength, ...)
  /Game/NeonApex/Materials/M_Apex_Glass     dark translucent glass    (Color, Opacity, Roughness, ...)
  /Game/NeonApex/Materials/M_Apex_Smoke     translucent unlit puffs   (Color, Opacity; ISM custom data 0-2 RGB, 3 alpha)
  /Game/NeonApex/Materials/M_Apex_Ground    dark ground + neon grid   (Color, GlowColor, EmissiveStrength, GridSize)
  /Game/NeonApex/Materials/M_Apex_SpeedPP   post process radial blur, speed lines, nitro split (SpeedAmount, NitroAmount)
  /Game/Maps/MainMenu   GameMode override = /Script/NeonApex.ApexMenuGameMode, one PlayerStart
  /Game/Maps/Race       GameMode override = /Script/NeonApex.ApexRaceGameMode, one PlayerStart

Each run rebuilds the material graphs from scratch (existing assets are kept and their graphs replaced),
so editing this file and re-running it is how the materials are changed.

How to run
----------
Headless (what scripts/setup_content.sh does):
  UnrealEditor-Cmd Game/NeonApex.uproject -run=pythonscript -script=<abs path to this file> \
      -unattended -nosplash -nopause -AllowCommandletRendering -stdout -FullStdOutLogOutput

  Commandlets do not start an RHI unless -AllowCommandletRendering is passed. Without it (or with -nullrhi)
  the assets and maps are still created and saved correctly, but shader compilation is deferred to the first
  editor launch or cook, so material graph errors only show up then. With it, recompile_material() compiles
  for the local Metal shader platform and errors appear in this run's log.

Interactive: in the editor, Tools > Execute Python Script... and pick this file. You are asked to save the
open level before the maps are created.

Exit status: the last log line is "APEX_SETUP: OK" or "APEX_SETUP: FAILED (<n> errors)". On failure the
script raises so the commandlet exits non-zero.
"""

import traceback

import unreal

PREFIX = "[apex_setup]"
MAT_DIR = "/Game/NeonApex/Materials"
MAP_DIR = "/Game/Maps"
PARAM_GROUP = "Apex"

MENU_GAME_MODE = "/Script/NeonApex.ApexMenuGameMode"
RACE_GAME_MODE = "/Script/NeonApex.ApexRaceGameMode"

ERRORS = []
WARNINGS = []

MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary
MP = unreal.MaterialProperty


# ----------------------------------------------------------------------------------------- logging

def log(msg):
    unreal.log("{} {}".format(PREFIX, msg))


def warn(msg):
    WARNINGS.append(msg)
    unreal.log_warning("{} WARNING: {}".format(PREFIX, msg))


def error(msg):
    ERRORS.append(msg)
    unreal.log_error("{} ERROR: {}".format(PREFIX, msg))


def enum_value(enum_cls, *names):
    """First enum member that exists. Enum names occasionally get renamed between engine versions."""
    for name in names:
        if hasattr(enum_cls, name):
            return getattr(enum_cls, name)
    raise AttributeError("{} has none of {}".format(enum_cls.__name__, names))


def set_prop(obj, name, value, required=True):
    try:
        obj.set_editor_property(name, value)
        return True
    except Exception as exc:  # noqa: BLE001 - editor property errors come in several types
        msg = "{}.{} = {!r} failed: {}".format(obj.get_name(), name, value, exc)
        if required:
            error(msg)
        else:
            warn(msg)
        return False


def is_commandlet():
    try:
        return "-run=pythonscript" in unreal.SystemLibrary.get_command_line().lower()
    except Exception:  # noqa: BLE001
        return False


# ----------------------------------------------------------------------------------------- graph helpers

class Graph(object):
    """Small wrapper around MaterialEditingLibrary that fails loudly on bad connections."""

    def __init__(self, material):
        self.mat = material

    def expr(self, cls, x, y, **props):
        node = MEL.create_material_expression(self.mat, cls, x, y)
        if node is None:
            raise RuntimeError("could not create {}".format(cls.__name__))
        for key, value in props.items():
            node.set_editor_property(key, value)
        return node

    def scalar(self, name, value, x, y):
        return self.expr(unreal.MaterialExpressionScalarParameter, x, y,
                         parameter_name=name, default_value=float(value), group=PARAM_GROUP)

    def vector(self, name, rgb, x, y):
        a = rgb[3] if len(rgb) > 3 else 1.0
        return self.expr(unreal.MaterialExpressionVectorParameter, x, y,
                         parameter_name=name, default_value=unreal.LinearColor(rgb[0], rgb[1], rgb[2], a),
                         group=PARAM_GROUP)

    def const(self, value, x, y):
        return self.expr(unreal.MaterialExpressionConstant, x, y, r=float(value))

    def texcoord(self, index, x, y):
        return self.expr(unreal.MaterialExpressionTextureCoordinate, x, y, coordinate_index=index)

    def instance_data(self, index, default, x, y):
        # Returns `default` on anything that is not an instanced mesh with custom data.
        return self.expr(unreal.MaterialExpressionPerInstanceCustomData, x, y,
                         data_index=index, const_default_value=float(default))

    def link(self, src, src_out, dst, dst_in):
        if not MEL.connect_material_expressions(src, src_out, dst, dst_in):
            raise RuntimeError("connect {}[{}] -> {}[{}] failed".format(
                src.get_name(), src_out, dst.get_name(), dst_in))

    def out(self, src, prop, src_out=""):
        if not MEL.connect_material_property(src, src_out, prop):
            raise RuntimeError("connect {}[{}] -> material {} failed".format(src.get_name(), src_out, prop))

    def mul(self, a, b, x, y):
        node = self.expr(unreal.MaterialExpressionMultiply, x, y)
        self._bin_inputs(node, a, b)
        return node

    def lerp(self, a, b, alpha, x, y):
        node = self.expr(unreal.MaterialExpressionLinearInterpolate, x, y)
        for pin, value, const_name in (("A", a, "const_a"), ("B", b, "const_b"), ("Alpha", alpha, "const_alpha")):
            if isinstance(value, (int, float)):
                node.set_editor_property(const_name, float(value))
            else:
                self.link(value, "", node, pin)
        return node

    def _bin_inputs(self, node, a, b):
        if isinstance(a, (int, float)):
            node.set_editor_property("const_a", float(a))
        else:
            self.link(a, "", node, "A")
        if isinstance(b, (int, float)):
            node.set_editor_property("const_b", float(b))
        else:
            self.link(b, "", node, "B")

    def custom(self, desc, code, inputs, out_type, x, y):
        """HLSL Custom node. inputs: list of (pin_name, source_expr[, source_output_name])."""
        node = self.expr(unreal.MaterialExpressionCustom, x, y)
        node.set_editor_property("description", desc)
        node.set_editor_property("code", code)
        node.set_editor_property("output_type", out_type)
        pins = []
        for entry in inputs:
            ci = unreal.CustomInput()
            ci.set_editor_property("input_name", entry[0])
            pins.append(ci)
        node.set_editor_property("inputs", pins)  # UE-API-CHECK: CustomInput.input_name / Custom.inputs in 5.8
        for entry in inputs:
            pin, src = entry[0], entry[1]
            src_out = entry[2] if len(entry) > 2 else ""
            self.link(src, src_out, node, pin)
        return node


def out_type(n):
    return enum_value(unreal.CustomMaterialOutputType,
                      "CMOT_FLOAT{}".format(n), "CMOT_FLOAT_{}".format(n))


# ----------------------------------------------------------------------------------------- material setup

def get_or_create_material(name):
    path = "{}/{}".format(MAT_DIR, name)
    if EAL.does_asset_exist(path):
        mat = EAL.load_asset(path)
        if not isinstance(mat, unreal.Material):
            error("{} exists but is a {}, not a Material; delete it and re-run".format(
                path, type(mat).__name__))
            return None
        MEL.delete_all_material_expressions(mat)
        log("  rebuilding existing {}".format(path))
        return mat
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    mat = tools.create_asset(name, MAT_DIR, unreal.Material, unreal.MaterialFactoryNew())
    if mat is None:
        error("could not create {}".format(path))
        return None
    log("  created {}".format(path))
    return mat


def configure(mat, domain="surface", blend="opaque", shading="lit", two_sided=False, instanced=True):
    """Reset every top-level option we care about so a rebuilt asset never keeps stale settings."""
    domains = {
        "surface": enum_value(unreal.MaterialDomain, "MD_SURFACE"),
        "post": enum_value(unreal.MaterialDomain, "MD_POST_PROCESS"),
    }
    blends = {
        "opaque": enum_value(unreal.BlendMode, "BLEND_OPAQUE"),
        "translucent": enum_value(unreal.BlendMode, "BLEND_TRANSLUCENT"),
    }
    shadings = {
        "lit": enum_value(unreal.MaterialShadingModel, "MSM_DEFAULT_LIT"),
        "unlit": enum_value(unreal.MaterialShadingModel, "MSM_UNLIT"),
        "clearcoat": enum_value(unreal.MaterialShadingModel, "MSM_CLEAR_COAT"),
    }
    set_prop(mat, "material_domain", domains[domain])
    set_prop(mat, "blend_mode", blends[blend])
    set_prop(mat, "shading_model", shadings[shading])
    set_prop(mat, "two_sided", two_sided)
    if domain == "surface":
        # Track scenery, traffic, skid marks and the particle pool all render through instanced static meshes.
        set_prop(mat, "used_with_instanced_static_meshes", instanced, required=False)
        set_prop(mat, "used_with_spline_meshes", instanced, required=False)
        set_prop(mat, "used_with_static_lighting", False, required=False)


def finish(mat, graph_ok):
    path = "{}/{}".format(MAT_DIR, mat.get_name())
    try:
        MEL.layout_material_expressions(mat)
    except Exception:  # noqa: BLE001 - cosmetic only
        pass
    MEL.recompile_material(mat)
    if not EAL.save_asset(path, only_if_is_dirty=False):
        error("save failed for {}".format(path))
        return False
    log("  saved {}{}".format(path, "" if graph_ok else " (graph incomplete, see errors above)"))
    return graph_ok


def build_material(name, builder):
    log("material {}".format(name))
    mat = get_or_create_material(name)
    if mat is None:
        return False
    ok = True
    try:
        builder(mat, Graph(mat))
    except Exception as exc:  # noqa: BLE001
        ok = False
        error("{} graph: {}\n{}".format(name, exc, traceback.format_exc()))
    return finish(mat, ok)


# ----------------------------------------------------------------------------------------- M_Apex_Paint

def build_paint(mat, g):
    configure(mat, shading="clearcoat")
    color = g.vector("Color", (1.0, 0.1, 0.3), -900, -300)
    metallic = g.scalar("Metallic", 0.6, -900, -100)
    roughness = g.scalar("Roughness", 0.25, -900, 0)
    clearcoat = g.scalar("ClearCoat", 1.0, -900, 150)
    coat_rough = g.scalar("ClearCoatRoughness", 0.04, -900, 250)
    glow = g.scalar("EmissiveStrength", 0.0, -900, 400)

    # A touch of facing-ratio darkening reads as candy depth under the clear coat.
    fres = g.expr(unreal.MaterialExpressionFresnel, -900, -450, exponent=2.5, base_reflect_fraction=0.0)
    base = g.custom("PaintDepth",
                    "return Color * lerp(1.0, 0.72, saturate(Fres));",
                    [("Color", color), ("Fres", fres)], out_type(3), -550, -350)
    g.out(base, MP.MP_BASE_COLOR)
    g.out(metallic, MP.MP_METALLIC)
    g.out(roughness, MP.MP_ROUGHNESS)
    # Clear Coat shading model reads ClearCoat from CustomData0 and ClearCoatRoughness from CustomData1.
    g.out(clearcoat, enum_value(MP, "MP_CUSTOM_DATA0"))  # UE-API-CHECK: MP_CUSTOM_DATA0/1 enum names
    g.out(coat_rough, enum_value(MP, "MP_CUSTOM_DATA1"))
    emissive = g.mul(color, glow, -550, 400)
    g.out(emissive, MP.MP_EMISSIVE_COLOR)


# ----------------------------------------------------------------------------------------- M_Apex_Emissive

def build_emissive(mat, g):
    configure(mat, shading="unlit")
    color = g.vector("Color", (0.0, 0.9, 1.0), -900, -200)
    strength = g.scalar("EmissiveStrength", 20.0, -900, -50)
    i0 = g.instance_data(0, 1.0, -900, 100)
    i1 = g.instance_data(1, 1.0, -900, 200)
    i2 = g.instance_data(2, 1.0, -900, 300)
    i3 = g.instance_data(3, 1.0, -900, 400)
    # On plain meshes the instance data reads 1, so this is just Color * EmissiveStrength.
    # On the FX particle pool, custom data 0-2 tint the colour and 3 fades the intensity.
    glow = g.custom("InstanceGlow",
                    "return Color * Strength * float3(I0, I1, I2) * I3;",
                    [("Color", color), ("Strength", strength), ("I0", i0), ("I1", i1), ("I2", i2), ("I3", i3)],
                    out_type(3), -500, 0)
    g.out(glow, MP.MP_EMISSIVE_COLOR)


# ----------------------------------------------------------------------------------------- M_Apex_Road

ROAD_MASKS_HLSL = r"""
// UV0.x = lateral metres from the left road edge, UV0.y = metres along the track.
// UV1.x (optional) = normalised lateral 0..1. When the track writes it, the true per-point width is
// recovered so the right edge line follows width changes; when it is 0 the RoadWidth parameter is used.
float u = UV0.x;
float v = UV0.y;
float w = (UV1.x > 0.05) ? (u / UV1.x) : RoadWidth;
w = max(w, 2.0 * EdgeInset + 1.0);

float aa  = max(fwidth(u), 0.002) * 1.5;
float aav = max(fwidth(v), 0.002) * 1.5;
float hw  = 0.5 * LineWidth;

// Solid edge lines.
float edgeL = 1.0 - smoothstep(hw - aa, hw + aa, abs(u - EdgeInset));
float edgeR = 1.0 - smoothstep(hw - aa, hw + aa, abs(u - (w - EdgeInset)));

// Dashed lane dividers every LaneWidth metres from the left edge (4 lanes on an 18 m road).
float k = floor(u / LaneWidth + 0.5);
float laneU = k * LaneWidth;
float laneValid = step(0.5, k) * step(laneU, w - 0.6 * LaneWidth);
float lane = 1.0 - smoothstep(hw - aa, hw + aa, abs(u - laneU));
float period = max(DashLength + DashGap, 0.01);
float pv = frac(v / period) * period;
float dash = smoothstep(0.0, aav, pv) * (1.0 - smoothstep(DashLength - aav, DashLength, pv));
float paint = saturate(max(max(edgeL, edgeR), lane * laneValid * dash));

// Neon kerb glow in the strip outside each edge line.
float gw = max(GlowWidth, 0.01);
float gl = saturate(1.0 - u / gw);
float gr = saturate(1.0 - (w - u) / gw);
float glow = saturate(gl * gl + gr * gr);

// Big soft wet patches from layered sines: no texture, no hash, stable at any distance.
float n1 = sin(u * 0.83 + sin(v * 0.071) * 2.3) * sin(v * 0.157 + sin(u * 0.29 + v * 0.013) * 3.1);
float n2 = sin(v * 0.61 + u * 1.7) * sin(v * 0.23 - u * 0.4);
float n = (n1 * 0.8 + n2 * 0.2) * 0.5 + 0.5;
float wet = smoothstep(0.52, 0.8, n);

return float3(paint, glow, wet);
"""


def build_road(mat, g):
    configure(mat, shading="lit")
    uv0 = g.texcoord(0, -1400, -400)
    uv1 = g.texcoord(1, -1400, -300)
    p = {
        "RoadWidth": g.scalar("RoadWidth", 18.0, -1400, -150),
        "LaneWidth": g.scalar("LaneWidth", 4.5, -1400, -50),
        "LineWidth": g.scalar("LineWidth", 0.15, -1400, 50),
        "EdgeInset": g.scalar("EdgeInset", 0.45, -1400, 150),
        "DashLength": g.scalar("DashLength", 3.0, -1400, 250),
        "DashGap": g.scalar("DashGap", 6.0, -1400, 350),
        "GlowWidth": g.scalar("GlowWidth", 0.35, -1400, 450),
    }
    masks = g.custom("RoadMasks (paint, glow, wet)", ROAD_MASKS_HLSL,
                     [("UV0", uv0), ("UV1", uv1)] + [(k, v) for k, v in p.items()],
                     out_type(3), -1000, 0)

    color = g.vector("Color", (0.02, 0.02, 0.025), -1000, -500)
    line_color = g.vector("LineColor", (0.85, 0.85, 0.9), -1000, -350)
    glow_color = g.vector("GlowColor", (0.0, 0.9, 1.0), -1000, 300)
    strength = g.scalar("EmissiveStrength", 6.0, -1000, 450)
    line_glow = g.scalar("LineEmissive", 0.35, -1000, 550)
    roughness = g.scalar("Roughness", 0.35, -1000, 650)
    metallic = g.scalar("Metallic", 0.0, -1000, 750)

    base = g.custom("RoadBase",
                    "float3 asphalt = Color * lerp(1.0, 0.55, M.z);\nreturn lerp(asphalt, LineColor, M.x);",
                    [("M", masks), ("Color", color), ("LineColor", line_color)], out_type(3), -550, -300)
    rough = g.custom("RoadRoughness",
                     "float r = lerp(Roughness, Roughness * 0.3, M.z);\nreturn lerp(r, 0.6, M.x);",
                     [("M", masks), ("Roughness", roughness)], out_type(1), -550, 100)
    emis = g.custom("RoadGlow",
                    "return GlowColor * (Strength * M.y) + LineColor * (LineEmissive * M.x);",
                    [("M", masks), ("GlowColor", glow_color), ("Strength", strength),
                     ("LineColor", line_color), ("LineEmissive", line_glow)], out_type(3), -550, 400)
    g.out(base, MP.MP_BASE_COLOR)
    g.out(rough, MP.MP_ROUGHNESS)
    g.out(metallic, MP.MP_METALLIC)
    g.out(emis, MP.MP_EMISSIVE_COLOR)


# ----------------------------------------------------------------------------------------- M_Apex_Glass

def build_glass(mat, g):
    configure(mat, blend="translucent", shading="lit")
    # Surface forward shading gives translucent glass real specular reflections.
    set_prop(mat, "translucency_lighting_mode",
             enum_value(unreal.TranslucencyLightingMode, "TLM_SURFACE"), required=False)
    color = g.vector("Color", (0.02, 0.03, 0.05), -800, -300)
    opacity = g.scalar("Opacity", 0.35, -800, 0)
    roughness = g.scalar("Roughness", 0.05, -800, 150)
    metallic = g.scalar("Metallic", 0.0, -800, 250)
    fres = g.expr(unreal.MaterialExpressionFresnel, -800, -150, exponent=4.0, base_reflect_fraction=0.04)
    # Glancing angles go nearly opaque, like real windscreens.
    op = g.lerp(opacity, 0.92, fres, -450, 0)
    g.out(color, MP.MP_BASE_COLOR)
    g.out(op, MP.MP_OPACITY)
    g.out(roughness, MP.MP_ROUGHNESS)
    g.out(metallic, MP.MP_METALLIC)
    spec = g.const(1.0, -450, 200)
    g.out(spec, MP.MP_SPECULAR)


# ----------------------------------------------------------------------------------------- M_Apex_Smoke

SMOKE_ALPHA_HLSL = r"""
// Sphere meshes: soft fresnel edge. Plane/quad meshes: set UVFalloff = 1 for a radial disc from UVs.
float sphere = pow(saturate(1.0 - Fres), SoftPower);
float r = length(UV - 0.5) * 2.0;
float disc = saturate(1.0 - r);
disc = disc * disc * (3.0 - 2.0 * disc);
float shape = lerp(sphere, disc, saturate(UVFalloff));
return saturate(Opacity * InstAlpha * shape);
"""


def build_smoke(mat, g):
    configure(mat, blend="translucent", shading="unlit")
    color = g.vector("Color", (1.0, 1.0, 1.0), -1000, -400)
    strength = g.scalar("EmissiveStrength", 1.0, -1000, -250)
    i0 = g.instance_data(0, 1.0, -1000, -150)
    i1 = g.instance_data(1, 1.0, -1000, -50)
    i2 = g.instance_data(2, 1.0, -1000, 50)
    i3 = g.instance_data(3, 1.0, -1000, 150)
    emis = g.custom("SmokeColor",
                    "return Color * Strength * float3(I0, I1, I2);",
                    [("Color", color), ("Strength", strength), ("I0", i0), ("I1", i1), ("I2", i2)],
                    out_type(3), -600, -300)
    g.out(emis, MP.MP_EMISSIVE_COLOR)

    opacity = g.scalar("Opacity", 0.6, -1000, 300)
    falloff = g.scalar("UVFalloff", 0.0, -1000, 400)
    soft = g.scalar("SoftPower", 1.5, -1000, 500)
    uv = g.texcoord(0, -1000, 600)
    fres = g.expr(unreal.MaterialExpressionFresnel, -1000, 700, exponent=1.0, base_reflect_fraction=0.0)
    alpha = g.custom("SmokeAlpha", SMOKE_ALPHA_HLSL,
                     [("UV", uv), ("Fres", fres), ("UVFalloff", falloff), ("SoftPower", soft),
                      ("Opacity", opacity), ("InstAlpha", i3)],
                     out_type(1), -600, 300)
    # Soft intersection with the road and walls instead of hard clipping lines.
    depth_fade = g.expr(unreal.MaterialExpressionDepthFade, -600, 550)
    set_prop(depth_fade, "opacity_default", 1.0, required=False)  # UE-API-CHECK: DepthFade property names
    set_prop(depth_fade, "fade_distance_default", 60.0, required=False)
    final = g.mul(alpha, depth_fade, -300, 400)
    g.out(final, MP.MP_OPACITY)


# ----------------------------------------------------------------------------------------- M_Apex_Ground

GROUND_GRID_HLSL = r"""
// World-aligned XY grid in cm. Returns (minor, major) line coverage, anti-aliased and faded with distance.
float gs = max(GridSize, 1.0);
float2 p = WP.xy / gs;
float2 fw = max(fwidth(p), 1e-5);
float2 lw = (LineWidth / gs) * 0.5;
float2 d = abs(frac(p - 0.5) - 0.5);
float2 g = (1.0 - smoothstep(lw - fw, lw + fw, d)) * saturate(lw / fw);
float minorLine = max(g.x, g.y);

float me = max(MajorEvery, 1.0);
float2 pm = p / me;
float2 fwm = max(fwidth(pm), 1e-5);
float2 lwm = lw * 2.0 / me;
float2 dm = abs(frac(pm - 0.5) - 0.5);
float2 gm = (1.0 - smoothstep(lwm - fwm, lwm + fwm, dm)) * saturate(lwm / fwm);
float majorLine = max(gm.x, gm.y);

float fade = 1.0 - smoothstep(FadeStart, FadeEnd, Depth);
return float2(minorLine * 0.35, majorLine) * fade;
"""


def build_ground(mat, g):
    configure(mat, shading="lit")
    wp = g.expr(unreal.MaterialExpressionWorldPosition, -1200, -200)
    depth = g.expr(unreal.MaterialExpressionPixelDepth, -1200, -100)
    grid = g.custom("GroundGrid (minor, major)", GROUND_GRID_HLSL,
                    [("WP", wp), ("Depth", depth),
                     ("GridSize", g.scalar("GridSize", 1000.0, -1200, 0)),
                     ("MajorEvery", g.scalar("MajorEvery", 10.0, -1200, 100)),
                     ("LineWidth", g.scalar("LineWidth", 12.0, -1200, 200)),
                     ("FadeStart", g.scalar("FadeStart", 20000.0, -1200, 300)),
                     ("FadeEnd", g.scalar("FadeEnd", 120000.0, -1200, 400))],
                    out_type(2), -800, 0)
    color = g.vector("Color", (0.008, 0.01, 0.018), -800, -400)
    glow_color = g.vector("GlowColor", (0.0, 0.55, 1.0), -800, 250)
    strength = g.scalar("EmissiveStrength", 1.5, -800, 400)
    emis = g.custom("GroundGlow", "return GlowColor * Strength * (G.x + G.y);",
                    [("G", grid), ("GlowColor", glow_color), ("Strength", strength)],
                    out_type(3), -450, 200)
    g.out(color, MP.MP_BASE_COLOR)
    g.out(g.scalar("Roughness", 0.55, -450, -100), MP.MP_ROUGHNESS)
    g.out(g.scalar("Metallic", 0.0, -450, 0), MP.MP_METALLIC)
    g.out(emis, MP.MP_EMISSIVE_COLOR)


# ----------------------------------------------------------------------------------------- M_Apex_SpeedPP

TAP_HLSL = r"""
// Move this pixel's sample toward the screen centre. Centre stays sharp, edges smear.
float2 d = UV - 0.5;
float aspect = InvSize.y / max(InvSize.x, 1e-6);
float r = length(d * float2(aspect, 1.0));
float edge = smoothstep(0.12, 0.75, r);
return UV - d * ({k} * Amount * edge);
"""

CHROMA_HLSL = r"""
float2 d = UV - 0.5;
float aspect = InvSize.y / max(InvSize.x, 1e-6);
float r = length(d * float2(aspect, 1.0));
float edge = smoothstep(0.1, 0.8, r);
return UV + d * ({sign} * Amount * edge);
"""

COMBINE_HLSL = r"""
float2 d = UV - 0.5;
float aspect = InvSize.y / max(InvSize.x, 1e-6);
float2 da = d * float2(aspect, 1.0);
float r = length(da);
float edge = smoothstep(0.12, 0.75, r);
float spd = saturate(Speed);
float nit = saturate(Nitro);

// Radial blur: average of taps pulled toward the centre.
float3 col = Base.rgb;
float3 blur = (Base.rgb + T1.rgb + T2.rgb + T3.rgb + T4.rgb + T5.rgb + T6.rgb) * (1.0 / 7.0);
col = lerp(col, blur, saturate(spd * 1.25) * edge);

// Nitro: red/blue split toward the edges.
float ch = nit * edge;
col.r = lerp(col.r, CR.r, ch);
col.b = lerp(col.b, CB.b, ch);

// Speed lines: angular bins, each with a streak that races outward.
float ang = atan2(da.y, da.x);
float seg = (ang * 0.15915494 + 0.5) * LineCount;
float id = floor(seg);
float f = frac(seg);
float h1 = frac(sin(id * 127.1 + 3.7) * 43758.5453);
float h2 = frac(sin(id * 269.5 + 1.3) * 18731.731);
float h3 = frac(sin(id * 419.2 + 7.1) * 27183.157);
float thick = lerp(0.08, 0.3, h1);
float lineMask = 1.0 - smoothstep(thick * 0.5, thick, abs(f - 0.5) * 2.0);
float head = frac(Time * lerp(1.1, 2.8, h2) * (0.6 + spd) + h3);
float rr = saturate((r - 0.18) / 0.62);
float tail = lerp(0.15, 0.45, h1);
float streak = smoothstep(head - tail, head, rr) * (1.0 - smoothstep(head, head + 0.02, rr));
float density = lerp(0.2, 0.75, max(spd, nit));
float active = step(1.0 - density, h3);
float amount = saturate(max(spd, nit) * 1.5 - 0.3);
float lines = lineMask * streak * active * smoothstep(0.22, 0.6, r) * amount;
float3 lc = lerp(LineColor, NitroTint, nit);
col += lc * (lines * LineIntensity);

// Nitro edge tint.
col = lerp(col, col * NitroTint * 1.6 + NitroTint * 0.05, nit * edge * edge * 0.35);
return col;
"""


def build_speed_pp(mat, g):
    configure(mat, domain="post")
    set_prop(mat, "blendable_location",
             enum_value(unreal.BlendableLocation,
                        "BL_SCENE_COLOR_AFTER_TONEMAPPING", "BL_AFTER_TONEMAPPING"))  # UE-API-CHECK: enum name in 5.8
    set_prop(mat, "blendable_priority", 10, required=False)

    speed = g.scalar("SpeedAmount", 0.0, -2000, -600)
    nitro = g.scalar("NitroAmount", 0.0, -2000, -500)
    blur_strength = g.scalar("BlurStrength", 0.08, -2000, -400)
    chroma_strength = g.scalar("ChromaStrength", 0.012, -2000, -300)
    # In post process materials TexCoord 0 is the viewport UV, which is what SceneTexture UVs expect.
    uv = g.texcoord(0, -2000, -150)  # UE-API-CHECK: SceneTexture 'UVs' pin takes viewport UV in PP domain
    pp_id = enum_value(unreal.SceneTextureId, "PPI_POST_PROCESS_INPUT0")

    def scene(x, y, uv_src=None):
        node = g.expr(unreal.MaterialExpressionSceneTexture, x, y, scene_texture_id=pp_id)
        set_prop(node, "filtered", True, required=False)
        if uv_src is not None:
            g.link(uv_src, "", node, "UVs")
        return node

    base = scene(-1200, -700)
    inv_size_src = scene(-2000, 0)  # its InvSize output gives 1/viewport size for the aspect ratio
    amount = g.mul(speed, blur_strength, -1700, -450)
    chroma_amount = g.mul(nitro, chroma_strength, -1700, -300)

    taps = []
    for i, k in enumerate((0.15, 0.3, 0.45, 0.6, 0.78, 1.0)):
        y = -550 + i * 160
        tap_uv = g.custom("BlurTapUV{}".format(i + 1), TAP_HLSL.replace("{k}", repr(k)),
                          [("UV", uv), ("Amount", amount), ("InvSize", inv_size_src, "InvSize")],
                          out_type(2), -1500, y)
        taps.append(scene(-1200, y, tap_uv))

    chroma = []
    for i, sign in enumerate(("1.0", "-1.0")):  # red pushed outward, blue pulled inward
        y = 450 + i * 160
        cuv = g.custom("ChromaUV{}".format("R" if i == 0 else "B"), CHROMA_HLSL.replace("{sign}", sign),
                       [("UV", uv), ("Amount", chroma_amount), ("InvSize", inv_size_src, "InvSize")],
                       out_type(2), -1500, y)
        chroma.append(scene(-1200, y, cuv))

    time = g.expr(unreal.MaterialExpressionTime, -1200, 800)
    inputs = [("Base", base, "Color")]
    inputs += [("T{}".format(i + 1), t, "Color") for i, t in enumerate(taps)]
    inputs += [("CR", chroma[0], "Color"), ("CB", chroma[1], "Color"),
               ("UV", uv), ("InvSize", inv_size_src, "InvSize"), ("Time", time),
               ("Speed", speed), ("Nitro", nitro),
               ("LineColor", g.vector("LineColor", (0.75, 0.95, 1.0), -1200, 900)),
               ("NitroTint", g.vector("NitroTint", (0.3, 0.6, 1.0), -1200, 1050)),
               ("LineCount", g.scalar("LineCount", 72.0, -1200, 1200)),
               ("LineIntensity", g.scalar("LineIntensity", 0.55, -1200, 1300))]
    combined = g.custom("SpeedFX", COMBINE_HLSL, inputs, out_type(3), -700, 0)
    g.out(combined, MP.MP_EMISSIVE_COLOR)


MATERIALS = (
    ("M_Apex_Paint", build_paint),
    ("M_Apex_Emissive", build_emissive),
    ("M_Apex_Road", build_road),
    ("M_Apex_Glass", build_glass),
    ("M_Apex_Smoke", build_smoke),
    ("M_Apex_Ground", build_ground),
    ("M_Apex_SpeedPP", build_speed_pp),
)


# ----------------------------------------------------------------------------------------- maps

def editor_world():
    try:
        return unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    except Exception:  # noqa: BLE001
        return unreal.EditorLevelLibrary.get_editor_world()


def find_world_settings(world):
    try:
        ws = world.get_world_settings()  # UE-API-CHECK: UWorld::K2_GetWorldSettings exposed as get_world_settings
        if ws:
            return ws
    except Exception:  # noqa: BLE001
        pass
    found = unreal.GameplayStatics.get_all_actors_of_class(world, unreal.WorldSettings)
    return found[0] if found else None


def open_or_create_map(map_path):
    """Returns the editor world for map_path, creating a blank (non World Partition) map if needed."""
    if EAL.does_asset_exist(map_path):
        log("  loading existing {}".format(map_path))
        world = unreal.EditorLoadingAndSavingUtils.load_map(map_path)
        return world or editor_world()
    log("  creating {}".format(map_path))
    world = None
    try:
        # Interactive runs ask to save the current level first; headless runs have nothing to save.
        world = unreal.EditorLoadingAndSavingUtils.new_blank_map(not is_commandlet())
    except Exception as exc:  # noqa: BLE001
        warn("new_blank_map failed ({}); trying LevelEditorSubsystem.new_level".format(exc))
    if world is None:
        les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
        if not les.new_level(map_path):
            return None
        world = editor_world()
    return world


def ensure_map(map_path, game_mode_path):
    log("map {}".format(map_path))
    world = open_or_create_map(map_path)
    if world is None:
        error("could not create or load {}".format(map_path))
        return False

    actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    starts = [a for a in actors.get_all_level_actors() if isinstance(a, unreal.PlayerStart)]
    if not starts:
        ps = actors.spawn_actor_from_class(unreal.PlayerStart, unreal.Vector(0.0, 0.0, 200.0),
                                           unreal.Rotator(0.0, 0.0, 0.0))
        if ps is None:
            error("could not spawn PlayerStart in {}".format(map_path))
        else:
            log("  added PlayerStart")
    else:
        log("  PlayerStart present")

    ws = find_world_settings(world)
    gm_class = unreal.load_class(None, game_mode_path)
    if ws is None:
        error("no WorldSettings in {}".format(map_path))
    elif gm_class is None:
        # DefaultEngine.ini still routes these maps (GlobalDefaultGameMode + the "Race" map prefix).
        warn("{} not found (is the NeonApex editor module built and the class implemented?). "
             "World Settings GameMode left as is; ini defaults still apply.".format(game_mode_path))
    else:
        if set_prop(ws, "default_game_mode", gm_class):
            log("  GameMode override = {}".format(game_mode_path))

    saved = False
    try:
        saved = unreal.EditorLoadingAndSavingUtils.save_map(world, map_path)
    except Exception as exc:  # noqa: BLE001
        warn("save_map raised {}; trying LevelEditorSubsystem.save_current_level".format(exc))
    if not saved:
        try:
            saved = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).save_current_level()
        except Exception as exc:  # noqa: BLE001
            warn("save_current_level raised {}".format(exc))
    if not saved:
        error("could not save {}".format(map_path))
        return False
    log("  saved {}".format(map_path))
    return True


# ----------------------------------------------------------------------------------------- main

def main():
    log("NEON APEX content setup starting (engine {})".format(unreal.SystemLibrary.get_engine_version()))
    for folder in (MAT_DIR, MAP_DIR):
        if not EAL.does_directory_exist(folder):
            EAL.make_directory(folder)

    built = 0
    for name, builder in MATERIALS:
        if build_material(name, builder):
            built += 1
    log("materials: {}/{} built cleanly".format(built, len(MATERIALS)))

    maps_ok = 0
    for path, gm in (("{}/MainMenu".format(MAP_DIR), MENU_GAME_MODE),
                     ("{}/Race".format(MAP_DIR), RACE_GAME_MODE)):
        try:
            if ensure_map(path, gm):
                maps_ok += 1
        except Exception as exc:  # noqa: BLE001
            error("map {}: {}\n{}".format(path, exc, traceback.format_exc()))
    log("maps: {}/2 ready".format(maps_ok))

    # World pass: MPC_ApexWorld, M_Apex_Road rebuild, world masters and MI_W_* (apex_world_materials.py).
    try:
        import importlib
        import apex_world_materials
        importlib.reload(apex_world_materials)  # pick up edits when re-run inside a live editor
        apex_world_materials.run(globals())
    except Exception as exc:  # noqa: BLE001
        error("world materials: {}\n{}".format(exc, traceback.format_exc()))

    # Car materials, then point every imported mesh slot at its MI (apex_car_materials.py, apex_bind_slots.py).
    # City kit (facades, signage, rooftops, street, set pieces) and road detail (ribbon, decals) materials, when present.
    # VFX meshes + 3D logo (vfx / ui groups): additive VFX and logo MIs (apex_vfx_materials.py).
    for mod_name in ("apex_city_kit_materials", "apex_road_detail_materials", "apex_vfx_materials", "apex_speedfx_materials",
                     "apex_sky_materials", "apex_canyon_materials"):
        try:
            import importlib
            import importlib.util
            if importlib.util.find_spec(mod_name) is None:
                continue
            mod = importlib.import_module(mod_name)
            importlib.reload(mod)
            rc = mod.main() if hasattr(mod, "main") else mod.run()
            if rc:
                error("{} reported {} error(s)".format(mod_name, rc))
        except Exception as exc:  # noqa: BLE001
            error("{}: {}\n{}".format(mod_name, exc, traceback.format_exc()))

    for mod_name in ("apex_car_materials", "apex_bind_slots"):
        try:
            import importlib
            mod = importlib.import_module(mod_name)
            importlib.reload(mod)
            rc = mod.main() if hasattr(mod, "main") else mod.run()
            if rc:
                error("{} reported {} error(s)".format(mod_name, rc))
        except Exception as exc:  # noqa: BLE001
            error("{}: {}\n{}".format(mod_name, exc, traceback.format_exc()))

    for w in WARNINGS:
        unreal.log_warning("{} warning: {}".format(PREFIX, w))
    if ERRORS:
        for e in ERRORS:
            unreal.log_error("{} error: {}".format(PREFIX, e.splitlines()[0]))
        unreal.log_error("APEX_SETUP: FAILED ({} errors)".format(len(ERRORS)))
        raise RuntimeError("apex_setup failed with {} errors".format(len(ERRORS)))
    unreal.log("APEX_SETUP: OK ({} warnings)".format(len(WARNINGS)))


# Unreal's -script runner executes the file as __main__; never run on a plain "import apex_setup".
if __name__ != "apex_setup":
    main()
