"""NITRO RIFT world-pass materials (Unreal Editor Python). Safe to run any number of times.

Called from apex_setup.main() after the base materials and maps:
    import apex_world_materials
    apex_world_materials.run(globals())

It can also run on its own (Tools > Execute Python Script, or -run=pythonscript -script=<this file>); it then
imports apex_setup as a module (which does not run its main()) and borrows its graph helpers.

Creates under /Game/NeonApex/Materials/World/:
  MPC_ApexWorld          scalars Wetness, RainAmount, NeonPulse, CrowdExcite, WindStrength (AApexWorldLife drives them)
  M_Apex_Surface         lit; Color/Metallic/Roughness, optional BC/N/ORM (UVScale), CD0..2 tint, Wettable, emissive
  M_Apex_SurfaceMasked   same, masked + two-sided (foliage, chain-link, paint quads, decals), optional wind WPO
  M_Apex_Neon            unlit; Color x EmissiveStrength x CD0..2 x CD3, blink, pulse, flicker, optional E texture/mask
  M_Apex_ScreenAnim      unlit; TexA/B/C slide cycle every Period s (phase CD5), scanlines, pan U
  M_Apex_Holo            translucent additive, two-sided, unlit; texture RGB x A, pan, flicker, scanlines
  M_Apex_BldWindows      lit + emissive window atlas; V offset CD4, lit cells by hash < CD6, tint CD0..2, CD3
  M_Apex_Skyline         unlit masked two-sided backdrop cards; BC.rgb*K + E*K2, haze
  M_Apex_SkyDome         unlit IsSky dome; T_Env_Sky_Neon_BC (procedural gradient when missing)
  M_Apex_Crowd           masked two-sided crowd cards; flipbook cell CD4, WPO bob x CrowdExcite
  M_Apex_Water           lit harbor water; two panned normals, rain ripples x RainAmount, optional world UVs
  M_Apex_Steam           translucent unlit noise plume, camera-facing WPO, neon tint CD0..2, depth fade
  M_Apex_Rain            translucent unlit streaks; per-instance WPO fall x RainAmount
  M_Apex_FacadeInterior  parallax interior atlas (only when environment_facades is imported)
  M_Apex_FacadeNeon      facade neon atlas, word offset from CD4 (only when environment_facades is imported)
  MI_W_*                 one instance per imported material slot (see MI_TABLE), plus a few named extras
and rebuilds /Game/NeonApex/Materials/M_Apex_Road in place (same parameter names, so AApexTrack keeps working)
with a UseRibbon static switch, textured asphalt and the wet puddle recipe.

Every master has bUsedWithInstancedStaticMeshes. Per-instance custom data follows ApexWorldCD in
Public/ApexWorldTypes.h: 0..2 tint, 3 intensity, 4 variant, 5 phase, 6 lit fraction, 7 extra. On meshes without
custom data (procedural meshes, plain static meshes) every read returns the contract default.

Texture names come from Content/NeonApex/Data/imported_assets.json. A missing texture (or a missing JSON) means a
constant-value fallback plus a warning; the materials still compile and the game never looks worse than without them.
The last step prints every material slot in the JSON that has no MI_W_* (coverage report).
"""

import math
import json
import os
import traceback
import types

import unreal

import apex_surface_detail as DETAIL

PREFIX = "[apex_world]"
WORLD_DIR = "/Game/NeonApex/Materials/World"
BASE_DIR = "/Game/NeonApex/Materials"
MPC_NAME = "MPC_ApexWorld"
JSON_REL = "NeonApex/Data/imported_assets.json"
PARAM_GROUP = "Apex"

MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary

# MPC defaults. These are what the materials see before AApexWorldLife writes anything (or when it is disabled):
# a damp-but-dry street, no rain, no beat pulse, a calm crowd, a light breeze.
MPC_PARAMS = (
    ("Wetness", 0.5),
    ("RainAmount", 0.0),
    ("NeonPulse", 0.0),
    ("CrowdExcite", 0.3),
    ("WindStrength", 0.3),
)
MPC_DEFAULTS = dict(MPC_PARAMS)

# ApexWorldCD defaults (FApexInstanceDesc::CD) = what a material reads on anything that is not an instance.
CD_DEFAULTS = (1.0, 1.0, 1.0, 1.0, 0.0, 0.0, 0.3, 0.0)
CD_TINT_R, CD_TINT_G, CD_TINT_B, CD_INTENSITY, CD_VARIANT, CD_PHASE, CD_LIT, CD_EXTRA = range(8)

# Groups whose slots are bound by the world registry. Everything else (cars, ui, vfx) has its own materials.
NON_WORLD_GROUP_PREFIXES = ("cars_", "ui", "vfx")

S = None  # the apex_setup module (graph helpers, log/warn/error lists); set by run()


# ----------------------------------------------------------------------------------------- small utils

def log(msg):
    S.log("{} {}".format(PREFIX, msg))


def warn(msg):
    S.warn("{} {}".format(PREFIX, msg))


def error(msg):
    S.error("{} {}".format(PREFIX, msg))


def missing(ctx, msg):
    """A missing texture is a warning, unless the whole JSON is missing (already warned once)."""
    if ctx.imported.assets:
        warn(msg)
    else:
        log("  " + msg)


def srgb_to_linear(v):
    return ((v + 0.055) / 1.055) ** 2.4 if v > 0.04045 else v / 12.92


def lin(c):
    """'#RRGGBB' (sRGB) -> linear tuple; tuples/lists are taken as linear already."""
    if isinstance(c, str):
        h = c.lstrip("#")
        return tuple(srgb_to_linear(int(h[i:i + 2], 16) / 255.0) for i in (0, 2, 4))
    return tuple(float(x) for x in c)


def lc(c, a=1.0):
    rgb = lin(c)
    alpha = rgb[3] if len(rgb) > 3 else a
    return unreal.LinearColor(rgb[0], rgb[1], rgb[2], alpha)


def mprop(name):
    return S.enum_value(unreal.MaterialProperty, name)


def slot_mi_name(slot, group=None):
    """M_Bld_Windows -> MI_W_Bld_Windows; with a group -> MI_W_<group>__Bld_Windows (ApexAssetRegistry contract)."""
    s = slot[2:] if slot.startswith("M_") else slot
    return "MI_W_{}__{}".format(group, s) if group else "MI_W_{}".format(s)


def split_src(src):
    if isinstance(src, tuple):
        return src[0], src[1]
    return src, ""


def asset_obj_path(folder, name):
    return "{}/{}.{}".format(folder, name, name)


# ----------------------------------------------------------------------------------------- imported asset data

class Imported(object):
    """Reads imported_assets.json once. Every lookup may return None."""

    def __init__(self):
        self.data = {}
        self.assets = {}
        self.groups = {}
        self.cache = {}
        self.missing = set()
        path = ""
        try:
            content = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir())
            path = os.path.join(content, JSON_REL)
            with open(path, "r") as fh:
                self.data = json.load(fh)
            self.assets = self.data.get("assets", {}) or {}
            self.groups = self.data.get("groups", {}) or {}
            log("imported_assets.json: {} assets, {} groups (schema {})".format(
                len(self.assets), len(self.groups), self.data.get("schema")))
        except Exception as exc:  # noqa: BLE001 - a missing or broken JSON only disables textures
            warn("imported_assets.json not readable ({}): {}. Every texture uses its constant fallback.".format(
                path, exc))

    def has_group(self, slug):
        return slug in self.groups

    def entry(self, name):
        e = self.assets.get(name)
        if e is None:
            for key, val in self.assets.items():
                if key.split("@")[0] == name:
                    return val
        return e

    def texture(self, name):
        """imported_texture(name): the loaded UTexture or None."""
        if not name:
            return None
        if name in self.cache:
            return self.cache[name]
        tex = None
        e = self.entry(name)
        if e is not None and e.get("kind") == "texture" and e.get("path"):
            try:
                tex = EAL.load_asset(e["path"])
            except Exception:  # noqa: BLE001
                tex = None
            if tex is not None and not isinstance(tex, unreal.Texture):
                tex = None
        if tex is None:
            self.missing.add(name)
        self.cache[name] = tex
        return tex

    def first_texture(self, names):
        for n in names:
            t = self.texture(n)
            if t is not None:
                return n, t
        return None, None

    def mesh_slots(self):
        """[(group, asset, [slots])] for every imported mesh."""
        out = []
        for name, e in sorted(self.assets.items()):
            if e.get("kind") != "mesh":
                continue
            slots = (e.get("import") or {}).get("material_slots") or []
            out.append((e.get("group", ""), name.split("@")[0], slots))
        return out


def sampler_for(tex):
    """Mirror of UMaterialExpressionTextureBase::GetSamplerTypeForTexture, so MI texture swaps compile."""
    st = unreal.MaterialSamplerType
    tc = unreal.TextureCompressionSettings
    try:
        comp = tex.get_editor_property("compression_settings")
        srgb = bool(tex.get_editor_property("srgb"))
    except Exception:  # noqa: BLE001
        return None
    virtual = False
    try:
        virtual = bool(tex.get_editor_property("virtual_texture_streaming"))  # UE-API-CHECK: UTexture2D property name
    except Exception:  # noqa: BLE001
        virtual = False

    def is_comp(*names):
        for n in names:
            v = getattr(tc, n, None)
            if v is not None and comp == v:
                return True
        return False

    if is_comp("TC_NORMALMAP"):
        name = "SAMPLERTYPE_NORMAL"
    elif is_comp("TC_MASKS"):
        name = "SAMPLERTYPE_MASKS"
    elif is_comp("TC_GRAYSCALE", "TC_DISPLACEMENTMAP"):
        name = "SAMPLERTYPE_GRAYSCALE" if srgb else "SAMPLERTYPE_LINEAR_GRAYSCALE"
    elif is_comp("TC_ALPHA"):
        name = "SAMPLERTYPE_ALPHA"
    elif is_comp("TC_DISTANCE_FIELD_FONT"):
        name = "SAMPLERTYPE_DISTANCE_FIELD_FONT"
    elif is_comp("TC_HDR", "TC_HDR_COMPRESSED", "TC_HDR_F32", "TC_HALF_FLOAT", "TC_SINGLE_FLOAT"):
        name = "SAMPLERTYPE_LINEAR_COLOR"
    else:
        name = "SAMPLERTYPE_COLOR" if srgb else "SAMPLERTYPE_LINEAR_COLOR"
    if virtual:
        vname = name.replace("SAMPLERTYPE_", "SAMPLERTYPE_VIRTUAL_")
        if hasattr(st, vname):
            name = vname
    return getattr(st, name, None)


# ----------------------------------------------------------------------------------------- graph adapter

class W(object):
    """Graph helper bound to one material: auto-positions nodes, caches shared inputs, records texture params."""

    def __init__(self, ctx, mat):
        self.ctx = ctx
        self.mat = mat
        self.g = S.Graph(mat)
        self.rows = {}
        self.cache = {}
        self.tex_params = {}   # param name -> sampler type (or None if unknown)
        self.switches = set()

    def pos(self, col):
        y = self.rows.get(col, -900)
        self.rows[col] = y + 130
        return -320 * col - 200, y

    # --- constants and parameters
    def scalar(self, name, value, col=6):
        x, y = self.pos(col)
        return self.g.scalar(name, value, x, y)

    def vector(self, name, color, col=6):
        x, y = self.pos(col)
        rgb = lin(color)
        return self.g.vector(name, rgb, x, y)

    def vector4(self, name, rgba, col=6):
        """A vector parameter with its alpha: (node, output) for a float4."""
        node = self.vector(name, tuple(rgba[:3]), col)
        node = node[0] if isinstance(node, tuple) else node
        node.set_editor_property("default_value", unreal.LinearColor(*rgba))
        return node, "RGBA"

    def const(self, value, col=6):
        x, y = self.pos(col)
        return self.g.const(value, x, y)

    def const4(self, rgba, col=5):
        x, y = self.pos(col)
        a = rgba[3] if len(rgba) > 3 else 1.0
        return self.g.expr(unreal.MaterialExpressionConstant4Vector, x, y,
                           constant=unreal.LinearColor(rgba[0], rgba[1], rgba[2], a))

    # --- shared inputs (one node each per material)
    def _cached(self, key, make):
        if key not in self.cache:
            self.cache[key] = make()
        return self.cache[key]

    def uv(self, index=0):
        return self._cached(("uv", index), lambda: self.g.texcoord(index, *self.pos(7)))

    def cd(self, index, default=None):
        d = CD_DEFAULTS[index] if default is None else default
        return self._cached(("cd", index, d), lambda: self.g.instance_data(index, d, *self.pos(7)))

    def rnd(self):
        return self._cached("rnd", lambda: self.g.expr(unreal.MaterialExpressionPerInstanceRandom, *self.pos(7)))

    def time(self):
        return self._cached("time", lambda: self.g.expr(unreal.MaterialExpressionTime, *self.pos(7)))

    def wp(self):
        return self._cached("wp", lambda: self.g.expr(unreal.MaterialExpressionWorldPosition, *self.pos(7)))

    def cam(self):
        return self._cached("cam", lambda: self.g.expr(unreal.MaterialExpressionCameraPositionWS, *self.pos(7)))

    def vcolor(self):
        return self._cached("vc", lambda: self.g.expr(unreal.MaterialExpressionVertexColor, *self.pos(7)))

    def vnormal(self):
        return self._cached("vn", lambda: self.g.expr(unreal.MaterialExpressionVertexNormalWS, *self.pos(7)))

    def mpc(self, name):
        def make():
            x, y = self.pos(7)
            if self.ctx.mpc is None:
                return self.g.const(MPC_DEFAULTS[name], x, y)
            node = self.g.expr(unreal.MaterialExpressionCollectionParameter, x, y)
            # Collection first: setting ParameterName looks its id up in the collection (PostEditChangeProperty).
            node.set_editor_property("collection", self.ctx.mpc)  # UE-API-CHECK: MaterialExpressionCollectionParameter.collection
            node.set_editor_property("parameter_name", name)       # UE-API-CHECK: ...parameter_name resolves ParameterId
            return node
        return self._cached(("mpc", name), make)

    # --- composite helpers
    def custom(self, desc, code, inputs, n, col=2):
        x, y = self.pos(col)
        pins = []
        for entry in inputs:
            node, out = split_src(entry[1])
            pins.append((entry[0], node, out))
        return self.g.custom(desc, code, pins, S.out_type(n), x, y)

    def link_any(self, src, dst, names):
        node, out = split_src(src)
        for name in names:
            if MEL.connect_material_expressions(node, out, dst, name):
                return
        raise RuntimeError("connect {}[{}] -> {}{} failed".format(node.get_name(), out, dst.get_name(), list(names)))

    def tex(self, param, candidates, uv, fallback, col=4):
        """Texture sample parameter (first existing candidate as default) or, if none exists, a float4 constant.
        Returns (node, output) for a float4 value."""
        name, tex = self.ctx.imported.first_texture(candidates)
        if tex is None:
            if candidates:
                missing(self.ctx, "{}: no texture for {} (tried {}); constant fallback".format(
                    self.mat.get_name(), param, ", ".join(candidates)))
            return self.const4(fallback, col), ""
        x, y = self.pos(col)
        node = self.g.expr(unreal.MaterialExpressionTextureSampleParameter2D, x, y)
        node.set_editor_property("parameter_name", param)
        node.set_editor_property("group", PARAM_GROUP)
        node.set_editor_property("texture", tex)
        st = sampler_for(tex)
        if st is not None:
            S.set_prop(node, "sampler_type", st, required=False)
        if uv is not None:
            self.link_any(uv, node, ("UVs", "Coordinates"))  # UE-API-CHECK: TextureSample coordinate pin name
        self.tex_params[param] = st
        return node, "RGBA"  # UE-API-CHECK: TextureSample has an "RGBA" output (float4)

    def switch(self, name, default, when_true, when_false, col=1):
        x, y = self.pos(col)
        node = self.g.expr(unreal.MaterialExpressionStaticSwitchParameter, x, y,
                           parameter_name=name, default_value=bool(default), group=PARAM_GROUP)
        # UE-API-CHECK: StaticSwitchParameter inputs are shown as True/False (A/B underneath)
        self.link_any(when_true, node, ("True", "A"))
        self.link_any(when_false, node, ("False", "B"))
        self.switches.add(name)
        return node

    def tex_switch(self, switch_name, param, candidates, uv, fallback, default=False, col=4):
        """Static switch between a texture parameter and a constant. MIs turn it on when they set the texture."""
        sampled = self.tex(param, candidates, uv, fallback, col)
        const = self.const4(fallback, col)
        return self.switch(switch_name, default, sampled, const, col - 1)

    def out(self, src, prop):
        node, output = split_src(src)
        self.g.out(node, mprop(prop), output)


# ----------------------------------------------------------------------------------------- context

class Ctx(object):
    def __init__(self):
        self.imported = Imported()
        self.mpc = None
        self.masters = {}       # name -> {"path": object path, "tex": {param: sampler}, "switches": set()}
        self.created_mis = set()


def inst_rnd(w):
    """0..1 per instance from where the instance stands. PerInstanceRandom changed from one run to the next, and with it the
    lit windows, the words on the signs and the rooms behind the shop glass: the same street never looked the same twice."""
    def make():
        src = getattr(unreal, "MaterialPositionTransformSource", None)
        cls = getattr(unreal, "MaterialExpressionTransformPosition", None)
        if src is None or cls is None:
            warn("no instance-space transform; falling back to PerInstanceRandom")
            return w.rnd()
        tp = w.g.expr(cls, *w.pos(7))
        S.set_prop(tp, "transform_source_type", S.enum_value(src, "TRANSFORMPOSSOURCE_INSTANCE"))
        S.set_prop(tp, "transform_type", S.enum_value(src, "TRANSFORMPOSSOURCE_WORLD"))
        w.link_any(w.g.expr(unreal.MaterialExpressionConstant3Vector, *w.pos(8)), tp, ("", "Input"))
        return w.custom("InstanceRandom", """
float3 p = round(P / 4.0);
p -= 512.0 * floor(p / 512.0);
return frac(sin(dot(p, float3(12.9898, 78.233, 37.719))) * 4375.8545);
""", [("P", tp)], 1, col=6)
    return w._cached("inst_rnd", make)


def local_position(w):
    """Position in the instance's own space."""
    return w._cached("local_position", lambda: w.g.expr(unreal.MaterialExpressionLocalPosition, *w.pos(7)))


def configure_world(mat, blend="opaque", shading="lit", two_sided=False, nanite=False):
    """apex_setup.configure() plus the blend modes and usage flags the world needs."""
    base_blend = "translucent" if blend in ("translucent", "additive") else "opaque"
    S.configure(mat, blend=base_blend, shading=shading, two_sided=two_sided)
    if blend == "masked":
        S.set_prop(mat, "blend_mode", S.enum_value(unreal.BlendMode, "BLEND_MASKED"))
        S.set_prop(mat, "opacity_mask_clip_value", 0.5, required=False)
    elif blend == "additive":
        S.set_prop(mat, "blend_mode", S.enum_value(unreal.BlendMode, "BLEND_ADDITIVE"))
    # Explicit: instanced meshes (ISM and HISM) are how the whole world is drawn.
    S.set_prop(mat, "used_with_instanced_static_meshes", True, required=False)
    # Imported meshes above 5k tris are Nanite (facade buildings, set pieces). A material bound at runtime without
    # the Nanite usage flag would fall back to the default material, so opaque masters carry it.
    if nanite:
        S.set_prop(mat, "used_with_nanite", True, required=False)  # UE-API-CHECK: bUsedWithNanite python name


def get_or_create_material(path_dir, name):
    path = "{}/{}".format(path_dir, name)
    if EAL.does_asset_exist(path):
        mat = EAL.load_asset(path)
        if not isinstance(mat, unreal.Material):
            error("{} exists but is a {}, not a Material; delete it and re-run".format(path, type(mat).__name__))
            return None
        MEL.delete_all_material_expressions(mat)
        log("  rebuilding existing {}".format(path))
        return mat
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    mat = tools.create_asset(name, path_dir, unreal.Material, unreal.MaterialFactoryNew())
    if mat is None:
        error("could not create {}".format(path))
        return None
    log("  created {}".format(path))
    return mat


def build_master(ctx, name, builder, folder=WORLD_DIR):
    log("material {}".format(name))
    mat = get_or_create_material(folder, name)
    if mat is None:
        return False
    w = W(ctx, mat)
    ok = True
    try:
        builder(ctx, mat, w)
    except Exception as exc:  # noqa: BLE001
        ok = False
        error("{} graph: {}\n{}".format(name, exc, traceback.format_exc()))
    path = "{}/{}".format(folder, name)
    try:
        MEL.layout_material_expressions(mat)
    except Exception:  # noqa: BLE001 - cosmetic only
        pass
    MEL.recompile_material(mat)
    if not EAL.save_asset(path, only_if_is_dirty=False):
        error("save failed for {}".format(path))
        ok = False
    else:
        log("  saved {}{}".format(path, "" if ok else " (graph incomplete, see errors above)"))
    ctx.masters[name] = {"path": asset_obj_path(folder, name), "tex": dict(w.tex_params), "switches": set(w.switches)}
    return ok


# ----------------------------------------------------------------------------------------- MPC

def build_mpc(ctx):
    path = "{}/{}".format(WORLD_DIR, MPC_NAME)
    log("collection {}".format(path))
    mpc = None
    if EAL.does_asset_exist(path):
        mpc = EAL.load_asset(path)
        if not isinstance(mpc, unreal.MaterialParameterCollection):
            error("{} exists but is a {}; delete it and re-run".format(path, type(mpc).__name__))
            return None
    else:
        tools = unreal.AssetToolsHelpers.get_asset_tools()
        mpc = tools.create_asset(MPC_NAME, WORLD_DIR, unreal.MaterialParameterCollection,
                                 unreal.MaterialParameterCollectionFactoryNew())  # UE-API-CHECK: factory class name
        if mpc is None:
            error("could not create {}".format(path))
            return None
        log("  created {}".format(path))
    # Keep existing entries (and their ids, which compiled materials reference); add missing ones, refresh defaults.
    try:
        params = list(mpc.get_editor_property("scalar_parameters"))
        by_name = {}
        for p in params:
            by_name[str(p.get_editor_property("parameter_name"))] = p
        changed = False
        for pname, default in MPC_PARAMS:
            p = by_name.get(pname)
            if p is None:
                p = unreal.CollectionScalarParameter()  # UE-API-CHECK: struct ctor creates a fresh parameter Id
                p.set_editor_property("parameter_name", pname)
                p.set_editor_property("default_value", float(default))
                params.append(p)
                changed = True
            elif abs(float(p.get_editor_property("default_value")) - default) > 1e-6:
                p.set_editor_property("default_value", float(default))
                changed = True
        if changed:
            mpc.set_editor_property("scalar_parameters", params)
        have = set(str(p.get_editor_property("parameter_name")) for p in mpc.get_editor_property("scalar_parameters"))
        lacking = [n for n, _ in MPC_PARAMS if n not in have]
    except Exception as exc:  # noqa: BLE001
        error("{}: could not edit scalar_parameters ({}); materials use constant MPC defaults".format(path, exc))
        return None
    if lacking:
        error("{}: parameters {} missing after edit; materials use constant MPC defaults".format(path, lacking))
        return None
    if not EAL.save_asset(path, only_if_is_dirty=False):
        error("save failed for {}".format(path))
    else:
        log("  saved {} ({})".format(path, ", ".join("{}={}".format(n, d) for n, d in MPC_PARAMS)))
    return mpc


# ----------------------------------------------------------------------------------------- HLSL

# --- M_Apex_Road ------------------------------------------------------------------------------------------
ROAD_MASKS_HLSL = r"""
// UV0.x = lateral metres from the left road edge, UV0.y = metres along the track.
// Width: UV1.x (normalised lateral, if the track ever writes it), else vertex colour R (0..1 across, exact near
// the right edge), else vertex colour G (= width / 40 m), else the RoadWidth parameter.
float u = UV0.x;
float v = UV0.y;
float w = RoadWidth;
if (UV1.x > 0.05) { w = u / UV1.x; }
else if (VC.r > 0.25) { w = u / VC.r; }
else if (VC.g > 0.05) { w = VC.g * 40.0; }
w = max(w, 2.0 * EdgeInset + 1.0);

float aa  = max(fwidth(u), 0.002) * 1.5;
float aav = max(fwidth(v), 0.002) * 1.5;
float hw  = 0.5 * LineWidth;

float edgeL = 1.0 - smoothstep(hw - aa, hw + aa, abs(u - EdgeInset));
float edgeR = 1.0 - smoothstep(hw - aa, hw + aa, abs(u - (w - EdgeInset)));

float k = floor(u / LaneWidth + 0.5);
float laneU = k * LaneWidth;
float laneValid = step(0.5, k) * step(laneU, w - 0.6 * LaneWidth);
float lane = 1.0 - smoothstep(hw - aa, hw + aa, abs(u - laneU));
float period = max(DashLength + DashGap, 0.01);
float pv = frac(v / period) * period;
float dash = smoothstep(0.0, aav, pv) * (1.0 - smoothstep(DashLength - aav, DashLength, pv));
float paint = saturate(max(max(edgeL, edgeR), lane * laneValid * dash));

float gw = max(GlowWidth, 0.01);
float gl = saturate(1.0 - u / gw);
float gr = saturate(1.0 - (w - u) / gw);
float glow = saturate(gl * gl + gr * gr);

// Procedural wet patches: only used when T_RoadPuddles_M is not imported.
float n1 = sin(u * 0.83 + sin(v * 0.071) * 2.3) * sin(v * 0.157 + sin(u * 0.29 + v * 0.013) * 3.1);
float n2 = sin(v * 0.61 + u * 1.7) * sin(v * 0.23 - u * 0.4);
float n = (n1 * 0.8 + n2 * 0.2) * 0.5 + 0.5;
float wet = smoothstep(0.52, 0.8, n);

return float3(paint, glow, wet);
"""

ROAD_GLOW_HLSL = "return GlowColor * (Strength * M.y) + LineColor * (LineEmissive * M.x);"

# Off branch (textured asphalt, track_kit notes): puddle m = mask * PuddleAmount * Wetness.
ROAD_M_HLSL = "return saturate(lerp(M.z, PM.r, HasTex) * PuddleAmount * Wet);"
ROAD_BASE_HLSL = r"""
float3 tint = clamp(Color / max(ColorReference, 1e-4), 0.0, 4.0);
float3 asphalt = BC.rgb * tint * (1.0 - 0.10 * Pud);
return lerp(asphalt, LineColor, M.x);
"""
ROAD_ROUGH_HLSL = r"""
float r = ORM.g * (Roughness / max(RoughnessReference, 1e-3));
r *= (1.0 - 0.45 * Pud);
return saturate(lerp(r, 0.6, M.x));
"""
ROAD_NORMAL_HLSL = "return normalize(lerp(N.xyz, float3(0.0, 0.0, 1.0), saturate(0.6 * Pud)));"

# On branch (road_detail ribbon, environment/road_detail MANIFEST "(B) Road ribbon texture set" + ribbon.json).
# Track road: U = metres along / RibbonTileMetres (10 m; AApexTrack's ApexRoadDecals fits it so the main loop holds a
# whole number of 40 m wet-mask tiles and the start-line seam disappears), V = vertex colour R (0 left .. 1 right edge).
# Mode 1 (RibbonUVMode, the SM_RoadRibbon_Sample* tiles via MI_W_Road_Ribbon): the mesh UVs already follow the contract.
# The ribbon variant (Neon / 4-lane / Clean / 2-lane / 2-lane clean) is picked per road at runtime by swapping the
# Ribbon* texture parameters on the track's MIDs (ApexRoadDecals.cpp), so one master serves every variant.
RIBBON_UV_HLSL = r"""
float2 track = float2(UV0.y / max(Tile, 1.0), VC.r);
float2 uv = lerp(track, UV0, saturate(Mode));
return float2(uv.x, clamp(uv.y, 0.002, 0.998));
"""
RIBBON_WETUV_HLSL = "return float2(RUV.x * 0.25 + Seed, RUV.y);"
# Detail normal: ~1 m tiles (10 per ribbon tile along, metres across; sample tiles: U*10, V*19). Along the road it follows
# the ribbon U, not raw UV0.y, so it repeats with the ribbon and survives the track mesh rebasing UV0.y per chunk
# (ApexRoadDecals::RibbonUVPeriodCm: 16-bit procedural-mesh UVs cannot hold kilometres).
RIBBON_DETAILUV_HLSL = "return lerp(float2(RUV.x * 10.0, UV0.x), float2(UV0.x * 10.0, UV0.y * 19.0), saturate(Mode));"
# Procedural paint (Clean variants only: RibbonPaint = 1 draws the 4-lane layout of ribbon.json in V space, 2 the
# 2-lane layout, so it lines up with the painted variants) and a dust film (DustAmount, day tracks). Returns (paint, dust, 0).
RIBBON_PAINT_HLSL = r"""
float u = RUV.x;
float v = RUV.y;
float paint = 0.0;
if (Paint > 0.5)
{
    float fv = max(fwidth(v), 1e-5);
    float fu = max(fwidth(u), 1e-5);
    if (Paint > 1.5)
    {
        // Two-lane layout (ribbon.json Ribbon2L, 11 m): solid edge lines at 1.65 / 9.35 m, solid double centre line
        // at 5.38 / 5.62 m.
        float ew2 = 0.10 / 11.0;
        float cw2 = 0.06 / 11.0;
        float edge2 = max(1.0 - smoothstep(ew2 - fv, ew2 + fv, abs(v - 0.15)),
                          1.0 - smoothstep(ew2 - fv, ew2 + fv, abs(v - 0.85)));
        float centre2 = max(1.0 - smoothstep(cw2 - fv, cw2 + fv, abs(v - 0.48909)),
                            1.0 - smoothstep(cw2 - fv, cw2 + fv, abs(v - 0.51091)));
        paint = max(edge2, centre2);
    }
    else
    {
        float ew = 0.10 / 19.0;
        float lw = 0.075 / 19.0;
        float edge = max(1.0 - smoothstep(ew - fv, ew + fv, abs(v - 0.08684)),
                         1.0 - smoothstep(ew - fv, ew + fv, abs(v - 0.91316)));
        float lane = max(max(1.0 - smoothstep(lw - fv, lw + fv, abs(v - 0.28947)),
                             1.0 - smoothstep(lw - fv, lw + fv, abs(v - 0.5))),
                         1.0 - smoothstep(lw - fv, lw + fv, abs(v - 0.71053)));
        float t = frac(u);
        float dash = smoothstep(0.10 - fu, 0.10 + fu, t) * (1.0 - smoothstep(0.50 - fu, 0.50 + fu, t));
        paint = max(edge, lane * dash);
    }
    // Sun-worn paint: two octaves of cell noise in metres, breaking the lines up where Wear > 0.
    float2 m = float2(u * 10.0, UV0.x);
    float n1 = frac(sin(dot(floor(m * float2(2.0, 12.0)), float2(12.9898, 78.233))) * 43758.5453);
    float n2 = frac(sin(dot(floor(m * float2(7.0, 31.0)), float2(39.3468, 11.135))) * 24634.6345);
    paint *= lerp(1.0, saturate(0.35 + 0.9 * n1) * saturate(0.55 + 0.7 * n2), saturate(Wear));
}
float dust = 0.0;
if (Dust > 0.001)
{
    // Heavier on the shoulders and curbs, lighter in the lanes, in soft low-frequency drifts.
    float edge = 1.0 - smoothstep(0.02, 0.14, min(v, 1.0 - v));
    // World metres (continuous whatever the mesh does to UV0.y), lateral metres for the across-road wobble.
    float s = dot(WP.xy, float2(0.0071, 0.0071));
    float a = s * 0.031 + sin(UV0.x * 0.37 + s * 0.011) * 1.7;
    float drift = 0.5 + 0.5 * sin(a) * sin(s * 0.0073 + UV0.x * 0.21 + 1.3);
    dust = saturate(Dust * (0.25 + 0.75 * edge) * (0.45 + 0.75 * drift));
}
return float3(paint, dust, 0.0);
"""
# Water on the road (T_Road_WaterField, scripts/bake_road_water.py). R is a percentile rank of how low the spot lies, so the
# rain level is a threshold on it and the distance above the threshold is depth: damp asphalt, a film between the stones,
# then standing water, with no edge anywhere. The threshold is roughened by the shoreline noise and by the stones themselves.
# Returns (standing water 0..1, damp 0..1, mottling 0..1, overall wetness 0..1). Dry = vertex alpha (0 under the bay).
RIBBON_WATER_HLSL = r"""
float w = saturate(Wet * PuddleAmount) * saturate(Dry);
float cov = max(Coverage * w * (1.0 + 0.9 * Rain), 1e-3);
float x = (WF.r - (1.0 - cov)) / cov;
float near = saturate(1.0 - length(Cam - WP) / 4500.0);
float stone = saturate(dot(BC.rgb, float3(9.0, 9.0, 9.0)));
float rough = ((WF.g - 0.5) * 0.55 + (0.5 - stone) * 0.45) * near;
float d = x + rough * saturate(1.0 - 1.4 * x) * step(-0.6, x);
float water = smoothstep(-0.12, 0.85, d) * step(0.01, w);
float damp = smoothstep(1.0 - 4.5 * cov, 1.0 - 0.9 * cov, WF.r + (WF.g - 0.5) * 0.08);
return float4(water, damp, WF.b, w);
"""
RIBBON_BASE_HLSL = r"""
// Up to 7x: the ribbon texture averages ~0.02 linear. The old cap of 4 swallowed every brighter Solar Canyon RoadColor.
float3 tint = clamp(Color / max(ColorReference, 1e-4), 0.0, 7.0);
float3 c = BC.rgb * tint;
// Aggregate (T_Road_Aggregate, 1 m a tile): stones of 6 to 14 mm, each its own grey, in dark mortar. Further out they shrink below
// a pixel and the mips average them to nothing, so there is no fade to tune and nothing to shimmer.
float grain = clamp((D.b * 2.0 - 1.0) * GrainStrength, -0.6, 1.0);
c *= 1.0 + grain;
c = lerp(c, LineColor * (1.0 + 0.35 * grain), P.x);
c = lerp(c, DustColor, P.y);
// Water fills the pores: wet asphalt is darker, standing water a little more. Worn stretches dry first.
c *= lerp(1.0, lerp(0.92, 0.66, saturate(W.y * 0.8 + 0.35 * (1.0 - W.z))), W.w);
// Water stands between the stones first: the pores go black, the tops stay grey.
c *= 1.0 - 0.45 * W.w * (1.0 - smoothstep(0.15, 0.42, D.a));
// Looking down into a puddle you see the wet stones through it, not a black hole.
float3 toCam = Cam - WP;
float down = smoothstep(0.12, 0.38, abs(toCam.z) / max(length(toCam), 1.0));
c *= lerp(1.0, lerp(0.7, 0.92, down), W.x);
c = lerp(c, 0.07 * (1.0 + 0.5 * grain), K.x);
return c * (1.0 - 0.94 * max(K.y, K.z));
"""
# Raised road (vertex blue = 1): the deck comes in 40 m spans. A steel finger joint every span, and a slot drain with bars along
# both kerbs. Returns (steel, gap, drain).
RIBBON_DECK_HLSL = r"""
if (Deck < 0.02) { return float3(0.0, 0.0, 0.0); }
float per = Tile * 4.0;
float aa = max(fwidth(UV0.y), 1e-4);
float d = (frac(UV0.y / per + 0.5) - 0.5) * per;
float finger = (abs(frac(UV0.x * 5.0) - 0.5) * 2.0 - 0.5) * 0.07;
float gap = (1.0 - smoothstep(0.011, 0.011 + aa, abs(d + finger))) * saturate(0.022 / aa);
float steel = (1.0 - smoothstep(0.15, 0.15 + aa, abs(d))) * saturate(0.30 / aa);
float w = VC.g * 40.0;
float e = min(UV0.x, w - UV0.x) - 0.075 * w;               // just outside the solid edge line
float ax = max(fwidth(UV0.x), 1e-4);
float slot = (1.0 - smoothstep(0.05, 0.05 + ax, abs(e + 0.32))) * saturate(0.10 / ax);
float bars = lerp(smoothstep(0.30, 0.42, abs(frac(UV0.y * 14.0) - 0.5) * 2.0), 0.6, saturate(aa * 14.0));
return saturate(float3(steel, gap, slot * bars) * Deck);
"""
# Roughness of the wet road. The film never gets glossy (FilmRoughness): a glossy film over stones turns every lamp into a
# field of white sparks. The long reflections come from RIBBON_STREET, the mirror from the standing water.
RIBBON_ROUGH_HLSL = r"""
float r = ORM.g * (Roughness / max(RoughnessReference, 1e-3));
r = lerp(r, 0.6, P.x);
r = lerp(r, 0.92, P.y);
float film = W.w * lerp(0.55, 1.0, W.y);
r = lerp(r, min(r, FilmRoughness * lerp(1.15, 0.85, W.y) * lerp(0.9, 1.15, W.z)), saturate(film * 1.4));
// From above (intro and orbit cameras) a mirror-smooth puddle has only black sky to show and reads as a hole in the lit
// asphalt, so it takes the light of its surroundings like the film does. From the chase camera that starts some 8 m away.
float3 toCam = Cam - WP;
float down = smoothstep(0.12, 0.38, abs(toCam.z) / max(length(toCam), 1.0));
r = lerp(r, lerp(PuddleRoughness, FilmRoughness * 0.9, down), W.x);
r = lerp(clamp(r, 0.03, 1.0), 0.42, K.x);
// The film lies smooth between the stones and thin over their tops.
r = lerp(r, r * lerp(0.80, 1.12, smoothstep(0.10, 0.45, D.a)), W.w * (1.0 - W.x));
// Specular anti-aliasing (Kaplanyan / Tokuyoshi): stones smaller than a pixel widen the highlight instead of flashing on
// and off as white specks under the street lights. Flat water has no normal variance and stays a mirror.
float3 nx = ddx(NOut);
float3 ny = ddy(NOut);
float a = r * r;
float a2 = a * a + min(SpecularAA * (dot(nx, nx) + dot(ny, ny)), 0.16);
return clamp(pow(a2, 0.25), 0.03, 1.0);
"""
# Specular aliasing ("barcode" streaks): at a low camera the road is seen almost edge-on, anisotropic filtering averages
# the 1 m detail normal along the road and keeps its across-road variation, and every ridge facing the sun / neon lights
# up as a bright stripe. The detail normal therefore fades with distance AND with grazing angle (Vz = sine of the view
# elevation above the road: ~0.1 at 10 m from a 1 m camera), and the ribbon's own normal is flattened toward grazing.
# Wet: the film levels the stones, standing water hides them and carries a slight wind ripple.
RIBBON_NORMAL_HLSL = r"""
float3 toCam = Cam - WP;
float dist = length(toCam);
float vz = abs(toCam.z) / max(dist, 1.0);
float graze = saturate((vz - 0.06) * 5.0);
float fade = saturate(1.0 - dist / max(DetailFade, 1.0)) * HasDetail * graze;
float3 n = N.xyz;
n.xy *= lerp(0.45, 1.0, graze) * RibbonStrength;         // its own bumps are 5 cm across: fist-sized stones at the bumper
// The stones that stand out of the water keep their shape, the pores between them are level with it.
float proud = lerp(1.0, smoothstep(0.12, 0.40, D.a), 0.8 * W.w);
// The sheet runs along the road in x; the road's tangents are its right-hand side and straight back.
n.xy += float2(D.g * 2.0 - 1.0, 1.0 - D.r * 2.0) * (DetailStrength * fade * proud);
n.xy *= 1.0 - 0.45 * W.w * lerp(0.6, 1.0, W.y);
n.xy *= (1.0 - 0.96 * W.x) * (1.0 - 0.5 * P.y) * (1.0 - 0.8 * K.x);
float2 q = WP.xy * 0.01;
float2 rip = float2(cos(q.x * 9.1 + q.y * 4.3 + Time * 2.3) + 0.6 * cos(q.x * 3.7 - q.y * 14.9 - Time * 3.1),
                    cos(q.y * 10.7 - q.x * 5.1 + Time * 2.7) + 0.6 * cos(q.y * 5.3 + q.x * 13.1 + Time * 2.0));
n.xy += rip * (0.006 * W.x * saturate(1.0 - dist / 3000.0));
n.xy += R.xy * (RippleStrength * Rain * W.x * HasRipple);
return normalize(n);
"""
# What the wet road reflects of the street. AApexTrack::BakeStreetLight draws every lamp, sign and shopfront of the lap into
# two small textures: U = metres along the lap, V = 4 banks (kerb plane left / right, building plane left / right) of 32
# rows, height above the road = 40 m x (row / 32)^2. The reflected view ray meets those planes in closed form, so a pixel
# costs a few lookups, has parallax, and needs no ray march, no history and no noise. Street is sharp (puddles); StreetSoft
# is smeared up and down the way a rough film smears it, which draws the long streaks. Cars are boxes that block the street
# and carry their own tail lamps.
ROAD_STREET_HLSL = r"""
if (Gain <= 0.001 || W.w <= 0.01) { return float3(0.0, 0.0, 0.0); }
struct FStreet
{
    float Row(float h, float bank, float lod)
    {
        float p = 0.5 * exp2(lod);
        return (bank * 32.0 + clamp(sqrt(saturate(h / 40.0)) * 32.0, p, 32.0 - p)) / 128.0;
    }
} F;
float3 T0 = Parameters.TangentToWorld[0];
float3 T1 = Parameters.TangentToWorld[1];
float3 Up = Parameters.TangentToWorld[2];
float3 Fwd = cross(T0, Up);
float3 toP = WP - Cam;
float dist = length(toP);
float3 I = toP / max(dist, 1.0);
float ndv = saturate(-dot(I, Up));
float widthM = VC.g * 40.0;
float lat = UV0.x - 0.5 * widthM;
float s0 = UV1.y * Tile * 4.0 + UV0.y;
float3 sum = 0.0;
float occ = 1.0;
float3 tail = 0.0;

// Film: the stones tip the reflection up and down a little; sideways it hardly moves. The road itself is not flat either: hollows
// a hand to half a metre across (the water field's shoreline noise) tear the streak into dashes and fray its edges.
float dent = Dent - 0.5;
float3 Rf = reflect(I, normalize(Up + (T0 * (N.x * 0.10 + dent * 0.022) + T1 * (N.y * 0.30 + dent * 0.050))));
float mirror = 1.0 - 0.75 * smoothstep(0.12, 0.38, ndv);   // see RIBBON_ROUGH_HLSL: no black holes from above
float3 Rm = W.x > 0.02 ? reflect(I, normalize(Up + (T0 * N.x + T1 * N.y))) : Rf;

[loop] for (int k = 0; k < 2; ++k)
{
    float wt = k == 0 ? 1.0 - W.x * (0.32 + 0.33 * mirror) : W.x * mirror;   // a streak carries on, dimmer, across a puddle instead of stopping at a black hole
    if (wt < 0.02) { continue; }
    float3 R = k == 0 ? Rf : Rm;
    float rl = dot(R, T0), rf = dot(R, Fwd), ru = max(dot(R, Up), 0.012);
    float inv = 1.0 / max(abs(rl), 0.02);
    float side = rl > 0.0 ? 1.0 : 0.0;
    float toWall = 0.5 * widthM - (side > 0.5 ? lat : -lat);
    float tA = max(toWall + 0.3, 0.05) * inv;
    float tB = (toWall + 8.0) * inv;
    float hA = ru * tA, hB = ru * tB;
    float3 e;
    if (k == 0)
    {
        float lA = clamp(log2(max(tA * inv * 0.05 / 1.37, 1.0)), 0.0, 3.0);
        float lB = clamp(log2(max(tB * inv * 0.05 / 1.37, 1.0)), 0.0, 3.0);
        e = Texture2DSampleLevel(StreetSoft, StreetSoftSampler, float2((s0 + rf * tA) / Lap, F.Row(hA, side, lA)), lA).rgb * exp(-tA / 110.0);
        e += Texture2DSampleLevel(StreetSoft, StreetSoftSampler, float2((s0 + rf * tB) / Lap, F.Row(hB, side + 2.0, lB)), lB).rgb
            * (exp(-tB / 110.0) * smoothstep(0.2, 2.0, hA));
        // Toe: between two streaks a wet street is black, not a pastel haze.
        float pk = max(e.r, max(e.g, e.b));
        e *= 1.15 * pk / (pk + Toe);
        float f = 1.0 - ndv;
        // The water between the stones carries the streak, their tops break it: fine grain up close, an even tone further out.
        e *= FilmGain * (0.05 + 0.95 * f * f * f) * lerp(0.7, 1.15, W.y) * lerp(1.15, 0.8, W.z) * lerp(1.65, 0.30, smoothstep(0.12, 0.50, D.a)) * clamp(1.0 + 1.15 * dent, 0.4, 1.6);
    }
    else
    {
        float lA = clamp(log2(max(tA * inv * 0.012 / 0.7, 1.0)), 0.0, 3.0);
        float lB = clamp(log2(max(tB * inv * 0.012 / 0.7, 1.0)), 0.0, 3.0);
        e = Texture2DSampleLevel(Street, StreetSampler, float2((s0 + rf * tA) / Lap, F.Row(hA, side, lA)), lA).rgb * exp(-tA / 160.0);
        e += Texture2DSampleLevel(Street, StreetSampler, float2((s0 + rf * tB) / Lap, F.Row(hB, side + 2.0, lB)), lB).rgb
            * (exp(-tB / 160.0) * smoothstep(0.9, 1.3, hA));
        // City glow where the ray finds nothing: hazy air over a lit city, brightest just above the roofs. Never black.
        // The glow is the street's own: strong between the shopfronts, faint out on the expressway.
        float3 near = Texture2DSampleLevel(StreetSoft, StreetSoftSampler, float2(s0 / Lap, F.Row(5.0, side + 2.0, 3.0)), 3.0).rgb;
        e += (GlowColor + 0.25 * near) * (0.35 + 0.65 * exp(-ru * 3.0));
        float f = 1.0 - ndv;
        float f2 = f * f;
        e *= MirrorGain * (0.11 + 0.89 * f2 * f2 * f);
    }
    // Cars: slab test in the car's frame, softened by the distance the reflection travels.
    float2 rd = R.xy;
    float o = 1.0;
    float3 tl = 0.0;
    float blur = k == 0 ? 1.0 : 0.25;
    float TailBreak = lerp(0.55, 1.35, saturate(W.y * 0.6 + 0.5 * (1.0 - W.z))) * (1.0 + 1.6 * N.y) * clamp(1.0 + 1.0 * dent, 0.4, 1.6);   // patches and stones break it up
#define APEX_CAR(A, B) { \
        float2 q = (WP.xy - A.xy) * 0.01; \
        if (dot(q, q) < 1600.0) { \
            float2 pc = float2(dot(q, B.xy), dot(q, float2(-B.y, B.x))); \
            float2 dc = float2(dot(rd, B.xy), dot(rd, float2(-B.y, B.x))); \
            float2 iv = 1.0 / float2(abs(dc.x) < 1e-3 ? 1e-3 : dc.x, abs(dc.y) < 1e-3 ? 1e-3 : dc.y); \
            float2 ta = (float2(-2.2, -0.92) - pc) * iv, tb = (float2(2.2, 0.92) - pc) * iv; \
            float2 tn = min(ta, tb), tf = max(ta, tb); \
            float te = max(max(tn.x, tn.y), 0.0), tx = min(tf.x, tf.y); \
            float h = ru * te, sb = (0.1 + 0.05 * te) * blur; \
            o *= 1.0 - A.z * smoothstep(-sb, 0.4 + sb, tx - te) * smoothstep(1.9 + 2.0 * sb, 0.6, h); \
            if (dc.x > 0.0 && pc.x < -2.0) { \
                float yy = max(abs(abs(pc.y + dc.y * tn.x + N.x * 0.5 * blur) - 0.60) - 0.10, 0.0); \
                float hh = ru * tn.x - 0.74; \
                float sy = 0.10 + (0.10 + 0.022 * tn.x) * blur; \
                float sh = hh < 0.0 ? 0.12 + 0.55 * blur : 0.10 + (0.16 + 0.10 * tn.x) * blur; \
                tl += (A.z * B.z) * exp(-yy * yy / (sy * sy) - hh * hh / (sh * sh)) / (1.0 + 0.06 * tn.x) * (k == 0 ? 0.42 * TailBreak : 0.7); \
            } \
        } }
    APEX_CAR(CA0, CB0) APEX_CAR(CA1, CB1) APEX_CAR(CA2, CB2) APEX_CAR(CA3, CB3)
    APEX_CAR(CA4, CB4) APEX_CAR(CA5, CB5) APEX_CAR(CA6, CB6) APEX_CAR(CA7, CB7)
#undef APEX_CAR
    float fr = 1.0 - ndv;
    sum += (e * o + TailColor * tl * (0.06 + 0.94 * fr * fr * fr)) * wt;
}
return sum * (Gain * W.w * saturate(1.0 - 0.6 * P.x));
"""
# Neon curb (RibbonNeon E/M): E x strength, a chase along the curb from M.g, a kick on the MPC NeonPulse beat.
RIBBON_EMIS_HLSL = r"""
float chase = frac(M.g - Time * ChaseSpeed);
float k = lerp(1.0, 0.45 + 0.55 * chase * chase, saturate(ChaseAmount));
float3 neon = E.rgb * (NeonStrength * k * (1.0 + 0.5 * Pulse));
return neon + LineColor * (LineEmissive * P.x) + Street;
"""
RIPPLE_UV_HLSL = "return WP.xy / 100.0 + float2(0.0, Time * 0.35);"

# --- M_Apex_Surface ---------------------------------------------------------------------------------------
SURF_UV_HLSL = "return UV * Scale;"
SURF_EUV_HLSL = "return UV + Time * float2(PanU, PanV);"
SURF_WET_HLSL = r"""
// Rain sits on surfaces that face up; walls keep a quarter of it.
float up = lerp(0.25, 1.0, saturate(Nws.z));
return saturate(Wet * up);
"""
SURF_BASE_HLSL = r"""
float3 t = float3(I0, I1, I2);
float3 c = Color * BC.rgb;
// TintReplace = 1 (traffic paint): custom data is the final colour; untouched default data keeps Color.
float unset = (t.x > 0.999 && t.y > 0.999 && t.z > 0.999) ? 1.0 : 0.0;
float3 tinted = lerp(c * t, BC.rgb * t, TintReplace);
return lerp(tinted, c, unset) * lerp(1.0, 0.8, Wet);
"""
SURF_ROUGH_HLSL = "return saturate(ORM.g * Roughness * lerp(1.0, 0.35, Wet));"
SURF_METAL_HLSL = "return saturate(ORM.b + Metallic);"
SURF_AO_HLSL = "return ORM.r;"
SURF_NORMAL_HLSL = "return normalize(lerp(N.xyz, float3(0.0, 0.0, 1.0), 0.5 * Wet));"
SURF_EMIS_HLSL = "return EmissiveColor * EmissiveStrength * I3 * lerp(ET.rgb, BC.rgb, EmissiveFromBase) * EM.r;"
SURF_MASK_HLSL = "return BC.a * Opacity - AlphaClip + 0.5;"
SURF_WIND_HLSL = r"""
float ph = dot(WP.xy, float2(0.013, 0.017));
float s = sin(Time * 1.7 + ph) + 0.5 * sin(Time * 3.1 + ph * 1.7);
return float3(s * WindAmp * Wind, s * WindAmp * Wind * 0.6, 0.0);
"""

# --- M_Apex_Neon ------------------------------------------------------------------------------------------
NEON_HLSL = r"""
float3 t = float3(I0, I1, I2);
float3 e = Color * Strength * t * I3 * ET.rgb * EM.r;
float ph = Phase + BlinkOffset;
float blink = 1.0;
if (BlinkHz > 0.0) { blink = (frac(Time * BlinkHz + ph) < BlinkDuty) ? 1.0 : BlinkLow; }
float pulse = 1.0;
if (PulseHz > 0.0) { pulse = lerp(PulseMin, 1.0, 0.5 + 0.5 * sin(6.2831853 * (Time * PulseHz + ph))); }
// Flicker only on the instances whose random is in the top FlickerChance (non-instanced meshes read 0: steady).
float fl = 1.0;
if (Rnd > 1.0 - FlickerChance)
{
	float tt = floor(Time * 13.0 + Rnd * 97.0);
	float h = frac(sin(tt * 12.9898 + Rnd * 78.233) * 43758.5453);
	fl = (h < 0.3) ? 0.12 : 1.0;
}
e *= blink * pulse * fl * (1.0 + NeonResponse * NeonPulse);
// Pieces that lie flat on a road or deck (arrows, dashes, studs) are markings, not tubes: worn, pale and a fraction as bright.
float lying = saturate((Nws.z - 0.96) * 60.0) * step(FlatDim, 0.99);
if (lying > 0.0)
{
	float2 q = WP.xy * 0.09;
	float scuff = 0.5 + 0.5 * sin(q.x * 1.7 + 2.1 * sin(q.y * 1.3)) * sin(q.y * 2.3 + 1.7 * sin(q.x * 0.7));
	scuff *= 0.65 + 0.35 * sin(WP.x * 0.41 + 1.3 * sin(WP.y * 0.29)) * sin(WP.y * 0.53);
	e = lerp(e, lerp(dot(e, float3(0.3, 0.5, 0.2)).xxx, e, 0.4) * FlatDim * lerp(0.45, 1.0, scuff), lying);
}
return e;
"""

# --- M_Apex_ScreenAnim ------------------------------------------------------------------------------------
SCREEN_UV_HLSL = "return UV + float2(frac(Time * PanU), 0.0);"
SCREEN_HLSL = r"""
// Up to three ads, each held for Period seconds, then wiped off by the next one: the wall is never dark in between.
float n = clamp(floor(NumTex + 0.5), 1.0, 3.0);
float per = max(Period, 0.1);
float cyc = Time / per + (Phase + Rnd) * n;
float idx = fmod(floor(cyc), n);
float nxt = fmod(idx + 1.0, n);
float f = frac(cyc);
float3 now = (idx < 0.5) ? A.rgb : ((idx < 1.5) ? B.rgb : C.rgb);
float3 then = (nxt < 0.5) ? A.rgb : ((nxt < 1.5) ? B.rgb : C.rgb);
float edge = (f - 0.94) / 0.06 * 1.2 - 0.1;            // slanted, 8 % soft
float wipe = (n < 1.5) ? 0.0 : smoothstep(0.0, 0.08, edge - frac(UV.x) * 0.9 - frac(UV.y) * 0.1);
float3 c = lerp(now, then, wipe) * (1.0 + 0.8 * wipe * (1.0 - wipe));
float scan = 1.0 - ScanAmount * (0.5 + 0.5 * sin(UV.y * ScanCount * 6.2831853));
return c * scan * Strength * float3(I0, I1, I2) * I3;
"""
# The wall behind the picture, as the sun and the sky see it: dark grey LED cabinets 96 cm square with open joints, each hung a
# hair out of plane. Shared by M_Apex_ScreenAnim and M_Apex_KitScreen.
SCREEN_CAB_HLSL = r"""
float2 along = normalize(float2(-Nws.y, Nws.x) + 1e-5);
float2 p = float2(dot(WP.xy, along), WP.z) / 96.0;
float2 c = floor(p);
float2 q = abs(frac(p) - 0.5);
float fp = max(length(ddx(p)), length(ddy(p)));
float seam = saturate((max(q.x, q.y) - (0.5 - 0.012 - fp * 0.5)) / max(fp, 0.004)) * saturate(1.0 - fp * 2.5);
float h = frac(sin(dot(c, float2(12.9898, 78.233))) * 43758.5453);
return float2(seam, h);
"""

# --- M_Apex_Holo ------------------------------------------------------------------------------------------
HOLO_UV_HLSL = "return UV + frac(Time * float2(PanU, PanV));"
HOLO_HLSL = r"""
float tt = floor(Time * FlickerRate + Rnd * 31.0);
float h = frac(sin(tt * 91.7 + Rnd * 13.1) * 43758.5453);
float fl = lerp(1.0, (h < 0.2) ? 0.35 : 1.0, FlickerAmount);
float scan = 1.0 - ScanAmount * (0.5 + 0.5 * sin(UV.y * ScanCount * 6.2831853 - Time * 4.0));
float band = lerp(1.0, 0.55 + 0.45 * sin((UV.x - Time * PanU) * 6.2831853 * Bands), ProcBand);
float3 t = float3(I0, I1, I2);
return Color * Strength * T.rgb * T.a * t * I3 * fl * scan * band;
"""

# --- M_Apex_BldWindows ------------------------------------------------------------------------------------
WIN_UV_HLSL = r"""
// Variant = whole-floor offset as k/16 (city generator) or as an integer k.
float vo = (Var >= 1.0) ? Var / 16.0 : Var;
return UV + float2(0.0, vo);
"""
WIN_BASE_HLSL = "return BC.rgb * Color;"
WIN_ROUGH_HLSL = "return saturate(ORM.g * Roughness);"
WIN_EMIS_HLSL = r"""
// Atlas = 16 bays across U and 16 floors along V. Keep a lit window when its cell hash is under LitFraction/0.33
// (the atlas is ~33 % lit); above 0.33 a few dark rooms get a faint warm light so busy districts read fuller.
float2 cell = floor(UVo * 16.0);
float h = frac(sin(dot(cell, float2(12.9898, 78.233)) + Rnd * 437.585) * 43758.5453);
float keep = step(h, saturate(LitFraction / 0.33));
float lum = dot(E.rgb, float3(0.3, 0.59, 0.11));
float h2 = frac(h * 7.31 + 0.17);
float extra = (1.0 - step(0.02, lum)) * step(h2, saturate(LitFraction - 0.33) * 0.6);
float3 e = E.rgb * keep + extra * WarmLight * 0.08;
return e * float3(I0, I1, I2) * Strength * I3;
"""

# --- M_Apex_Skyline ---------------------------------------------------------------------------------------
SKYLINE_HLSL = r"""
float3 c = (BC.rgb * K + E.rgb * K2) * Color;
return lerp(c, HazeColor * dot(c, float3(0.3, 0.59, 0.11)) + HazeColor * 0.02, saturate(HazeAmount));
"""
SKYLINE_MASK_HLSL = "return BC.a;"

# --- M_Apex_SkyDome ---------------------------------------------------------------------------------------
SKY_HLSL = r"""
// Night over a port. The painted dome (violet, magenta rim) is only the source of structure: its stars and its cloud banks. The
// colour is laid down here: blue-black overhead, a cool grey-blue shoulder, and the city's own sodium light caught in the haze
// close to the roofs, stronger over some districts than others.
float3 d = normalize(-CamVec);
float z = saturate(d.z);
float az = atan2(d.y, d.x);
float district = 0.55 + 0.25 * sin(az * 2.0 + 0.9) + 0.2 * sin(az * 5.0 - 1.3);
float3 c = lerp(Shoulder, ZenithColor, smoothstep(0.02, 0.5, z));
c += Sodium * (exp(-z * 11.0) + 0.22 * exp(-z * 3.2)) * district;
// Cloud banks: where the painting is redder than its own gradient. Lit from below, so warm low down and grey higher up.
float bank = saturate((T.r - T.b * 0.55 - 0.006) * 16.0) * smoothstep(0.03, 0.12, z);
c += lerp(Sodium * 1.1, float3(0.010, 0.011, 0.014), smoothstep(0.05, 0.35, z)) * bank * 0.5;
// The few stars that make it through city haze.
float l = dot(T.rgb, float3(0.3, 0.59, 0.11));
c += float3(0.8, 0.88, 1.0) * saturate(l - 0.09) * 0.55 * smoothstep(0.18, 0.6, z);
return c * Strength * Color;
"""
SKY_FALLBACK_HLSL = r"""
// No sky texture: dark violet zenith, magenta city glow at the horizon, dark sea below.
float3 d = normalize(-CamVec);
float z = d.z;
float3 zen = float3(0.004, 0.003, 0.012);
float3 hor = float3(0.12, 0.02, 0.10);
float3 c = lerp(hor, zen, saturate(z * 3.0));
c = lerp(float3(0.002, 0.002, 0.004), c, saturate(z * 20.0 + 1.0));
return c * Strength * Color;
"""

# --- M_Apex_Crowd -----------------------------------------------------------------------------------------
CROWD_UV_HLSL = r"""
// Cell i of the 8x2 flipbook: UV offset ((i % 8) / 8, -(i / 8) * 0.5). Negative Variant keeps the mesh UVs.
float i = floor(Var + 0.5);
float2 off = (Var >= 0.0) ? float2(fmod(i, 8.0) / 8.0, -floor(i / 8.0) * 0.5) : float2(0.0, 0.0);
return UV + off;
"""
CROWD_BASE_HLSL = "return BC.rgb * Color * float3(I0, I1, I2);"
CROWD_MASK_HLSL = "return BC.a;"
CROWD_WPO_HLSL = r"""
float h = frac(sin(dot(floor(WP.xy / 250.0), float2(12.9898, 78.233))) * 43758.5453);
float s = abs(sin(Time * Rate + (Phase + h) * 6.2831853));
return float3(0.0, 0.0, s * Amp * Excite);
"""

# --- M_Apex_Water -----------------------------------------------------------------------------------------
# Harbor water at night. Three wave trains in world metres, each turned and sized so that no two repeat together. A wave that is
# getting smaller than a pixel leaves the normal and goes into the roughness, which is what turns the far bay into long soft
# light columns instead of glitter. WATER_GLOW paints the city's lights when there is no mirror picture (MirrorMode 0, Low);
# WATER_MIRROR looks the reflected rays up in what AApexWaterReflection drew: 2 = the scene from the mirrored camera, 1 = a cube map.
WATER_UV_HLSL = r"""
float2 p = WP.xy * 0.01;
// Bend the lattice: a straight tile repeat shows from an expressway even with three of them on top of each other.
p += float2(sin(p.y * 0.021 + 0.7 * sin(p.x * 0.013)), sin(p.x * 0.017 + 0.9 * sin(p.y * 0.011))) * Size * 0.22;
float2 q = float2(p.x * C - p.y * Sn, p.x * Sn + p.y * C) / Size;
return q + Time * float2(Vx, Vy) / Size;
"""
WATER_NORMAL_HLSL = r"""
float dist = length(Cam - WP) * 0.01;
float graze = saturate(abs(Cam.z - WP.z) * 0.01 / max(dist, 0.1) * 8.0);
float a1 = saturate(1.0 - dist / 1800.0);
float a2 = saturate(1.0 - dist / 420.0);
float a3 = saturate(1.0 - dist / 110.0);
// Gusts: calm lanes and ruffled patches some 60 m across.
float g = 0.5 + 0.5 * sin(WP.x * 0.00083 + 2.1 * sin(WP.y * 0.00041 + Time * 0.05)) * sin(WP.y * 0.00107 + 1.7 * sin(WP.x * 0.00036));
float gust = lerp(0.55, 1.25, g);
float2 n = N1.xy * (0.34 * a1) + N2.xy * (0.62 * a2 * gust) + N3.xy * (0.70 * a3 * gust);
n *= Intensity * lerp(0.45, 1.0, graze);
n += R.xy * RippleStrength * Rain * a3;
return normalize(float3(n, 1.0));
"""
WATER_ROUGH_HLSL = r"""
float dist = length(Cam - WP) * 0.01;
return lerp(Rough, FarRough, saturate(1.0 - exp(-dist / 260.0)));
"""
WATER_MIRROR_HLSL = r"""
if (Mode > 0.5)
{
    float3 toWater = WP - Cam;
    float far = length(toWater);
    float3 In = toWater / max(far, 1.0);
    float2 ahead = normalize(In.xy + 1e-5);
    // The ripples that are still wider than a pixel bend the ray one by one; the finer ones only spread it, along the line of
    // sight mostly: that is what draws a lamp out into a column.
    float2 bend = N.xy * Ripple + (N1.xy * 0.35 + N2.xy * 0.5) * Ripple * 0.35 * saturate(1.4 - far / 120000.0);
    float spread = lerp(0.006, 0.024, saturate(1.0 - exp(-far / 30000.0))) * Spread;
    float3 sum = 0.0;
    float total = 0.0;
    [loop] for (int k = -3; k <= 3; ++k)
    {
        float t = k / 3.0;
        float g = exp(-t * t * 1.8);
        float2 slope = bend + ahead * (t * spread * 1.6) + float2(-ahead.y, ahead.x) * (frac(k * 0.618 + 0.5) - 0.5) * spread * 0.35;
        float3 Nk = normalize(float3(slope, 1.0));
        float3 Rk = reflect(In, Nk);
        Rk.z = max(Rk.z, 0.0015);
        Rk = normalize(Rk);
        float c1 = 1.0 - max(dot(-In, Nk), 0.03);
        float Fk = 0.02 + 0.98 * c1 * c1 * c1 * c1 * c1;
        float3 c;
        if (Mode > 1.5)
        {
            // A point on the mirrored ray, seen from the mirrored camera. For flat water it is the same pixel whatever Reach is.
            float3 d = WP + Rk * Reach - MirrorPos.xyz;
            float z = max(dot(d, MirrorForward.xyz), 1.0);
            float2 uv = 0.5 + 0.5 * float2(dot(d, MirrorRight.xyz), -dot(d, MirrorUp.xyz)) / z;
            // The picture is rows of MirrorPos.w (log2) lines over the view's height; a tap covers about a third of the spread.
            float lines = spread * 0.55 * length(MirrorUp.xyz) * exp2(MirrorPos.w) * 0.5;
            c = MirrorTex.SampleLevel(MirrorTexSampler, clamp(uv, 0.002, 0.998), clamp(log2(max(lines, 1.0)), 0.0, 4.0)).rgb;
        }
        else
        {
            // The cube map was taken at one spot: aim at where the ray crosses the shore, a box round the bay. (Level 0: the engine
            // draws no smaller ones for a captured cube.)
            float2 wall = (lerp(CubeMin.xy, CubeMax.xy, step(0.0, Rk.xy)) - WP.xy) / (abs(Rk.xy) < 1e-4 ? 1e-4 : Rk.xy);
            float3 q = WP - CubePos.xyz + Rk * max(min(wall.x, wall.y), 1000.0);
            c = MirrorCube.SampleLevel(MirrorCubeSampler, q, 0.0).rgb;
        }
        // Lamps and windows are smaller than a line of the picture and come out of it averaged with the dark round them: give the light back.
        if (Mode > 1.5) c *= 1.0 + 2.2 * saturate(dot(c, float3(0.3, 0.6, 0.1)) * 3.0 - 0.06);
        sum += min(c, 60.0) * Fk * g;
        total += g;
    }
    return sum / total * MirrorGain;
}
"""
WATER_GLOW_HLSL = WATER_MIRROR_HLSL + r"""
float3 v = WP - Cam;
float dist = length(v);
float3 I = v / max(dist, 1.0);
float3 Nw = normalize(float3(N.xy * 0.6, 1.0));
float3 R = reflect(I, Nw);
R.z = max(R.z, 0.004);
float2 flat = normalize(I.xy);
float az = atan2(flat.y, flat.x) * 0.1591549;
float el = saturate(-I.z);
// The two long wave trains, not faded with distance: they are what breaks a reflection up.
float2 sw = (N1.xy * 0.6 + N2.xy) * saturate(1.3 - dist / 90000.0);
float side = dot(sw, float2(-flat.y, flat.x));
float lean = -dot(sw, flat);
// Sky, down to the roofs; below them the mirrored blocks of the far shore, dark, with a warm foot where the streets are.
float bu = az * 150.0 + side * (0.5 + 3.0 * el);
float bc = floor(bu); bc -= 150.0 * floor(bc / 150.0);
float bh = frac(sin(bc * 78.233) * 43758.5453);
float roof = (0.035 + 0.16 * bh * bh) + lean * 0.10;
float sky = smoothstep(-0.012, 0.012, R.z - roof);
float3 glow = lerp(Blocks * (0.35 + 1.6 * exp(-R.z * 26.0)), Horizon * exp(-R.z * 5.0) + Zenith, sky);
// Columns of light: each lit window bank, sign or quay lamp on the far shore is one column, fixed in azimuth. The waves cut it
// into dashes (only the faces leaning toward us show it) and throw the dashes sideways, more the nearer the water is.
// Seen from above (the jump) the same light is smeared over far more water: weaker per wave, but every wave has some.
float cut = smoothstep(-0.10, 0.34, lean + 0.11) * (1.0 + 2.2 * saturate(el * 5.0 - 0.25));
float3 col = 0.0;
[loop] for (int k = 0; k < 3; ++k)
{
    float cells = k == 0 ? 760.0 : (k == 1 ? 330.0 : 96.0);
    float u = az * cells + side * (k == 0 ? 2.2 : 1.6) * (0.6 + 3.0 * el) + 0.31 * k;
    float c = floor(u);
    float f = u - c - 0.5;
    c -= cells * floor(c / cells);
    float h1 = frac(sin(c * 12.9898 + k * 7.1) * 43758.5453);
    float h2 = frac(h1 * 57.31 + 0.17);
    float h3 = frac(h1 * 191.7 + 0.43);
    float on = smoothstep(k == 2 ? 0.78 : 0.45, 1.0, h1);
    float x = (f - 0.3 * (h3 - 0.5)) / lerp(0.12, 0.28, h2);
    float3 tint = h3 < 0.76 ? float3(1.0, 0.63, 0.30) : (h3 < 0.90 ? float3(0.85, 0.88, 1.0) : (h3 < 0.95 ? float3(0.10, 0.70, 0.90) : float3(1.0, 0.16, 0.30)));
    col += tint * (on * exp(-x * x) * exp(-el * lerp(2.2, 6.0, h2)) * (k == 0 ? 0.55 : (k == 1 ? 1.0 : 1.1)));
}
glow += col * (cut * ColumnGain);
float ndv = saturate(-dot(I, Nw));
float f1 = 1.0 - ndv;
float F = 0.03 + 0.97 * f1 * f1 * f1 * f1 * f1;
return glow * (F * Gain);
"""

# --- M_Apex_Steam -----------------------------------------------------------------------------------------
# One quad per plume (AApexWorldLife::BuildSteam): an engine Plane stood up (roll 90), centred half its height above
# the vent, half width in custom data 6, height in custom data 7 (cm) and the plume centre in world space in custom
# data 8..10. Everything is measured from that centre, so neither the plane's UV layout, the quad's yaw nor the
# instance transform matters (Object Position / Local-to-World nodes gave the component origin on these ISMs, which
# put every plume somewhere near the world origin: nothing showed on screen). D = world position (without material
# offsets) minus the centre. The quad's horizontal axis has a fixed direction, so the sign of its dominant XY
# component tells left from right.
STEAM_COORDS_HLSL = r"""
float h = HalfW > 10.0 ? HalfW : 120.0;
float hh = Height > 10.0 ? Height : 500.0;
float y = saturate(D.z / hh + 0.5);
float s = abs(D.x) > abs(D.y) ? sign(D.x) : sign(D.y);
float x = s * length(D.xy) / h;
return float4(x, y, x * h, D.z);
"""
# Noise lookups in world units (cm): big slow billows and small fast curls, both rising with the steam.
STEAM_UV1_HLSL = r"""
float ph = Phase + Rnd * 7.0;
return float2(C.z / 460.0 + ph * 0.37, (Time * Rise - C.w) / 520.0 + ph);
"""
STEAM_UV2_HLSL = r"""
float ph = Phase + Rnd * 7.0;
return float2(C.z / 200.0 - Time * 0.06 + ph * 0.61, (Time * Rise * 1.7 - C.w) / 230.0 + ph * 1.3);
"""
STEAM_SHAPE_HLSL = r"""
if (Debug > 0.5)
{
    return 0.85;
}
float x = C.x;
float y = C.y;
float n1 = N1.r;
float n2 = N2.r;
// A column that leaves the grate narrow, widens, wanders and thins out. The noise only bends and thickens it: nothing here has a
// threshold, so there is no edge and no hole anywhere in the plume.
float widen = lerp(0.26, 1.0, pow(max(y, 0.001), 0.75));
float xd = (x + ((n1 - 0.5) * 1.3 + (n2 - 0.5) * 0.5) * y) / widen;
float body = exp(-xd * xd * 4.0) * saturate((1.0 - abs(x)) * 3.0) * smoothstep(0.0, 0.06, y);
float fade = saturate(1.0 - y); fade = fade * fade * (3.0 - 2.0 * fade);
float thick = lerp(1.0, 0.30 + 1.4 * (n1 * 0.6 + n2 * 0.4), saturate(0.3 + y * 1.5));
// Vents breathe: each on its own slow cycle, some nearly idle.
float breath = lerp(0.35, 1.0, smoothstep(-0.6, 0.7, sin(Time * (0.17 + 0.2 * Rnd) + Rnd * 40.0 + Phase)));
float a = 1.0 - exp(-2.0 * body * fade * thick * breath);
float near = saturate((Depth - 250.0) / 800.0) * saturate((22000.0 - Depth) / 5000.0);
return a * saturate(Opacity * I3) * near;
"""
# Premultiplied: light scattered by the droplets is ADDED to what is behind them, and only Veil of the plume's thickness hides it.
# At night that is almost nothing, so steam can never be darker than the wall it drifts across.
STEAM_EMIS_HLSL = r"""
float y = C.y;
if (Debug > 0.5)
{
    // Diagnostics (MI_W_Steam_Debug*): red = |x| across the plume, green = height, blue = 1 when x is out of range.
    return float3(saturate(abs(C.x)), saturate(C.y), abs(C.x) > 1.5 ? 1.0 : 0.0) * 2.0;
}
// Street light from below, dying away with height; the custom data tint is the light of the nearest signs. Droplets scatter every
// colour, so most of it stays the warm white of the lamps.
float3 t = float3(I0, I1, I2);
float m = max(t.r, max(t.g, t.b));
t = lerp(t, m * Lamp, LampMix);
float lit = 0.34 + 0.8 * exp(-y * 1.8);
return (t * Glow * lit + Ambient * Brightness) * A;
"""
# Turns the quad to face the camera about Z (Billboard 1) and sways the upper part. Vertex shader: D has no offsets.
STEAM_WPO_HLSL = r"""
float3 o = float3(0.0, 0.0, 0.0);
float hh = Height > 10.0 ? Height : 500.0;
float y = saturate(D.z / hh + 0.5);
if (Billboard > 0.5)
{
    float t = length(D.xy);
    float s = abs(D.x) > abs(D.y) ? sign(D.x) : sign(D.y);
    float cl = length(Cam.xy);
    float2 right = cl > 1.0 ? float2(-Cam.y, Cam.x) / cl : float2(1.0, 0.0);
    o.xy = right * (s * t) - D.xy;
}
float ph = (Phase + Rnd) * 6.2831853;
// Sway plus a steady lean downwind.
o.xy += (float2(sin(Time * 0.6 + ph), cos(Time * 0.45 + ph * 1.3)) + float2(1.6, 0.9)) * Sway * y * y;
return o;
"""

# --- M_Apex_Rain ------------------------------------------------------------------------------------------
RAIN_UV_HLSL = "return float2((floor(Rnd * 4.0) + frac(UV.x)) / 4.0, UV.y);"
RAIN_FALLBACK_HLSL = r"""
float x = abs(UV.x - 0.5) * 2.0;
float a = saturate(1.0 - x * 3.0) * smoothstep(0.0, 0.3, UV.y) * smoothstep(1.0, 0.7, UV.y);
return float4(a, a, a, a);
"""
RAIN_EMIS_HLSL = "return Color * Brightness * T.r;"
RAIN_OPACITY_HLSL = r"""
float d = length(WP - Cam);
float nearFade = saturate((d - NearFade) / max(NearFade, 1.0));
return saturate(T.r * Opacity * Rain * nearFade);
"""
RAIN_WPO_HLSL = r"""
// Per-instance offset only (identical for every vertex of a streak, so nothing tears). The ISM follows the camera;
// each streak falls through BoxHeight and wraps back to the top with a random start.
float H = max(BoxHeight, 100.0);
float fall = frac(Time * FallSpeed / H + Rnd) * H;
float drift = (fall / H - 0.5) * Slant;
return float3(drift, drift * 0.35, 0.5 * H - fall);
"""

# --- facades ----------------------------------------------------------------------------------------------
FAC_PARALLAX_HLSL = r"""
// Interior mapping into one cell of the 4x4 room atlas (environment/facades manifest).
float3 V = Vt;
V.z = -V.z;
if (FlipY > 0.5) { V.y = -V.y; }
float2 cell = floor(UV * 4.0);
float2 f    = frac(UV * 4.0);
float3 l    = float3(V.x / Room.x, V.y / Room.y, max(V.z / Room.z, 1e-4));
float2 s    = step(0.0, l.xy);
float2 t2   = (s - f) / (l.xy + (s * 2.0 - 1.0) * 1e-5);
float  t    = min(min(t2.x, t2.y), 1.0 / l.z);
float3 h    = float3(f + l.xy * t, l.z * t);
float  k    = 1.0 / (1.0 + h.z);
float2 i    = clamp(0.5 + (h.xy - 0.5) * k, 0.004, 0.996);
return (cell + i) / 4.0;
"""
FAC_INT_EMIS_HLSL = r"""
// One switch per 4 m bay and floor in world space. Down at the street most of them are on; above the third floor only a few, and
// here and there a whole storey. Half of the lit flats have a curtain drawn: a plain warm cloth instead of the room.
float3 c = floor(WP / float3(400.0, 400.0, 400.0));
float h = frac(sin(dot(c, float3(12.9898, 78.233, 37.719))) * 43758.5453);
float h2 = frac(h * 57.31 + 0.17);
float hf = frac(sin(dot(c.z + floor(WP.xy / 3200.0), float2(41.3, 289.1))) * 43758.5453);
float up = saturate((LP.z - 500.0) / 1500.0);
float p = lerp(saturate(0.35 + LitFraction * 1.6), LitFraction * 1.15, up);
float keep = max(step(h, p), step(hf, LitFraction * 0.35 * up) * step(h2, 0.8));
float level = lerp(1.0, lerp(0.35, 1.0, h2), up);
float cloth = step(0.55, h2) * up;
float3 e = lerp(E.rgb, float3(0.30, 0.23, 0.16) * (0.8 + 0.2 * sin(dot(WP.xy, float2(0.31, 0.27)))), cloth * step(0.02, dot(E.rgb, float3(1.0, 1.0, 1.0))));
return e * M.r * Strength * I3 * keep * level * float3(I0, I1, I2);
"""
FAC_NEON_UV_HLSL = r"""
// Word cells live in the lower half (UE UV v > 0.5). Vertical words: 8 columns (v 0.5-0.75); horizontal words:
// 2 columns x 4 rows (v 0.75-1.0). Variant = word shift k (integer, or k/16 from the city generator).
float k = floor(((Var < 1.0) ? Var * 16.0 : Var) + 0.5);
float2 uv = UV;
if (uv.y > 0.5 && uv.y < 0.75) { uv.x = frac(uv.x + k * 0.125); }
else if (uv.y >= 0.75)
{
	uv.x = frac(uv.x + fmod(k, 2.0) * 0.5);
	float row = fmod(floor(k / 2.0), 4.0);
	uv.y = 0.75 + frac((uv.y - 0.75) / 0.25 + row * 0.25) * 0.25;
}
return uv;
"""
FAC_NEON_HLSL = "return E.rgb * Strength * float3(I0, I1, I2) * I3 * (1.0 + NeonResponse * NeonPulse);"


# ----------------------------------------------------------------------------------------- texture candidates

ASPHALT = ("T_RoadAsphalt_BC", "T_RoadAsphalt_N", "T_RoadAsphalt_ORM")
RIBBON = ("T_Road_Ribbon_BC", "T_Road_Ribbon_N", "T_Road_Ribbon_ORM", "T_Road_Ribbon_WetMask")
RIBBON_NEON = ("T_Road_RibbonNeon_E", "T_Road_RibbonNeon_M")
RIPPLE = ("T_RoadDetail_RainRipple_N",)

COLOR_DEFAULTS = ("T_Env_Concrete_BC", "T_RoadsideConcrete_BC", "T_Concrete_BC", "T_Env_Sidewalk_BC",
                  "T_RoadAsphalt_BC", "T_Prop_Hazard_BC")
NORMAL_DEFAULTS = ("T_Env_Concrete_N", "T_RoadsideConcrete_N", "T_Concrete_N", "T_Env_Sidewalk_N", "T_RoadAsphalt_N")
ORM_DEFAULTS = ("T_Env_Concrete_ORM", "T_RoadsideConcrete_ORM", "T_Concrete_ORM", "T_Env_Sidewalk_ORM",
                "T_RoadAsphalt_ORM")
EMIS_DEFAULTS = ("T_BoostPad_E", "T_Prop_VendingPanel_E", "T_Prop_NeonSignA_E", "T_Env_ShopInterior_E",
                 "T_CheckpointPanel_E", "T_TunnelSigns_E")
MASK_DEFAULTS = ("T_GantrySign_M", "T_ChevronSign_M")
HOLO_DEFAULTS = ("T_Env_Holo_E", "T_Env_Beam_E", "T_Prop_HoloAd_E")
AD_A = ("T_Ad_RiftWave_BC", "T_LEDScreen_Start_E")
AD_B = ("T_Ad_NitroOil_BC", "T_LEDScreen_Idle_E")
AD_C = ("T_Ad_ZoomyoRamen_BC", "T_LEDScreen_Finish_E")
SKYLINE_BC = ("T_Env_Skyline_L1_BC", "T_Env_Skyline_L2_BC", "T_Env_Skyline_L3_BC", "T_Env_Mountains_BC")
SKYLINE_E = ("T_Env_Skyline_L1_E", "T_Env_Skyline_L2_E", "T_Env_Skyline_L3_E", "T_Env_Mountains_E")


# ----------------------------------------------------------------------------------------- M_Apex_Road

ROAD_TEX_DIR = "/Game/NeonApex/RoadTex"


def import_road_textures(ctx):
    """T_Road_WaterField (scripts/bake_road_water.py -> Game/SourceArt/RoadWater) and a linear black 4 x 4 that stands in for
    the street-light textures AApexTrack bakes at runtime. Imported when missing or older than the PNG."""
    import os
    src_dir = os.path.normpath(os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()),
                                            "SourceArt", "RoadWater"))
    content = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir())
    for name, comp, wrap_y in (("T_Road_WaterField", "TC_MASKS", False), ("T_Road_Black", "TC_DEFAULT", True),
                               ("T_Road_Aggregate", "TC_BC7", True)):
        src = os.path.join(src_dir, name + ".png")
        path = "{}/{}".format(ROAD_TEX_DIR, name)
        disk = os.path.join(content, path[len("/Game/"):] + ".uasset")
        if not os.path.isfile(disk) or (os.path.isfile(src) and os.path.getmtime(disk) < os.path.getmtime(src)):
            if not os.path.isfile(src):
                error("{} is missing".format(src))
                continue
            task = unreal.AssetImportTask()
            for k, v in (("filename", src), ("destination_path", ROAD_TEX_DIR), ("destination_name", name),
                         ("automated", True), ("replace_existing", True), ("save", False)):
                task.set_editor_property(k, v)
            unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        tex = EAL.load_asset(path)
        if tex is None:
            error("import of {} failed".format(src))
            continue
        S.set_prop(tex, "compression_settings", S.enum_value(unreal.TextureCompressionSettings, comp))
        S.set_prop(tex, "srgb", False)
        if not wrap_y:
            S.set_prop(tex, "address_y", S.enum_value(unreal.TextureAddress, "TA_CLAMP"))
        EAL.save_loaded_asset(tex, only_if_is_dirty=False)
        ROAD_TEX[name] = tex


ROAD_TEX = {}


def tex_object(w, param, name):
    """Texture object parameter (linear colour) for Custom nodes that pick their own coordinates."""
    x, y = w.pos(5)
    node = w.g.expr(unreal.MaterialExpressionTextureObjectParameter, x, y)
    node.set_editor_property("parameter_name", param)
    node.set_editor_property("group", PARAM_GROUP)
    node.set_editor_property("texture", ROAD_TEX[name])
    S.set_prop(node, "sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    return node


def build_road(ctx, mat, w):
    # Default Lit, not Clear Coat. With the GBuffer (non-Substrate) path Lumen traces reflection rays only for a clear coat
    # material's top layer; the base layer's specular comes from the screen-probe gather (1/16-res octahedral probes). The
    # puddle mesh decals write roughness 0.02 into the base layer through the DBuffer (a decal cannot raise the clear
    # coat), so on a low beauty camera, where Fresnel hands almost all the light to that specular, the puddles showed the
    # probes' 16 px stair-steps and their black night horizon instead of the neon. Default Lit traces every road pixel
    # under MaxRoughnessToTrace at its own roughness, decal puddles included; the damp film moved into the roughness.
    S.configure(mat, shading="lit")
    uv0 = w.uv(0)
    uv1 = w.uv(1)
    vc = w.vcolor()
    wet = w.mpc("Wetness")
    rain = w.mpc("RainAmount")
    p = {
        "RoadWidth": w.scalar("RoadWidth", 18.0),
        "LaneWidth": w.scalar("LaneWidth", 4.5),
        "LineWidth": w.scalar("LineWidth", 0.15),
        "EdgeInset": w.scalar("EdgeInset", 0.45),
        "DashLength": w.scalar("DashLength", 3.0),
        "DashGap": w.scalar("DashGap", 6.0),
        "GlowWidth": w.scalar("GlowWidth", 0.35),
    }
    masks = w.custom("RoadMasks (paint, glow, wet)", ROAD_MASKS_HLSL,
                     [("UV0", uv0), ("UV1", uv1), ("VC", vc)] + [(k, v) for k, v in p.items()], 3, col=4)

    color = w.vector("Color", (0.02, 0.02, 0.025))
    line_color = w.vector("LineColor", (0.85, 0.85, 0.9))
    glow_color = w.vector("GlowColor", (0.0, 0.9, 1.0))
    strength = w.scalar("EmissiveStrength", 6.0)
    line_glow = w.scalar("LineEmissive", 0.35)
    roughness = w.scalar("Roughness", 0.35)
    metallic = w.scalar("Metallic", 0.0)
    color_ref = w.scalar("ColorReference", 0.04)
    rough_ref = w.scalar("RoughnessReference", 0.35)
    puddle_amount = w.scalar("PuddleAmount", 1.0)

    # ---- Off: textured asphalt at 1 tile = 5 m on UV0 (metres), world-aligned puddles at 1 tile = 40 m.
    tile = w.scalar("AsphaltTileMetres", 5.0)
    a_uv = w.custom("AsphaltUV", "return UV0 / max(Tile, 0.01);", [("UV0", uv0), ("Tile", tile)], 2, col=5)
    bc = w.tex("AsphaltBC", (ASPHALT[0],), a_uv, (0.04, 0.04, 0.04, 1.0))
    nrm = w.tex("AsphaltN", (ASPHALT[1],), a_uv, (0.0, 0.0, 1.0, 1.0))
    orm = w.tex("AsphaltORM", (ASPHALT[2],), a_uv, (1.0, 0.35, 0.0, 1.0))
    p_tile = w.scalar("PuddleTileCm", 4000.0)
    p_uv = w.custom("PuddleUV", "return WP.xy / max(Tile, 1.0);", [("WP", w.wp()), ("Tile", p_tile)], 2, col=5)
    pm = w.tex("PuddleMask", ("T_RoadPuddles_M", "T_RoadPuddlesSparse_M"), p_uv, (0.0, 0.0, 0.0, 0.0))
    has_tex = w.const(1.0 if "PuddleMask" in w.tex_params else 0.0)
    m = w.custom("PuddleM", ROAD_M_HLSL,
                 [("M", masks), ("PM", pm), ("HasTex", has_tex), ("PuddleAmount", puddle_amount), ("Wet", wet)], 1, col=3)
    off_base = w.custom("RoadBase", ROAD_BASE_HLSL,
                        [("BC", bc), ("M", masks), ("Pud", m), ("Color", color), ("ColorReference", color_ref),
                         ("LineColor", line_color)], 3)
    off_rough = w.custom("RoadRoughness", ROAD_ROUGH_HLSL,
                         [("ORM", orm), ("M", masks), ("Pud", m), ("Roughness", roughness),
                          ("RoughnessReference", rough_ref)], 1)
    off_normal = w.custom("RoadNormal", ROAD_NORMAL_HLSL, [("N", nrm), ("Pud", m)], 3)
    off_ao = w.custom("RoadAO", "return ORM.r;", [("ORM", orm)], 1)

    # ---- On: road_detail ribbon (T_Road_Ribbon*), wet recipe from its manifest, ripples x RainAmount.
    # Defaults are the plain 4-lane set; ApexRoadDecals.cpp swaps the Ribbon* textures per road (Neon / Clean / 2L)
    # and sets the per-track scalars (tile length, paint, dust, neon curb strength) on the track's MIDs.
    ribbon_ok = all(w.ctx.imported.texture(n) is not None for n in RIBBON[:3])
    if ribbon_ok:
        mode = w.scalar("RibbonUVMode", 0.0)
        r_tile = w.scalar("RibbonTileMetres", 10.0)
        seed = w.scalar("WetMaskSeed", 0.0)
        r_uv = w.custom("RibbonUV", RIBBON_UV_HLSL, [("UV0", uv0), ("VC", vc), ("Mode", mode), ("Tile", r_tile)],
                        2, col=5)
        w_uv = w.custom("RibbonWetUV", RIBBON_WETUV_HLSL, [("RUV", r_uv), ("Seed", seed)], 2, col=5)
        d_uv = w.custom("RibbonDetailUV", RIBBON_DETAILUV_HLSL, [("UV0", uv0), ("RUV", r_uv), ("Mode", mode)], 2, col=5)
        rbc = w.tex("RibbonBC", (RIBBON[0],), r_uv, (0.04, 0.04, 0.04, 1.0))
        rn = w.tex("RibbonN", (RIBBON[1],), r_uv, (0.0, 0.0, 1.0, 1.0))
        rorm = w.tex("RibbonORM", (RIBBON[2],), r_uv, (1.0, 0.35, 0.0, 1.0))
        re = w.tex("RibbonE", (RIBBON_NEON[0],), r_uv, (0.0, 0.0, 0.0, 0.0))
        rm = w.tex("RibbonM", (RIBBON_NEON[1],), r_uv, (0.0, 0.0, 0.0, 0.0))
        import_road_textures(ctx)
        x, y = w.pos(4)
        rd_node = w.g.expr(unreal.MaterialExpressionTextureSampleParameter2D, x, y)
        rd_node.set_editor_property("parameter_name", "RoadAggregate")
        rd_node.set_editor_property("group", PARAM_GROUP)
        rd_node.set_editor_property("texture", ROAD_TEX["T_Road_Aggregate"])
        S.set_prop(rd_node, "sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
        w.link_any(d_uv, rd_node, ("UVs", "Coordinates"))
        rd = (rd_node, "RGBA")
        has_detail = w.const(1.0)
        ripple_tex = w.ctx.imported.texture(RIPPLE[0])
        ripple_uv = w.custom("RippleUV", RIPPLE_UV_HLSL, [("WP", w.wp()), ("Time", w.time())], 2, col=5)
        ripple = w.tex("RippleN", RIPPLE, ripple_uv, (0.0, 0.0, 1.0, 1.0))
        has_ripple = w.const(1.0 if ripple_tex is not None else 0.0)
        ripple_strength = w.scalar("RippleStrength", 1.5)
        paint = w.custom("RibbonPaintDust", RIBBON_PAINT_HLSL,
                         [("RUV", r_uv), ("UV0", uv0), ("WP", w.wp()), ("Paint", w.scalar("RibbonPaint", 0.0)),
                          ("Wear", w.scalar("PaintWear", 0.0)), ("Dust", w.scalar("DustAmount", 0.0))], 3, col=3)
        dust_color = w.vector("DustColor", (0.30, 0.17, 0.09))
        x, y = w.pos(4)
        wf_node = w.g.expr(unreal.MaterialExpressionTextureSampleParameter2D, x, y)
        wf_node.set_editor_property("parameter_name", "WaterField")
        wf_node.set_editor_property("group", PARAM_GROUP)
        wf_node.set_editor_property("texture", ROAD_TEX["T_Road_WaterField"])
        S.set_prop(wf_node, "sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
        w.link_any(w_uv, wf_node, ("UVs", "Coordinates"))
        wf = (wf_node, "RGBA")
        water = w.custom("RoadWater (standing, damp, mottling, wetness)", RIBBON_WATER_HLSL,
                         [("WF", wf), ("BC", rbc), ("Wet", wet), ("PuddleAmount", puddle_amount), ("Rain", rain),
                          ("Dry", (vc, "A")), ("Coverage", w.scalar("WaterCoverage", 0.30)),
                          ("WP", w.wp()), ("Cam", w.cam())], 4, col=3)
        deck = w.custom("RoadDeck (steel, gap, drain)", RIBBON_DECK_HLSL,
                        [("UV0", uv0), ("VC", vc), ("Tile", r_tile), ("Deck", (vc, "B"))], 3, col=3)
        on_base = w.custom("RibbonBase", RIBBON_BASE_HLSL,
                           [("BC", rbc), ("K", deck), ("W", water), ("P", paint),
                            ("Color", color), ("ColorReference", color_ref), ("LineColor", line_color),
                            ("DustColor", dust_color), ("D", rd), ("WP", w.wp()), ("Cam", w.cam()),
                            ("GrainStrength", w.scalar("GrainStrength", 0.65))], 3)
        on_normal = w.custom("RibbonNormal", RIBBON_NORMAL_HLSL,
                             [("N", rn), ("D", rd), ("K", deck), ("W", water), ("R", ripple), ("P", paint), ("Time", w.time()),
                              ("Rain", rain), ("RippleStrength", ripple_strength),
                              ("HasRipple", has_ripple), ("HasDetail", has_detail), ("WP", w.wp()), ("Cam", w.cam()),
                              ("RibbonStrength", w.scalar("RibbonNormalStrength", 0.4)),
                              ("DetailStrength", w.scalar("DetailNormalStrength", 0.45)),
                              ("DetailFade", w.scalar("DetailFadeCm", 2200.0))], 3)
        on_rough = w.custom("RibbonRoughness", RIBBON_ROUGH_HLSL,
                            [("ORM", rorm), ("W", water), ("P", paint), ("D", rd), ("K", deck),
                             ("Roughness", roughness), ("RoughnessReference", rough_ref),
                             ("FilmRoughness", w.scalar("FilmRoughness", 0.36)),
                             ("PuddleRoughness", w.scalar("PuddleRoughness", 0.05)), ("WP", w.wp()), ("Cam", w.cam()),
                             ("NOut", on_normal), ("SpecularAA", w.scalar("SpecularAA", 0.6))], 1)
        # The film takes next to nothing from the lamps themselves: their highlight on it was a quarter of the road in gold leaf. The
        # streaks come from StreetReflections, the mirror from the standing water.
        on_spec = w.custom("RibbonSpecular", "return lerp(0.5, lerp(FilmSpecular, 0.4, W.x), W.w);",
                           [("W", water), ("FilmSpecular", w.scalar("FilmSpecular", 0.05))], 1)
        cars = []
        for i in range(8):
            cars.append(("CA{}".format(i), w.vector("CarA{}".format(i), (0.0, 0.0, 0.0))))
            cars.append(("CB{}".format(i), w.vector("CarB{}".format(i), (1.0, 0.0, 0.0))))
        street = w.custom("StreetReflections", ROAD_STREET_HLSL,
                          [("Street", tex_object(w, "StreetTex", "T_Road_Black")),
                           ("StreetSoft", tex_object(w, "StreetSoftTex", "T_Road_Black")),
                           ("Gain", w.scalar("StreetGain", 0.0)), ("FilmGain", w.scalar("StreetFilmGain", 1.0)), ("Toe", w.scalar("StreetToe", 0.6)),
                           ("MirrorGain", w.scalar("StreetMirrorGain", 1.0)), ("Lap", w.scalar("StreetLapM", 5000.0)),
                           ("Tile", r_tile), ("GlowColor", w.vector("CityGlowColor", (0.075, 0.05, 0.13))),
                           ("TailColor", w.vector("TailStreakColor", (4.2, 0.12, 0.06))),
                           ("W", water), ("P", paint), ("D", rd), ("Dent", (wf_node, "G")), ("N", on_normal), ("UV0", uv0), ("UV1", uv1), ("VC", vc),
                           ("WP", w.wp()), ("Cam", w.cam())] + cars, 3)
        on_ao = w.custom("RibbonAO", "return ORM.r;", [("ORM", rorm)], 1)
        on_emis = w.custom("RibbonEmissive", RIBBON_EMIS_HLSL,
                           [("E", re), ("M", rm), ("P", paint), ("Time", w.time()), ("Pulse", w.mpc("NeonPulse")),
                            ("NeonStrength", w.scalar("NeonCurbStrength", 0.0)),
                            ("ChaseSpeed", w.scalar("NeonChaseSpeed", 0.6)),
                            ("ChaseAmount", w.scalar("NeonChaseAmount", 0.35)),
                            ("LineColor", line_color), ("LineEmissive", line_glow), ("Street", street)], 3)
    else:
        log("  M_Apex_Road: road_detail ribbon textures not imported; UseRibbon defaults to off and mirrors the "
            "asphalt branch until they land")
        on_base, on_rough, on_normal, on_ao = off_base, off_rough, off_normal, off_ao
        on_emis = None
        on_spec = None

    default_on = ribbon_ok
    w.out(w.switch("UseRibbon", default_on, on_base, off_base), "MP_BASE_COLOR")
    w.out(w.switch("UseRibbon", default_on, on_rough, off_rough), "MP_ROUGHNESS")
    w.out(w.switch("UseRibbon", default_on, on_normal, off_normal), "MP_NORMAL")
    w.out(w.switch("UseRibbon", default_on, on_ao, off_ao), "MP_AMBIENT_OCCLUSION")
    w.out(metallic, "MP_METALLIC")
    if on_spec is not None:
        w.out(on_spec, "MP_SPECULAR")
    # Off: procedural lane paint + edge glow. On: the ribbon carries its own markings, so only the neon curb (RibbonNeon)
    # and the procedural paint of the Clean variants glow; the old procedural lines would sit beside the baked ones.
    off_emis = w.custom("RoadGlow", ROAD_GLOW_HLSL,
                        [("M", masks), ("GlowColor", glow_color), ("Strength", strength),
                         ("LineColor", line_color), ("LineEmissive", line_glow)], 3)
    w.out(w.switch("UseRibbon", default_on, on_emis if on_emis is not None else off_emis, off_emis),
          "MP_EMISSIVE_COLOR")


# ----------------------------------------------------------------------------------------- M_Apex_Surface(+Masked)

def surface_graph(ctx, mat, w, masked):
    if masked:
        configure_world(mat, blend="masked", shading="lit", two_sided=True, nanite=False)
    else:
        configure_world(mat, blend="opaque", shading="lit", nanite=True)
    uv_scale = w.scalar("UVScale", 1.0)
    uv = w.custom("SurfUV", SURF_UV_HLSL, [("UV", w.uv(0)), ("Scale", uv_scale)], 2, col=5)
    pan_u = w.scalar("EmissivePanU", 0.0)
    pan_v = w.scalar("EmissivePanV", 0.0)
    euv = w.custom("EmissiveUV", SURF_EUV_HLSL, [("UV", uv), ("Time", w.time()), ("PanU", pan_u), ("PanV", pan_v)],
                   2, col=5)

    bc = w.tex_switch("UseBaseTex", "BaseTex", COLOR_DEFAULTS, uv, (1.0, 1.0, 1.0, 1.0))
    nrm = w.tex_switch("UseNormalTex", "NormalTex", NORMAL_DEFAULTS, uv, (0.0, 0.0, 1.0, 1.0))
    orm = w.tex_switch("UseORMTex", "ORMTex", ORM_DEFAULTS, uv, (1.0, 1.0, 0.0, 1.0))
    et = w.tex_switch("UseEmissiveTex", "EmissiveTex", EMIS_DEFAULTS, euv, (1.0, 1.0, 1.0, 1.0))
    em = w.tex_switch("UseEmissiveMask", "EmissiveMask", MASK_DEFAULTS, uv, (1.0, 1.0, 1.0, 1.0))

    wet_calc = w.custom("WetMask", SURF_WET_HLSL, [("Wet", w.mpc("Wetness")), ("Nws", w.vnormal())], 1, col=3)
    wet = w.switch("Wettable", False, wet_calc, w.const(0.0, col=3), col=2)

    color = w.vector("Color", (0.5, 0.5, 0.5))
    tint_replace = w.scalar("TintReplace", 0.0)
    base = w.custom("SurfBase", SURF_BASE_HLSL,
                    [("BC", bc), ("Color", color), ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)),
                     ("TintReplace", tint_replace), ("Wet", wet)], 3, col=1)
    rough = w.custom("SurfRoughness", SURF_ROUGH_HLSL,
                     [("ORM", orm), ("Roughness", w.scalar("Roughness", 0.5)), ("Wet", wet)], 1, col=1)
    metal = w.custom("SurfMetallic", SURF_METAL_HLSL, [("ORM", orm), ("Metallic", w.scalar("Metallic", 0.0))], 1, col=1)
    ao = w.custom("SurfAO", SURF_AO_HLSL, [("ORM", orm)], 1, col=1)
    normal = w.custom("SurfNormal", SURF_NORMAL_HLSL, [("N", nrm), ("Wet", wet)], 3, col=1)
    emis_calc = w.custom("SurfEmissive", SURF_EMIS_HLSL,
                         [("EmissiveColor", w.vector("EmissiveColor", (1.0, 1.0, 1.0))),
                          ("EmissiveStrength", w.scalar("EmissiveStrength", 1.0)), ("I3", w.cd(3)),
                          ("ET", et), ("EM", em), ("BC", bc),
                          ("EmissiveFromBase", w.scalar("EmissiveFromBase", 0.0))], 3, col=1)
    emis = w.switch("UseEmissive", False, emis_calc, w.const(0.0, col=1), col=0)

    if not masked:
        base, rough, normal = DETAIL.finish_world(w, base, rough, metal, normal)   # scratches on steel, grit on concrete
    w.out(base, "MP_BASE_COLOR")
    w.out(rough, "MP_ROUGHNESS")
    w.out(metal, "MP_METALLIC")
    w.out(ao, "MP_AMBIENT_OCCLUSION")
    w.out(normal, "MP_NORMAL")
    w.out(emis, "MP_EMISSIVE_COLOR")
    if masked:
        mask = w.custom("SurfOpacityMask", SURF_MASK_HLSL,
                        [("BC", bc), ("Opacity", w.scalar("Opacity", 1.0)),
                         ("AlphaClip", w.scalar("AlphaClip", 0.5))], 1, col=1)
        w.out(mask, "MP_OPACITY_MASK")
        wind_calc = w.custom("Wind", SURF_WIND_HLSL,
                             [("WP", w.wp()), ("Time", w.time()), ("Wind", w.mpc("WindStrength")),
                              ("WindAmp", w.scalar("WindAmp", 6.0))], 3, col=1)
        wind = w.switch("UseWind", False, wind_calc, w.const(0.0, col=1), col=0)
        w.out(wind, "MP_WORLD_POSITION_OFFSET")


def build_surface(ctx, mat, w):
    surface_graph(ctx, mat, w, masked=False)


def build_surface_masked(ctx, mat, w):
    surface_graph(ctx, mat, w, masked=True)


# ----------------------------------------------------------------------------------------- M_Apex_Neon

def build_neon(ctx, mat, w):
    configure_world(mat, shading="unlit", nanite=True)
    uv = w.uv(0)
    pan_u = w.scalar("EmissivePanU", 0.0)
    pan_v = w.scalar("EmissivePanV", 0.0)
    euv = w.custom("EmissiveUV", SURF_EUV_HLSL, [("UV", uv), ("Time", w.time()), ("PanU", pan_u), ("PanV", pan_v)],
                   2, col=5)
    et = w.tex_switch("UseEmissiveTex", "EmissiveTex", EMIS_DEFAULTS, euv, (1.0, 1.0, 1.0, 1.0))
    em = w.tex_switch("UseEmissiveMask", "EmissiveMask", MASK_DEFAULTS, uv, (1.0, 1.0, 1.0, 1.0))
    inputs = [
        ("Color", w.vector("Color", (0.1, 0.9, 1.0))),
        ("Strength", w.scalar("EmissiveStrength", 25.0)),
        ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)), ("I3", w.cd(3)), ("Phase", w.cd(5)),
        ("ET", et), ("EM", em),
        ("Time", w.time()), ("Rnd", w.rnd()),
        ("BlinkHz", w.scalar("BlinkHz", 0.0)),
        ("BlinkDuty", w.scalar("BlinkDuty", 0.5)),
        ("BlinkLow", w.scalar("BlinkLow", 0.05)),
        ("BlinkOffset", w.scalar("BlinkOffset", 0.0)),
        ("PulseHz", w.scalar("PulseHz", 0.0)),
        ("PulseMin", w.scalar("PulseMin", 0.7)),
        ("FlickerChance", w.scalar("FlickerChance", 0.0)),
        ("NeonResponse", w.scalar("NeonResponse", 0.15)),
        ("NeonPulse", w.mpc("NeonPulse")), ("Nws", w.vnormal()), ("WP", w.wp()), ("FlatDim", w.scalar("FlatDim", 1.0)),
    ]
    w.out(w.custom("NeonEmissive", NEON_HLSL, inputs, 3, col=1), "MP_EMISSIVE_COLOR")


# ----------------------------------------------------------------------------------------- M_Apex_ScreenAnim

def screen_surface(w):
    """Base colour and roughness of an LED wall (the picture itself is emissive)."""
    cab = w.custom("ScreenCabinets", SCREEN_CAB_HLSL, [("WP", w.wp()), ("Nws", w.vnormal())], 2, col=3)
    w.out(w.custom("ScreenBase", "return float3(0.0135, 0.0140, 0.0155) * (0.85 + 0.3 * C.y) * (1.0 - 0.7 * C.x);", [("C", cab)], 3),
          "MP_BASE_COLOR")
    w.out(w.custom("ScreenRough", "return 0.56 + 0.1 * C.y + 0.2 * C.x;", [("C", cab)], 1), "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.22), "MP_SPECULAR")   # louvred matt lenses: a low sun must not bleach the picture
    w.out(w.const(0.0, col=1), "MP_METALLIC")


def build_screen(ctx, mat, w):
    configure_world(mat, shading="lit", nanite=True)
    screen_surface(w)
    uv = w.uv(0)
    suv = w.custom("ScreenUV", SCREEN_UV_HLSL, [("UV", uv), ("Time", w.time()), ("PanU", w.scalar("PanU", 0.0))],
                   2, col=5)
    a = w.tex("TexA", AD_A, suv, (0.6, 0.1, 0.5, 1.0))
    b = w.tex("TexB", AD_B, suv, (0.1, 0.5, 0.7, 1.0))
    c = w.tex("TexC", AD_C, suv, (0.7, 0.45, 0.05, 1.0))
    inputs = [
        ("A", a), ("B", b), ("C", c), ("UV", uv), ("Time", w.time()), ("Phase", w.cd(5)), ("Rnd", inst_rnd(w)),
        ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)), ("I3", w.cd(3)),
        ("NumTex", w.scalar("NumTex", 3.0)),
        ("Period", w.scalar("Period", 8.0)),
        ("ScanAmount", w.scalar("ScanAmount", 0.12)),
        ("ScanCount", w.scalar("ScanCount", 240.0)),
        ("Strength", w.scalar("EmissiveStrength", 5.0)),
    ]
    w.out(w.custom("ScreenEmissive", SCREEN_HLSL, inputs, 3, col=1), "MP_EMISSIVE_COLOR")


# ----------------------------------------------------------------------------------------- M_Apex_Holo

def build_holo(ctx, mat, w):
    configure_world(mat, blend="additive", shading="unlit", two_sided=True)
    uv = w.uv(0)
    pan_u = w.scalar("PanU", 0.02)
    huv = w.custom("HoloUV", HOLO_UV_HLSL, [("UV", uv), ("Time", w.time()), ("PanU", pan_u),
                                            ("PanV", w.scalar("PanV", 0.0))], 2, col=5)
    t = w.tex_switch("UseTexture", "HoloTex", HOLO_DEFAULTS, huv, (1.0, 1.0, 1.0, 1.0))
    inputs = [
        ("T", t), ("UV", uv), ("Time", w.time()), ("Rnd", w.rnd()), ("PanU", pan_u),
        ("Color", w.vector("Color", (0.1, 0.9, 1.0))),
        ("Strength", w.scalar("EmissiveStrength", 10.0)),
        ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)), ("I3", w.cd(3)),
        ("FlickerAmount", w.scalar("FlickerAmount", 0.3)),
        ("FlickerRate", w.scalar("FlickerRate", 9.0)),
        ("ScanAmount", w.scalar("ScanAmount", 0.2)),
        ("ScanCount", w.scalar("ScanCount", 60.0)),
        ("ProcBand", w.scalar("ProcBand", 0.0)),
        ("Bands", w.scalar("Bands", 6.0)),
    ]
    w.out(w.custom("HoloEmissive", HOLO_HLSL, inputs, 3, col=1), "MP_EMISSIVE_COLOR")


# ----------------------------------------------------------------------------------------- M_Apex_BldWindows

def build_windows(ctx, mat, w):
    configure_world(mat, shading="lit", nanite=True)
    uvo = w.custom("WindowUV", WIN_UV_HLSL, [("UV", w.uv(0)), ("Var", w.cd(CD_VARIANT))], 2, col=5)
    bc = w.tex("WindowsBC", ("T_Env_Windows_BC",), uvo, (0.05, 0.06, 0.08, 1.0))
    nrm = w.tex("WindowsN", ("T_Env_Windows_N",), uvo, (0.0, 0.0, 1.0, 1.0))
    orm = w.tex("WindowsORM", ("T_Env_Windows_ORM",), uvo, (1.0, 0.3, 0.3, 1.0))
    e = w.tex("WindowsE", ("T_Env_Windows_E",), uvo, (0.0, 0.0, 0.0, 0.0))
    w.out(w.custom("WindowBase", WIN_BASE_HLSL, [("BC", bc), ("Color", w.vector("Color", (1.0, 1.0, 1.0)))], 3),
          "MP_BASE_COLOR")
    w.out(w.custom("WindowRoughness", WIN_ROUGH_HLSL, [("ORM", orm), ("Roughness", w.scalar("Roughness", 1.0))], 1),
          "MP_ROUGHNESS")
    w.out(w.custom("WindowMetallic", SURF_METAL_HLSL, [("ORM", orm), ("Metallic", w.scalar("Metallic", 0.0))], 1),
          "MP_METALLIC")
    w.out(w.custom("WindowAO", SURF_AO_HLSL, [("ORM", orm)], 1), "MP_AMBIENT_OCCLUSION")
    w.out(w.custom("WindowNormal", "return N.xyz;", [("N", nrm)], 3), "MP_NORMAL")
    inputs = [
        ("E", e), ("UVo", uvo), ("Rnd", w.rnd()), ("LitFraction", w.cd(CD_LIT)),
        ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)), ("I3", w.cd(3)),
        ("WarmLight", w.vector("WarmLight", (1.0, 0.75, 0.45))),
        ("Strength", w.scalar("EmissiveStrength", 8.0)),
    ]
    w.out(w.custom("WindowEmissive", WIN_EMIS_HLSL, inputs, 3, col=1), "MP_EMISSIVE_COLOR")


# ----------------------------------------------------------------------------------------- M_Apex_Skyline

def build_skyline(ctx, mat, w):
    configure_world(mat, blend="masked", shading="unlit", two_sided=True)
    uv = w.uv(0)
    bc = w.tex("SkylineBC", SKYLINE_BC, uv, (0.02, 0.02, 0.035, 1.0))
    e = w.tex_switch("UseEmissiveTex", "SkylineE", SKYLINE_E, uv, (0.0, 0.0, 0.0, 0.0), default=True)
    inputs = [
        ("BC", bc), ("E", e),
        ("K", w.scalar("BaseScale", 0.6)),
        ("K2", w.scalar("EmissiveScale", 1.5)),
        ("Color", w.vector("Color", (1.0, 1.0, 1.0))),
        ("HazeColor", w.vector("HazeColor", (0.06, 0.02, 0.16))),
        ("HazeAmount", w.scalar("HazeAmount", 0.0)),
    ]
    w.out(w.custom("SkylineEmissive", SKYLINE_HLSL, inputs, 3, col=1), "MP_EMISSIVE_COLOR")
    w.out(w.custom("SkylineMask", SKYLINE_MASK_HLSL, [("BC", bc)], 1, col=1), "MP_OPACITY_MASK")


# ----------------------------------------------------------------------------------------- M_Apex_SkyDome

def build_skydome(ctx, mat, w):
    configure_world(mat, shading="unlit")
    S.set_prop(mat, "is_sky", True, required=False)  # UE-API-CHECK: UMaterial::bIsSky python name
    strength = w.scalar("Strength", 1.0)
    color = w.vector("Color", (1.0, 1.0, 1.0))
    name, tex = ctx.imported.first_texture(("T_Env_Sky_Neon_BC",))
    if tex is not None:
        t = w.tex("SkyTex", (name,), w.uv(0), (0.0, 0.0, 0.0, 1.0))
        emis = w.custom("SkyEmissive", SKY_HLSL, [("T", t), ("CamVec", w.g.expr(unreal.MaterialExpressionCameraVectorWS, *w.pos(7))),
                                                     ("Strength", strength), ("Color", color),
                                                     ("ZenithColor", w.vector("ZenithColor", (0.0032, 0.0070, 0.0200))),
                                                     ("Shoulder", w.vector("ShoulderColor", (0.0100, 0.0185, 0.0400))),
                                                     ("Sodium", w.vector("SodiumColor", (0.200, 0.108, 0.056)))], 3, col=1)
    else:
        missing(ctx, "M_Apex_SkyDome: T_Env_Sky_Neon_BC not imported; procedural gradient fallback")
        cv = w.g.expr(unreal.MaterialExpressionCameraVectorWS, *w.pos(7))
        emis = w.custom("SkyGradient", SKY_FALLBACK_HLSL, [("CamVec", cv), ("Strength", strength), ("Color", color)],
                        3, col=1)
    w.out(emis, "MP_EMISSIVE_COLOR")


# ----------------------------------------------------------------------------------------- M_Apex_Crowd

def build_crowd(ctx, mat, w):
    configure_world(mat, blend="masked", shading="lit", two_sided=True)
    cuv = w.custom("CrowdCell", CROWD_UV_HLSL, [("UV", w.uv(0)), ("Var", w.cd(CD_VARIANT, -1.0))], 2, col=5)
    bc = w.tex("CrowdTex", ("T_CrowdCards_BC",), cuv, (0.15, 0.15, 0.2, 1.0))
    w.out(w.custom("CrowdBase", CROWD_BASE_HLSL,
                   [("BC", bc), ("Color", w.vector("Color", (1.0, 1.0, 1.0))),
                    ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2))], 3), "MP_BASE_COLOR")
    w.out(w.scalar("Roughness", 0.8), "MP_ROUGHNESS")
    w.out(w.custom("CrowdMask", CROWD_MASK_HLSL, [("BC", bc)], 1), "MP_OPACITY_MASK")
    wpo = w.custom("CrowdBob", CROWD_WPO_HLSL,
                   [("WP", w.wp()), ("Time", w.time()), ("Phase", w.cd(CD_PHASE)),
                    ("Rate", w.scalar("BobRate", 6.0)), ("Amp", w.scalar("BobAmp", 12.0)),
                    ("Excite", w.mpc("CrowdExcite"))], 3, col=1)
    w.out(wpo, "MP_WORLD_POSITION_OFFSET")


# ----------------------------------------------------------------------------------------- M_Apex_TrackNeon

# Neon tubes along the barriers. A 13 cm tube is thinner than a pixel from 100 m on, and thinner than a pixel means dashes
# and stair steps. The vertex shader widens the strip to MinPixels on screen (vertex colour = the direction across it) and
# the pixel shader dims it by the same factor, so the light it gives off stays the same and the line stays whole.
STRIP_HLSL = r"""
float3 across = VC.rgb * 2.0 - 1.0;
float3 toCam = Cam - WP;
float dist = max(length(toCam), 1.0);
float3 v = toCam / dist;
float seen = max(length(cross(normalize(across), v)), 0.15);                       // foreshortening
float pixel = 2.0 * dist / (ResolvedView.ViewToClip[1][1] * ResolvedView.ViewSizeAndInvSize.y);
return clamp(MinPixels * pixel / seen, WidthCm, MaxCm);
"""
STRIP_WPO_HLSL = r"""
float3 across = normalize(VC.rgb * 2.0 - 1.0);
float grow = W - WidthCm;
return across * grow * (UV.x < 0.5 ? -lerp(0.5, 1.0, Down) : lerp(0.5, 0.0, Down));
"""


def build_track_neon(ctx, mat, w):
    configure_world(mat, shading="unlit", two_sided=True)
    vc = w.vcolor()
    width = w.scalar("WidthCm", 13.0)
    seen = w.custom("StripWidth", STRIP_HLSL, [("VC", vc), ("WP", w.wp()), ("Cam", w.cam()), ("WidthCm", width),
                                               ("MinPixels", w.scalar("MinPixels", 1.8)),
                                               ("MaxCm", w.scalar("MaxCm", 42.0))], 1, col=4)
    w.out(w.custom("StripWiden", STRIP_WPO_HLSL, [("VC", vc), ("UV", w.uv(0)), ("W", seen), ("WidthCm", width),
                                                  ("Down", w.scalar("GrowDown", 0.0))], 3), "MP_WORLD_POSITION_OFFSET")
    # A tube has a hot middle and falls off at the rims; far away it is one flat average.
    w.out(w.custom("StripGlow", "float x = saturate(UV.x) * 2.0 - 1.0;\nfloat k = WidthCm / max(W, 1.0);\n"
                                "float near = saturate(k * 2.0 - 1.0);\n"
                                "float prof = lerp(1.0, 1.32 - 0.95 * x * x, near);\n"
                                "return Color * (Strength * prof * pow(k, 0.85));",
                   [("UV", w.uv(0)), ("W", seen), ("WidthCm", width), ("Color", w.vector("Color", (0.0, 0.85, 1.0))),
                    ("Strength", w.scalar("EmissiveStrength", 4.0))], 3), "MP_EMISSIVE_COLOR")


# ----------------------------------------------------------------------------------------- M_Apex_Water

def build_water(ctx, mat, w):
    configure_world(mat, shading="lit")
    speed = w.scalar("PanSpeed", 1.0)
    t = w.custom("WaterTime", "return Time * Speed;", [("Time", w.time()), ("Speed", speed)], 1, col=6)
    waves = []
    for i, (size, deg, vx, vy) in enumerate(((67.0, 17.0, 1.6, 0.4), (19.3, 68.0, -0.9, 1.0), (5.3, -31.0, 0.55, 0.7))):
        c, sn = math.cos(math.radians(deg)), math.sin(math.radians(deg))
        uv = w.custom("WaveUV{}".format(i + 1), WATER_UV_HLSL,
                      [("WP", w.wp()), ("Time", t), ("Size", w.scalar("WaveSize{}".format(i + 1), size)),
                       ("C", w.const(c)), ("Sn", w.const(sn)), ("Vx", w.const(vx)), ("Vy", w.const(vy))], 2, col=5)
        waves.append(w.tex("WaterN{}".format(i + 1), ("T_Env_Water_N",), uv, (0.0, 0.0, 1.0, 1.0)))
    uvr = w.custom("WaterUVR", "return WP.xy * 0.005 + Time * float2(0.0, 0.6);", [("WP", w.wp()), ("Time", w.time())], 2, col=5)
    rip = w.tex("RippleN", RIPPLE + ("T_Env_Water_N",), uvr, (0.0, 0.0, 1.0, 1.0))
    normal = w.custom("WaterNormal", WATER_NORMAL_HLSL,
                      [("N1", waves[0]), ("N2", waves[1]), ("N3", waves[2]), ("R", rip), ("Rain", w.mpc("RainAmount")),
                       ("Time", t), ("WP", w.wp()), ("Cam", w.cam()),
                       ("Intensity", w.scalar("NormalIntensity", 0.5)),
                       ("RippleStrength", w.scalar("RippleStrength", 0.8))], 3, col=2)
    w.out(w.vector("Color", "#04060C"), "MP_BASE_COLOR")
    w.out(w.custom("WaterRoughness", WATER_ROUGH_HLSL,
                   [("WP", w.wp()), ("Cam", w.cam()), ("Rough", w.scalar("Roughness", 0.06)),
                    ("FarRough", w.scalar("FarRoughness", 0.22))], 1), "MP_ROUGHNESS")
    mode = w.scalar("MirrorMode", 0.0)
    # Screen-space hits; the glow below carries its own Fresnel, and a mirror picture already holds everything they would find.
    w.out(w.custom("WaterSpecular", "return Mode > 0.5 ? 0.0 : Specular;", [("Mode", mode), ("Specular", w.scalar("Specular", 0.22))], 1), "MP_SPECULAR")
    mirror = w.g.expr(unreal.MaterialExpressionTextureObjectParameter, *w.pos(4))
    mirror.set_editor_property("parameter_name", "MirrorTex")
    mirror.set_editor_property("texture", unreal.load_asset("/Engine/EngineResources/Black"))
    S.set_prop(mirror, "sampler_type", sampler_for(unreal.load_asset("/Engine/EngineResources/Black")))
    cube = w.g.expr(unreal.MaterialExpressionTextureObjectParameter, *w.pos(4))
    cube.set_editor_property("parameter_name", "MirrorCube")
    cube.set_editor_property("texture", unreal.load_asset("/Engine/EngineResources/DefaultTextureCube"))
    S.set_prop(cube, "sampler_type", sampler_for(unreal.load_asset("/Engine/EngineResources/DefaultTextureCube")))
    w.out(w.scalar("Metallic", 0.0), "MP_METALLIC")
    w.out(normal, "MP_NORMAL")
    w.out(w.custom("WaterGlow", WATER_GLOW_HLSL,
                   [("WP", w.wp()), ("Cam", w.cam()), ("N", normal),
                    ("N1", waves[0]), ("N2", waves[1]),
                    ("Mode", mode), ("MirrorTex", mirror), ("MirrorCube", cube),
                    ("MirrorPos", w.vector4("MirrorPos", (0.0, 0.0, 0.0, 9.0))), ("MirrorForward", w.vector("MirrorForward", (1.0, 0.0, 0.0))),
                    ("MirrorRight", w.vector("MirrorRight", (0.0, 1.0, 0.0))), ("MirrorUp", w.vector("MirrorUp", (0.0, 0.0, 1.0))),
                    ("CubePos", w.vector("CubePos", (0.0, 0.0, 0.0))), ("CubeMin", w.vector("CubeMin", (-90000.0, -90000.0, 0.0))), ("CubeMax", w.vector("CubeMax", (90000.0, 90000.0, 0.0))),
                    ("Reach", w.scalar("MirrorReach", 25000.0)), ("Ripple", w.scalar("MirrorRipple", 0.40)),
                    ("Spread", w.scalar("MirrorSpread", 1.0)), ("MirrorGain", w.scalar("MirrorGain", 2.0)),
                    ("Horizon", w.vector("HorizonGlow", (0.085, 0.060, 0.050))),
                    ("Zenith", w.vector("ZenithGlow", (0.0085, 0.0130, 0.0230))),
                    ("Blocks", w.vector("BlocksGlow", (0.024, 0.021, 0.022))),
                    ("ColumnGain", w.scalar("ColumnGain", 2.3)), ("Gain", w.scalar("GlowGain", 1.0))], 3),
          "MP_EMISSIVE_COLOR")


# ----------------------------------------------------------------------------------------- M_Apex_Steam

def build_steam(ctx, mat, w):
    configure_world(mat, blend="translucent", shading="unlit", two_sided=True)
    S.set_prop(mat, "blend_mode", S.enum_value(unreal.BlendMode, "BLEND_ALPHA_COMPOSITE"))
    # The camera-facing turn moves vertices up to ~1.5 half widths (<= 2 m) off the plane, plus the sway: pad the
    # instance bounds with it so plumes at the screen edge are not culled.
    S.set_prop(mat, "max_world_position_offset_displacement", 500.0, required=False)
    wp = w.g.expr(unreal.MaterialExpressionWorldPosition, *w.pos(8))
    S.set_prop(wp, "world_position_shader_offset",
               S.enum_value(unreal.WorldPositionIncludedOffsets, "WPT_EXCLUDE_ALL_SHADER_OFFSETS"), required=False)
    obj = w.custom("PlumeCentre", "return float3(X, Y, Z);",
                   [("X", w.cd(8, 0.0)), ("Y", w.cd(9, 0.0)), ("Z", w.cd(10, 0.0))], 3, col=7)
    d = w.custom("PlumeOffset", "return WP - O;", [("WP", wp), ("O", obj)], 3, col=6)
    cam = w.custom("CamOffset", "return Cam - O;", [("Cam", w.cam()), ("O", obj)], 3, col=6)
    phase = w.cd(CD_PHASE)
    rnd = w.custom("PlumeRandom", "return frac(sin(dot(round(O.xy / 10.0), float2(12.9898, 78.233)) * 0.01) * 43758.5453);",
                   [("O", obj)], 1, col=6)
    half_w = w.cd(CD_LIT, 120.0)
    height = w.cd(CD_EXTRA, 500.0)
    rise = w.scalar("Rise", 95.0)
    coords = w.custom("SteamCoords", STEAM_COORDS_HLSL,
                      [("D", d), ("HalfW", half_w), ("Height", height)], 4, col=5)
    uv1 = w.custom("SteamUV1", STEAM_UV1_HLSL,
                   [("C", coords), ("Time", w.time()), ("Phase", phase), ("Rnd", rnd), ("Rise", rise)], 2, col=4)
    uv2 = w.custom("SteamUV2", STEAM_UV2_HLSL,
                   [("C", coords), ("Time", w.time()), ("Phase", phase), ("Rnd", rnd), ("Rise", rise)], 2, col=4)
    noise = ("T_VFX_Noise_Perlin_M", "T_VFX_Noise_Packed_M", "T_VFX_Noise_Turbulence_M")
    n1 = w.tex("NoiseTex", noise, uv1, (0.6, 0.6, 0.6, 1.0), col=3)
    n2 = w.tex("NoiseTex2", noise, uv2, (0.6, 0.6, 0.6, 1.0), col=3)
    for node in (n1[0], n2[0]):   # soft billows: the noise's finest octaves are grit at this scale
        if isinstance(node, unreal.MaterialExpressionTextureSample):
            node.set_editor_property("mip_value_mode", unreal.TextureMipValueMode.TMVM_MIP_BIAS)
            node.set_editor_property("const_mip_value", 3)
    depth = w.g.expr(unreal.MaterialExpressionPixelDepth, *w.pos(3))
    debug = w.scalar("Debug", 0.0)
    alpha = w.custom("SteamAlpha", STEAM_SHAPE_HLSL,
                     [("C", coords), ("N1", n1), ("N2", n2), ("Depth", depth),
                      ("Opacity", w.scalar("Opacity", 0.65)), ("I3", w.cd(CD_INTENSITY)), ("Debug", debug),
                      ("Time", w.time()), ("Rnd", rnd), ("Phase", phase)], 1, col=2)
    depth_fade = w.g.expr(unreal.MaterialExpressionDepthFade, *w.pos(2))
    S.set_prop(depth_fade, "opacity_default", 1.0, required=False)
    S.set_prop(depth_fade, "fade_distance_default", 120.0, required=False)
    soft = w.g.mul(alpha, depth_fade, *w.pos(1))
    w.out(w.custom("SteamVeil", "return A * Veil;", [("A", soft), ("Veil", w.scalar("Veil", 0.18))], 1, col=1), "MP_OPACITY")
    w.out(w.custom("SteamColor", STEAM_EMIS_HLSL,
                   [("C", coords), ("A", soft), ("Glow", w.scalar("Glow", 1.1)),
                    ("Lamp", w.vector("LampColor", (1.0, 0.80, 0.58))), ("LampMix", w.scalar("LampMix", 0.7)),
                    ("Ambient", w.vector("Color", (0.018, 0.022, 0.030))),
                    ("Brightness", w.scalar("Brightness", 1.0)),
                    ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)), ("Debug", debug)], 3, col=1), "MP_EMISSIVE_COLOR")
    wpo = w.custom("SteamDrift", STEAM_WPO_HLSL,
                   [("D", d), ("Cam", cam), ("Height", height), ("Time", w.time()), ("Phase", phase), ("Rnd", rnd),
                    ("Billboard", w.scalar("Billboard", 1.0)), ("Sway", w.scalar("Sway", 30.0))], 3, col=1)
    w.out(wpo, "MP_WORLD_POSITION_OFFSET")


# ----------------------------------------------------------------------------------------- M_Apex_Rain

def build_rain(ctx, mat, w):
    configure_world(mat, blend="translucent", shading="unlit", two_sided=True)
    uv = w.uv(0)
    name, tex = ctx.imported.first_texture(("T_VFX_RainStreak_M",))
    if tex is not None:
        ruv = w.custom("RainCell", RAIN_UV_HLSL, [("UV", uv), ("Rnd", w.rnd())], 2, col=5)
        t = w.tex("RainTex", (name,), ruv, (1.0, 1.0, 1.0, 1.0))
    else:
        missing(ctx, "M_Apex_Rain: T_VFX_RainStreak_M not imported; procedural streak fallback")
        t = w.custom("RainStreak", RAIN_FALLBACK_HLSL, [("UV", uv)], 4, col=4)
    w.out(w.custom("RainColor", RAIN_EMIS_HLSL,
                   [("T", t), ("Color", w.vector("Color", (0.55, 0.6, 0.7))),
                    ("Brightness", w.scalar("Brightness", 1.0))], 3, col=1), "MP_EMISSIVE_COLOR")
    w.out(w.custom("RainAlpha", RAIN_OPACITY_HLSL,
                   [("T", t), ("WP", w.wp()), ("Cam", w.cam()), ("Rain", w.mpc("RainAmount")),
                    ("Opacity", w.scalar("Opacity", 0.35)), ("NearFade", w.scalar("NearFade", 250.0))], 1, col=1),
          "MP_OPACITY")
    w.out(w.custom("RainFall", RAIN_WPO_HLSL,
                   [("Time", w.time()), ("Rnd", w.rnd()),
                    ("FallSpeed", w.scalar("FallSpeed", 1100.0)), ("BoxHeight", w.scalar("BoxHeight", 2000.0)),
                    ("Slant", w.scalar("Slant", 60.0))], 3, col=1), "MP_WORLD_POSITION_OFFSET")


# ----------------------------------------------------------------------------------------- facades

def build_facade_interior(ctx, mat, w):
    configure_world(mat, shading="lit", nanite=True)
    uv = w.uv(0)
    cv = w.g.expr(unreal.MaterialExpressionCameraVectorWS, *w.pos(7))
    neg = w.custom("IntoWall", "return -CamVec;", [("CamVec", cv)], 3, col=6)
    xf = w.g.expr(unreal.MaterialExpressionTransform, *w.pos(6))
    # UE-API-CHECK: MaterialExpressionTransform enum names (World -> Tangent)
    S.set_prop(xf, "transform_source_type",
               S.enum_value(unreal.MaterialVectorCoordTransformSource, "TRANSFORMSOURCE_WORLD"))
    S.set_prop(xf, "transform_type", S.enum_value(unreal.MaterialVectorCoordTransform, "TRANSFORM_TANGENT"))
    w.link_any(neg, xf, ("", "Input"))
    par = w.custom("InteriorParallax", FAC_PARALLAX_HLSL,
                   [("UV", uv), ("Vt", xf), ("Room", w.vector("Room", (1.0, 1.0, 1.0))),
                    ("FlipY", w.scalar("FlipY", 0.0))], 2, col=5)
    auv = w.switch("Parallax", True, par, uv, col=5)
    e = w.tex("InteriorE", ("T_Env_Interior_E",), auv, (0.0, 0.0, 0.0, 0.0))
    m = w.tex("InteriorM", ("T_Env_Interior_M",), auv, (0.0, 0.0, 0.0, 0.0))
    w.out(w.vector("GlassColor", (0.014, 0.016, 0.020)), "MP_BASE_COLOR")
    w.out(w.scalar("Roughness", 0.08), "MP_ROUGHNESS")
    w.out(w.scalar("Specular", 0.5), "MP_SPECULAR")
    w.out(w.custom("InteriorEmissive", FAC_INT_EMIS_HLSL,
                   [("E", e), ("M", m), ("WP", w.wp()), ("LP", local_position(w)), ("LitFraction", w.cd(CD_LIT)),
                    ("Strength", w.scalar("EmissiveStrength", 3.0)),
                    ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)), ("I3", w.cd(3))], 3, col=1),
          "MP_EMISSIVE_COLOR")


def build_facade_neon(ctx, mat, w):
    configure_world(mat, shading="unlit", nanite=True)
    nuv = w.custom("WordOffset", FAC_NEON_UV_HLSL, [("UV", w.uv(0)), ("Var", w.cd(CD_VARIANT))], 2, col=5)
    e = w.tex("FacadeNeonE", ("T_Env_FacadeNeon_E",), nuv, (0.0, 0.0, 0.0, 0.0))
    w.out(w.custom("FacadeNeonEmissive", FAC_NEON_HLSL,
                   [("E", e), ("Strength", w.scalar("EmissiveStrength", 12.0)),
                    ("I0", w.cd(0)), ("I1", w.cd(1)), ("I2", w.cd(2)), ("I3", w.cd(3)),
                    ("NeonResponse", w.scalar("NeonResponse", 0.15)), ("NeonPulse", w.mpc("NeonPulse"))], 3, col=1),
          "MP_EMISSIVE_COLOR")


MASTERS = (
    ("M_Apex_Surface", build_surface, None),
    ("M_Apex_SurfaceMasked", build_surface_masked, None),
    ("M_Apex_Neon", build_neon, None),
    ("M_Apex_TrackNeon", build_track_neon, None),
    ("M_Apex_ScreenAnim", build_screen, None),
    ("M_Apex_Holo", build_holo, None),
    ("M_Apex_BldWindows", build_windows, None),
    ("M_Apex_Skyline", build_skyline, None),
    ("M_Apex_SkyDome", build_skydome, None),
    ("M_Apex_Crowd", build_crowd, None),
    ("M_Apex_Water", build_water, None),
    ("M_Apex_Steam", build_steam, None),
    ("M_Apex_Rain", build_rain, None),
    ("M_Apex_FacadeInterior", build_facade_interior, "environment_facades"),
    ("M_Apex_FacadeNeon", build_facade_neon, "environment_facades"),
)


# ----------------------------------------------------------------------------------------- MI table

# Texture parameter -> the static switch that enables it in the parent (None = no switch).
TEX_SWITCH = {
    "BaseTex": "UseBaseTex", "NormalTex": "UseNormalTex", "ORMTex": "UseORMTex",
    "EmissiveTex": "UseEmissiveTex", "EmissiveMask": "UseEmissiveMask",
    "HoloTex": "UseTexture", "SkylineE": "UseEmissiveTex",
}


def mi(name, parent, s=None, v=None, t=None, sw=None, req=None, screens=None):
    return {"name": name, "parent": parent, "s": dict(s or {}), "v": dict(v or {}), "t": dict(t or {}),
            "sw": dict(sw or {}), "req": req, "screens": list(screens or [])}


def surf(name, color, rough=0.5, metal=0.0, bc=None, n=None, orm=None, uv=1.0, wet=False, emis=None,
         emis_color=(1.0, 1.0, 1.0), etex=None, emask=None, efrombase=0.0, pan=None, tint_replace=0.0,
         masked=False, clip=0.5, wind=False, req=None):
    """Lit surface. Roughness multiplies ORM.g (1 without an ORM texture); Metallic adds to ORM.b."""
    s = {"Roughness": rough, "Metallic": metal, "UVScale": uv, "TintReplace": tint_replace}
    v = {"Color": color}
    t = {}
    sw = {"Wettable": bool(wet)}
    if bc:
        t["BaseTex"] = bc
    if n:
        t["NormalTex"] = n
    if orm:
        t["ORMTex"] = orm
    if emis is not None:
        sw["UseEmissive"] = True
        s["EmissiveStrength"] = emis
        s["EmissiveFromBase"] = efrombase
        v["EmissiveColor"] = emis_color
        if etex:
            t["EmissiveTex"] = etex
        if emask:
            t["EmissiveMask"] = emask
        if pan:
            s["EmissivePanU"], s["EmissivePanV"] = pan
    if masked:
        s["AlphaClip"] = clip
        sw["UseWind"] = bool(wind)
    return mi(name, "M_Apex_SurfaceMasked" if masked else "M_Apex_Surface", s, v, t, sw, req)


def neon(name, color, strength, blink=0.0, duty=0.5, low=0.05, offset=0.0, pulse=0.0, pmin=0.7, flicker=0.0,
         etex=None, emask=None, pan=None, req=None):
    s = {"EmissiveStrength": strength, "BlinkHz": blink, "BlinkDuty": duty, "BlinkLow": low, "BlinkOffset": offset,
         "PulseHz": pulse, "PulseMin": pmin, "FlickerChance": flicker}
    t = {}
    if etex:
        t["EmissiveTex"] = etex
    if emask:
        t["EmissiveMask"] = emask
    if pan:
        s["EmissivePanU"], s["EmissivePanV"] = pan
    return mi(name, "M_Apex_Neon", s, {"Color": color}, t, None, req)


def glass(name, color, opacity, rough=0.05, metal=0.0):
    return mi(name, "M_Apex_Glass", {"Opacity": opacity, "Roughness": rough, "Metallic": metal}, {"Color": color})


def holo(name, color, strength, tex=None, pan=0.0, flicker=0.3, scan=0.2, band=0.0, bands=6.0, req=None):
    s = {"EmissiveStrength": strength, "PanU": pan, "FlickerAmount": flicker, "ScanAmount": scan,
         "ProcBand": band, "Bands": bands}
    t = {"HoloTex": tex} if tex else {}
    return mi(name, "M_Apex_Holo", s, {"Color": color}, t, None, req)


def screen(name, texs, strength, period=8.0, scan=0.12, req=None):
    return mi(name, "M_Apex_ScreenAnim", {"EmissiveStrength": strength, "Period": period, "ScanAmount": scan},
              None, None, None, req, screens=texs)


def skyline(name, bc, e, k, k2, color=(1.0, 1.0, 1.0), haze=0.0, haze_color=(0.06, 0.02, 0.16)):
    t = {"SkylineBC": bc}
    sw = {"UseEmissiveTex": bool(e)}
    if e:
        t["SkylineE"] = e
    return mi(name, "M_Apex_Skyline", {"BaseScale": k, "EmissiveScale": k2, "HazeAmount": haze},
              {"Color": color, "HazeColor": haze_color}, t, sw)


CYAN, MAGENTA, VIOLET, AMBER = "#19E6FF", "#FF2BD6", "#7A3CFF", "#FFB000"
CONC = ("T_Env_Concrete_BC", "T_Env_Concrete_N", "T_Env_Concrete_ORM")
RS_CONC = ("T_RoadsideConcrete_BC", "T_RoadsideConcrete_N", "T_RoadsideConcrete_ORM")
TK_CONC = ("T_Concrete_BC", "T_Concrete_N", "T_Concrete_ORM")
PROPS = "environment_props"
ROAD = "track_kit_road"


def mi_table():
    """Slot MIs transcribed from the group manifests (props.json / traffic.json / rs_lib.py / usage notes)."""
    n = slot_mi_name
    T = []

    # ---- environment/city
    T += [
        mi(n("M_Bld_Windows"), "M_Apex_BldWindows", {"EmissiveStrength": 8.0}, None,
           {"WindowsBC": "T_Env_Windows_BC", "WindowsN": "T_Env_Windows_N", "WindowsORM": "T_Env_Windows_ORM",
            "WindowsE": "T_Env_Windows_E"}),
        surf(n("M_Bld_Frame"), "#1C2133", 0.45, 0.6),
        surf(n("M_Bld_Roof"), "#2A2D38", 0.85, n=CONC[1], wet=True),
        surf(n("M_Bld_Metal"), "#8A90A0", 0.35, 0.9),
        surf(n("M_Bld_Paint"), "#D8DCE6", 0.6),
        surf(n("M_ShopWall"), "#23202C", 0.7),
        glass(n("M_ShopGlass"), lin("#0B1220"), 0.28, 0.05),
        neon(n("M_ShopInterior"), (1.0, 1.0, 1.0), 3.0, etex="T_Env_ShopInterior_E"),
        surf(n("M_Awning_Amber"), "#A86A00", 0.75),
        surf(n("M_Awning_Cyan"), "#0F7F92", 0.75),
        surf(n("M_Awning_Magenta"), "#9C1A86", 0.75),
        neon(n("M_Neon_Cyan"), CYAN, 25.0, flicker=0.03),
        neon(n("M_Neon_Magenta"), MAGENTA, 25.0, flicker=0.03),
        neon(n("M_Neon_Violet"), VIOLET, 30.0, flicker=0.03),
        neon(n("M_Neon_Amber"), AMBER, 20.0, flicker=0.03),
        neon(n("M_Neon_Red"), "#FF2020", 30.0, blink=1.0, duty=0.5, low=0.05),
        neon(n("M_Neon_White"), "#E8F6FF", 16.0),
        neon(n("M_Spire_RiftCore"), MAGENTA, 65.0, pulse=0.45, pmin=0.7),
        neon(n("M_Spire_Beacon"), "#BFF4FF", 110.0),
        holo(n("M_Holo"), (1.0, 1.0, 1.0), 10.0, tex="T_Env_Holo_E", pan=0.02),
        holo(n("M_Spire_Beam"), (1.0, 1.0, 1.0), 8.0, tex="T_Env_Beam_E", flicker=0.0, scan=0.05),
        surf(n("M_Sidewalk"), (1.0, 1.0, 1.0), 1.0, bc="T_Env_Sidewalk_BC", n="T_Env_Sidewalk_N",
             orm="T_Env_Sidewalk_ORM", wet=True),
        surf(n("M_Curb"), (1.0, 1.0, 1.0), 1.0, bc=CONC[0], n=CONC[1], orm=CONC[2], wet=True),
        surf(n("M_PierDeck"), (1.0, 1.0, 1.0), 1.0, bc="T_Env_PierDeck_BC", n="T_Env_PierDeck_N",
             orm="T_Env_PierDeck_ORM", wet=True),
        surf(n("M_Pier_Wood"), "#3A3230", 0.8, wet=True),
        surf(n("M_Pier_Concrete"), "#5A5C66", 0.85, n=CONC[1], wet=True),
        surf(n("M_PalmLeaf"), (1.0, 1.0, 1.0), 0.6, bc="T_Env_PalmLeaf_BC", masked=True, clip=0.33, wind=True),
        surf(n("M_PalmTrunk"), (1.0, 1.0, 1.0), 0.8, bc="T_Env_PalmTrunk_BC", n="T_Env_PalmTrunk_N"),
        surf(n("M_PalmNut"), "#3B2A1A", 0.7),
        skyline(n("M_Skyline_L1"), "T_Env_Skyline_L1_BC", "T_Env_Skyline_L1_E", 0.65, 1.6),
        skyline(n("M_Skyline_L2"), "T_Env_Skyline_L2_BC", "T_Env_Skyline_L2_E", 0.6, 1.4, haze=0.12),
        skyline(n("M_Skyline_L3"), "T_Env_Skyline_L3_BC", "T_Env_Skyline_L3_E", 0.5, 1.2, haze=0.35,
                haze_color=(0.05, 0.015, 0.14)),
        skyline(n("M_Mountains"), "T_Env_Mountains_BC", "T_Env_Mountains_E", 0.55, 1.5),
        mi(n("M_SkyDome"), "M_Apex_SkyDome", {"Strength": 1.0}),
        mi(n("M_Water"), "M_Apex_Water"),
    ]
    # Extras referenced by name in the plan (scenery water swap, sunset backdrop, life actor).
    T += [
        mi("MI_W_HarborWater", "M_Apex_Water"),
        skyline("MI_W_MountainCard_Sunset", "T_Env_Mountains_BC", None, 0.9, 0.0, color=(1.0, 0.55, 0.35),
                haze=0.25, haze_color=(0.9, 0.4, 0.2)),
        mi("MI_W_Steam", "M_Apex_Steam"),
        mi("MI_W_Steam_Dust", "M_Apex_Steam", {"Opacity": 0.35, "Glow": 1.0, "Veil": 1.0, "LampMix": 0.0, "Rise": 160.0, "Sway": 60.0},
           {"Color": (0.3, 0.2, 0.12)}),
        # apex.World.SteamDebug: solid quads that show the plume coordinates, with and without the camera-facing turn.
        mi("MI_W_Steam_Debug", "M_Apex_Steam", {"Debug": 1.0}),
        mi("MI_W_Steam_DebugFlat", "M_Apex_Steam", {"Debug": 1.0, "Billboard": 0.0}),
        mi("MI_W_Rain", "M_Apex_Rain"),
        surf("MI_W_SolarPanel", (0.015, 0.03, 0.09), 0.15, 0.6),
        surf("MI_W_Heliostat", (0.85, 0.88, 0.92), 0.05, 1.0),
    ]

    # ---- environment/props: shared M_Prop_* slots (props.json)
    T += [
        surf(n("M_Prop_Concrete"), "#8E8C86", 0.88, n=CONC[1], orm=CONC[2], wet=True),
        neon(n("M_Prop_FlashLamp"), AMBER, 30.0, blink=1.5, duty=0.5, low=0.5 / 30.0),
        glass(n("M_Prop_Glass"), lin("#9EC4FF"), 0.35, 0.05),
        surf(n("M_Prop_Hazard"), (1.0, 1.0, 1.0), 0.5, bc="T_Prop_Hazard_BC"),
        holo(n("M_Prop_HoloAd"), (0.80, 1.0, 1.0), 1.1, tex="T_Prop_HoloAd_E", pan=0.05, flicker=0.5, scan=0.3),
        neon(n("M_Prop_Lamp"), "#FFE3B0", 20.0),
        surf(n("M_Prop_MetalDark"), "#2B303B", 0.42, 0.75),
        neon(n("M_Prop_NeonCyan"), CYAN, 15.0, flicker=0.03),
        neon(n("M_Prop_NeonMagenta"), MAGENTA, 15.0, flicker=0.03),
        neon(n("M_Prop_NeonViolet"), VIOLET, 15.0, flicker=0.03),
        neon(n("M_Prop_NeonSignA"), (1.0, 1.0, 1.0), 8.0, etex="T_Prop_NeonSignA_E", flicker=0.05),
        neon(n("M_Prop_NeonSignB"), (1.0, 1.0, 1.0), 8.0, etex="T_Prop_NeonSignB_E", flicker=0.05),
        surf(n("M_Prop_NewsStand"), (1.0, 1.0, 1.0), 0.5, bc="T_Prop_NewsStand_BC"),
        surf(n("M_Prop_PaintBlue"), "#1C4DB0", 0.4, 0.3),
        surf(n("M_Prop_PaintGreen"), "#1C5238", 0.45, 0.3),
        surf(n("M_Prop_PaintRed"), "#B3121C", 0.38, 0.3),
        surf(n("M_Prop_PaintViolet"), "#3A2470", 0.35, 0.4),
        surf(n("M_Prop_PaintWhite"), "#DADDE2", 0.4, 0.1),
        surf(n("M_Prop_PaintYellow"), "#FFB000", 0.4, 0.2),
        surf(n("M_Prop_PlasticOrange"), "#FF4E12", 0.45),
        surf(n("M_Prop_Reflective"), "#F2F2F2", 0.25, 0.2),
        surf(n("M_Prop_Rubber"), "#151515", 0.9),
        neon(n("M_Prop_SignalAmber"), AMBER, 25.0),
        neon(n("M_Prop_SignalGreen"), "#19FF8C", 25.0),
        neon(n("M_Prop_SignalRed"), "#FF1A1A", 25.0),
        surf(n("M_Prop_Steel"), "#A3A8B0", 0.28, 1.0),
        surf(n("M_Prop_VendingPanel"), (1.0, 1.0, 1.0), 0.2, bc="T_Prop_VendingPanel_BC", emis=4.0,
             etex="T_Prop_VendingPanel_E"),
        surf(n("M_Prop_Wood"), "#A06A3A", 0.72),
        surf(n("M_Prop_WoodDark"), "#6B4426", 0.8),
    ]

    # ---- environment/props: traffic slots (traffic.json). Group-qualified: M_Glass/M_Rim/... mean other things
    # in other kits. Paint takes its colour from custom data 0..2 (AApexWorldLife writes the paint variant).
    T += [
        surf(n("M_Paint", PROPS), "#C8CCD4", 0.3, 0.6, tint_replace=1.0),
        surf(n("M_PaintAccent", PROPS), "#E8EAEE", 0.35, 0.2),
        surf(n("M_Glass", PROPS), "#0C1322", 0.04, 0.4),
        surf(n("M_Trim", PROPS), "#14161B", 0.55, 0.2),
        surf(n("M_Chrome", PROPS), "#D7DCE2", 0.12, 1.0),
        surf(n("M_Tire", PROPS), "#151515", 0.9),
        surf(n("M_Rim", PROPS), "#8A9099", 0.3, 1.0),
        neon(n("M_Headlight", PROPS), "#E8F6FF", 40.0),
        neon(n("M_Taillight", PROPS), "#FF1030", 25.0),
        neon(n("M_LightbarRed", PROPS), "#FF1A2E", 60.0, blink=2.5, duty=0.5, low=0.02),
        neon(n("M_LightbarBlue", PROPS), "#1F5BFF", 60.0, blink=2.5, duty=0.5, low=0.02, offset=0.5),
        neon(n("M_TaxiSign", PROPS), (1.0, 1.0, 1.0), 6.0, etex="T_Traffic_TaxiSign_E"),
        neon(n("M_BusDest", PROPS), (1.0, 1.0, 1.0), 8.0, etex="T_Traffic_BusDest_E"),
        surf(n("M_Decal_Haul", PROPS), (1.0, 1.0, 1.0), 0.4, bc="T_Traffic_HaulLivery_BC", masked=True),
        surf(n("M_Decal_Parcel", PROPS), (1.0, 1.0, 1.0), 0.4, bc="T_Traffic_ParcelLivery_BC", masked=True),
        surf(n("M_Decal_Patrol", PROPS), (1.0, 1.0, 1.0), 0.35, bc="T_Traffic_PatrolDecal_BC", masked=True),
    ]

    # ---- track_kit/roadside (rs_lib.py MATS + manifest table); slot names are unique to this kit.
    T += [
        surf(n("M_ArcadeSign"), (1.0, 1.0, 1.0), 0.4, bc="T_ArcadeSign_150_BC", emis=3.0, efrombase=1.0),
        surf(n("M_BarrierStripe"), (1.0, 1.0, 1.0), 0.55, bc="T_BarrierStripe_BC"),
        screen(n("M_BillboardScreen"), ["T_Ad_NitroOil_BC", "T_Ad_Kravix_BC", "T_Ad_ZoomyoRamen_BC"], 5.0),
        screen("MI_W_BillboardScreen_B", ["T_Ad_Qyvrex_BC", "T_Ad_RiftWave_BC", "T_Ad_Vyloft_BC"], 5.0),
        surf(n("M_ChainLink"), (1.0, 1.0, 1.0), 0.4, 0.8, bc="T_ChainLink_BC", masked=True),
        surf(n("M_Checker"), (1.0, 1.0, 1.0), 0.5, bc="T_Checker_BC"),
        neon(n("M_CheckpointPanel"), (1.0, 1.0, 1.0), 12.0, etex="T_CheckpointPanel_E"),
        neon(n("M_ChevronSign"), AMBER, 8.0, emask="T_ChevronSign_M"),
        surf(n("M_Concrete"), (1.0, 1.0, 1.0), 1.0, bc=RS_CONC[0], n=RS_CONC[1], orm=RS_CONC[2], wet=True),
        surf(n("M_ConcreteDark"), (0.32, 0.34, 0.40), 1.0, bc=RS_CONC[0], n=RS_CONC[1], orm=RS_CONC[2], wet=True),
        mi(n("M_CrowdCard"), "M_Apex_Crowd", None, None, {"CrowdTex": "T_CrowdCards_BC"}),
        surf(n("M_FenceBanner"), (1.0, 1.0, 1.0), 0.6, bc="T_FenceBanner_BC", emis=1.2, efrombase=1.0),
        neon(n("M_FloodLight"), (0.9, 0.95, 1.0), 60.0),
        surf(n("M_GantrySign"), (1.0, 1.0, 1.0), 0.45, bc="T_GantrySign_BC", emis=2.4, efrombase=1.0,
             emask="T_GantrySign_M"),
        glass(n("M_Glass"), (0.04, 0.07, 0.1), 0.28, 0.05),
        surf(n("M_HazardStripe"), (1.0, 1.0, 1.0), 0.5, bc="T_HazardStripe_BC"),
        holo(n("M_HoloRing"), CYAN, 10.0, pan=0.25, flicker=0.15, scan=0.0, band=1.0, bands=6.0),
        screen(n("M_LEDScreen"), ["T_LEDScreen_Start_E"], 12.0, scan=0.08),
        screen(n("M_LEDScreenStrip"), ["T_LEDScreen_Lap_E", "T_LEDScreen_Sector_E"], 12.0, period=6.0, scan=0.08),
        neon(n("M_NeonAmber"), AMBER, 20.0),
        neon(n("M_NeonCyan"), CYAN, 30.0),
        neon(n("M_NeonMagenta"), MAGENTA, 30.0),
        neon(n("M_NeonViolet"), VIOLET, 30.0),
        surf(n("M_PlasticRed"), "#D11A22", 0.4),
        surf(n("M_PlasticWhite"), (0.82, 0.82, 0.8), 0.4),
        surf(n("M_PlasticYellow"), "#F2B705", 0.4),
        surf(n("M_Reflector"), (0.2, 0.1, 0.0), 0.3, emis=1.5, emis_color=AMBER),
        surf(n("M_Rubber"), (0.018, 0.018, 0.02), 0.82),
        surf(n("M_Seat"), "#1E3FAE", 0.45),
        surf(n("M_SeatAccent"), "#B0127F", 0.45),
        neon(n("M_ShortcutSign"), (1.0, 1.0, 1.0), 8.0, etex="T_ShortcutSign_R_E"),
        # Start lights: standby glow only; the race-start sequence needs a MID driven from C++.
        neon(n("M_StartLightGreen"), (0.1, 1.0, 0.3), 0.5),
        neon(n("M_StartLightRed"), (1.0, 0.03, 0.02), 3.0),
        surf(n("M_SteelDark"), (0.035, 0.04, 0.05), 0.42, 0.75),
        surf(n("M_SteelGalv"), (0.55, 0.57, 0.6), 0.36, 1.0),
        surf(n("M_SteelMid"), (0.16, 0.18, 0.21), 0.38, 0.8),
        surf(n("M_TirePaintRed"), "#C8142B", 0.6),
        surf(n("M_TirePaintWhite"), (0.8, 0.8, 0.8), 0.6),
        neon(n("M_TunnelLight"), (1.0, 0.9, 0.78), 40.0),
        surf(n("M_TunnelPanel"), (0.26, 0.3, 0.36), 0.28, 0.5),
        neon(n("M_TunnelSign"), (1.0, 1.0, 1.0), 8.0, etex="T_TunnelSigns_E"),
    ]

    # ---- track_kit/road (+ ramps): group-qualified (M_Road, M_Curb, M_Rim... collide with other kits).
    T += [
        surf(n("M_Road", ROAD), (1.0, 1.0, 1.0), 1.0, bc=ASPHALT[0], n=ASPHALT[1], orm=ASPHALT[2], wet=True),
        surf(n("M_RoadPaint", ROAD), (1.0, 1.0, 1.0), 0.32, bc="T_RoadMarkings_BC", masked=True),
        surf(n("M_Curb", ROAD), (1.0, 1.0, 1.0), 0.45, bc="T_Curb_BC", wet=True),
        surf(n("M_RoadEdge", ROAD), (1.0, 1.0, 1.0), 1.0, bc=TK_CONC[0], n=TK_CONC[1], orm=TK_CONC[2], wet=True),
        neon(n("M_NeonEdge", ROAD), CYAN, 18.0),
        neon(n("M_NeonEdgeMagenta", ROAD), MAGENTA, 18.0),
        neon(n("M_NeonEdgeAmber", ROAD), AMBER, 14.0),
        surf(n("M_BoostPad", ROAD), (1.0, 1.0, 1.0), 0.2, 0.6, bc="T_BoostPad_BC", emis=10.0, etex="T_BoostPad_E",
             pan=(0.0, -1.5)),
        surf(n("M_SteelPlate", ROAD), (1.0, 1.0, 1.0), 1.0, bc="T_SteelPlate_BC", n="T_SteelPlate_N",
             orm="T_SteelPlate_ORM", wet=True),
        surf(n("M_Hazard", ROAD), (1.0, 1.0, 1.0), 0.5, bc="T_HazardStripes_BC"),
        surf(n("M_Steel", ROAD), (0.06, 0.065, 0.08), 0.32, 0.75),
        surf(n("M_Rim", ROAD), (0.55, 0.56, 0.6), 0.3, 1.0),
        surf(n("M_Rubber", ROAD), (0.015, 0.015, 0.015), 0.7),
        surf(n("M_TrailerPaint", ROAD), (0.62, 0.64, 0.68), 0.38, 0.3),
        surf(n("M_TrailerAccent", ROAD), (0.30, 0.12, 0.85), 0.4),
        surf(n("M_Dirt", ROAD), (0.55, 0.42, 0.30), 1.0, bc=TK_CONC[0], n=TK_CONC[1], orm=TK_CONC[2], wet=True),
    ]

    # ---- environment/facades (only once that group is imported). The merged buildings are Nanite, so the glass
    # is an opaque dark mirror (Nanite has no translucency).
    fac = "environment_facades"
    T += [
        surf(n("M_FacadeTrim"), (1.0, 1.0, 1.0), 1.0, bc="T_Env_FacadeTrim_BC", n="T_Env_FacadeTrim_N",
             orm="T_Env_FacadeTrim_ORM", wet=True, req=fac),
        mi(n("M_FacadeInterior"), "M_Apex_FacadeInterior", {"EmissiveStrength": 3.0}, None,
           {"InteriorE": "T_Env_Interior_E", "InteriorM": "T_Env_Interior_M"},
           req=fac),
        surf(n("M_FacadeGlass"), "#0B1220", 0.04, 0.2, req=fac),
        mi(n("M_FacadeNeon"), "M_Apex_FacadeNeon", {"EmissiveStrength": 12.0}, None,
           {"FacadeNeonE": "T_Env_FacadeNeon_E"}, req=fac),
    ]

    # ---- environment/road_detail (only once its textures are imported).
    T += [
        mi(n("M_Road_Ribbon"), "M_Apex_Road",
           {"RibbonUVMode": 1.0, "EmissiveStrength": 0.0, "LineEmissive": 0.0, "Roughness": 0.35,
            "RoughnessReference": 0.35, "ColorReference": 0.04},
           {"Color": (0.04, 0.04, 0.04)}, None, {"UseRibbon": True}, req="tex:T_Road_Ribbon_BC"),
        surf(n("M_RoadDetail_Metal"), (1.0, 1.0, 1.0), 1.0, bc="T_RoadDetail_Metal_BC", n="T_RoadDetail_Metal_N",
             orm="T_RoadDetail_Metal_ORM", wet=True, req="tex:T_RoadDetail_Metal_BC"),
    ]
    return T


# ----------------------------------------------------------------------------------------- MI builder

def requirement_met(ctx, req):
    if not req:
        return True
    if req.startswith("tex:"):
        return ctx.imported.texture(req[4:]) is not None
    return ctx.imported.has_group(req)


def get_or_create_mi(name):
    path = "{}/{}".format(WORLD_DIR, name)
    if EAL.does_asset_exist(path):
        mic = EAL.load_asset(path)
        if not isinstance(mic, unreal.MaterialInstanceConstant):
            error("{} exists but is a {}, not a MaterialInstanceConstant; delete it and re-run".format(
                path, type(mic).__name__))
            return None
        MEL.clear_all_material_instance_parameters(mic)  # UE-API-CHECK: also clears static switch overrides
        return mic
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    mic = tools.create_asset(name, WORLD_DIR, unreal.MaterialInstanceConstant,
                             unreal.MaterialInstanceConstantFactoryNew())
    if mic is None:
        error("could not create {}".format(path))
    return mic


def parent_info(ctx, parent):
    info = ctx.masters.get(parent)
    if info is not None:
        return info
    # Materials built by apex_setup itself (M_Apex_Glass, M_Apex_Road when rebuilt here is recorded in masters).
    return {"path": asset_obj_path(BASE_DIR, parent), "tex": {}, "switches": set()}


def set_switch(mic, name, value):
    fn = getattr(MEL, "set_material_instance_static_switch_parameter_value", None)  # UE-API-CHECK: 5.x MEL function
    if fn is None:
        error("MaterialEditingLibrary.set_material_instance_static_switch_parameter_value is missing; "
              "{} keeps the parent's {}".format(mic.get_name(), name))
        return False
    return fn(mic, name, bool(value)) is not False


def build_mi(ctx, spec):
    name = spec["name"]
    if not requirement_met(ctx, spec["req"]):
        log("  skip {} (needs {})".format(name, spec["req"]))
        return None
    info = parent_info(ctx, spec["parent"])
    parent = EAL.load_asset(info["path"])
    if parent is None:
        error("{}: parent {} not found".format(name, info["path"]))
        return False
    mic = get_or_create_mi(name)
    if mic is None:
        return False
    MEL.set_material_instance_parent(mic, parent)
    ok = True

    for pname, value in spec["s"].items():
        if MEL.set_material_instance_scalar_parameter_value(mic, pname, float(value)) is False:
            warn("{}: scalar {} not found on {}".format(name, pname, spec["parent"]))
    for pname, value in spec["v"].items():
        if MEL.set_material_instance_vector_parameter_value(mic, pname, lc(value)) is False:
            warn("{}: vector {} not found on {}".format(name, pname, spec["parent"]))

    switches = dict(spec["sw"])
    for pname, tex_name in spec["t"].items():
        sw = TEX_SWITCH.get(pname)
        tex = ctx.imported.texture(tex_name)
        usable = tex is not None and pname in info["tex"]
        if usable:
            want = info["tex"][pname]
            have = sampler_for(tex)
            if want is not None and have is not None and want != have:
                warn("{}: {} has sampler {} but {}.{} expects {}; texture skipped".format(
                    name, tex_name, have, spec["parent"], pname, want))
                usable = False
        if usable:
            MEL.set_material_instance_texture_parameter_value(mic, pname, tex)
        elif tex is None:
            missing(ctx, "{}: texture {} not imported; {} uses its constant fallback".format(name, tex_name, pname))
        elif pname not in info["tex"]:
            warn("{}: {} is not a texture parameter on {} (its default texture was missing at build time)".format(
                name, pname, spec["parent"]))
        if sw:
            switches[sw] = usable

    if spec["screens"]:
        found = [ctx.imported.texture(t) for t in spec["screens"]]
        found = [t for t in found if t is not None]
        if len(found) < len(spec["screens"]):
            missing(ctx, "{}: {} of {} screen textures imported".format(name, len(found), len(spec["screens"])))
        for i, tex in enumerate(found[:3]):
            pname = ("TexA", "TexB", "TexC")[i]
            if pname in info["tex"]:
                MEL.set_material_instance_texture_parameter_value(mic, pname, tex)
        MEL.set_material_instance_scalar_parameter_value(mic, "NumTex", float(max(1, min(3, len(found)))))

    for sname, value in switches.items():
        if sname not in info["switches"]:
            if value:
                warn("{}: static switch {} not on {}".format(name, sname, spec["parent"]))
            continue
        if not set_switch(mic, sname, value):
            warn("{}: could not set static switch {}".format(name, sname))

    try:
        MEL.update_material_instance(mic)
    except Exception as exc:  # noqa: BLE001
        warn("{}: update_material_instance raised {}".format(name, exc))
    path = "{}/{}".format(WORLD_DIR, name)
    if not EAL.save_asset(path, only_if_is_dirty=False):
        error("save failed for {}".format(path))
        ok = False
    if ok:
        ctx.created_mis.add(name)
    return ok


# ----------------------------------------------------------------------------------------- coverage report

def is_world_group(group):
    return not any(group == p or group.startswith(p) for p in NON_WORLD_GROUP_PREFIXES)


def mi_exists(ctx, name):
    return name in ctx.created_mis or EAL.does_asset_exist("{}/{}".format(WORLD_DIR, name))


def coverage_report(ctx):
    log("coverage: material slots in imported_assets.json without a MI_W_* (registry lookup "
        "MI_W_<group>__<slot> -> MI_W_<slot>)")
    if not ctx.imported.assets:
        log("  (no imported_assets.json: nothing to check)")
        return
    missing = {}
    other = {}
    covered = 0
    for group, asset, slots in ctx.imported.mesh_slots():
        for slot in slots:
            if mi_exists(ctx, slot_mi_name(slot, group)) or mi_exists(ctx, slot_mi_name(slot)):
                covered += 1
                continue
            bucket = missing if is_world_group(group) else other
            bucket.setdefault(group, {}).setdefault(slot, []).append(asset)
    total_missing = sum(len(v) for v in missing.values())
    log("  world slots covered: {} uses; missing: {} distinct slots".format(covered, total_missing))
    for group in sorted(missing):
        for slot in sorted(missing[group]):
            assets = missing[group][slot]
            log("  MISSING {:<22} {:<28} -> {} or {}  (used by {}{})".format(
                group, slot, slot_mi_name(slot, group), slot_mi_name(slot), ", ".join(assets[:3]),
                " +{}".format(len(assets) - 3) if len(assets) > 3 else ""))
    for group in sorted(other):
        log("  (not bound by the world registry) {}: {}".format(group, ", ".join(sorted(other[group]))))
    if ctx.imported.missing:
        log("  textures referenced but not imported: {}".format(", ".join(sorted(ctx.imported.missing))))


# ----------------------------------------------------------------------------------------- entry point

def run(setup_module=None):
    """Build the world materials. setup_module = the running apex_setup, as a module or its globals() dict
    (shares its ERRORS/WARNINGS lists, so the setup summary and exit status include this step)."""
    global S
    standalone = setup_module is None
    if standalone:
        import apex_setup as setup_module  # noqa: F811 - imported as a module, so its main() does not run
    if isinstance(setup_module, dict):
        setup_module = types.SimpleNamespace(**setup_module)
    S = setup_module
    log("world materials starting")
    for folder in (BASE_DIR, WORLD_DIR):
        if not EAL.does_directory_exist(folder):
            EAL.make_directory(folder)

    ctx = Ctx()
    try:
        ctx.mpc = build_mpc(ctx)
    except Exception as exc:  # noqa: BLE001
        error("MPC: {}\n{}".format(exc, traceback.format_exc()))
        ctx.mpc = None

    # M_Apex_Road keeps its path and parameter names (AApexTrack makes MIDs from it).
    built = 0
    total = 1
    if build_master(ctx, "M_Apex_Road", build_road, folder=BASE_DIR):
        built += 1
    for name, builder, group in MASTERS:
        if group and not ctx.imported.has_group(group):
            log("material {}: skipped ({} not imported)".format(name, group))
            continue
        total += 1
        if build_master(ctx, name, builder):
            built += 1
    log("world masters: {}/{} built cleanly".format(built, total))

    # M_Apex_Glass comes from apex_setup and has no texture parameters or switches.
    ctx.masters.setdefault("M_Apex_Glass", {"path": asset_obj_path(BASE_DIR, "M_Apex_Glass"), "tex": {},
                                            "switches": set()})
    made = 0
    attempted = 0
    for spec in mi_table():
        try:
            res = build_mi(ctx, spec)
        except Exception as exc:  # noqa: BLE001
            error("{}: {}\n{}".format(spec["name"], exc, traceback.format_exc()))
            res = False
        if res is None:
            continue
        attempted += 1
        if res:
            made += 1
    log("world material instances: {}/{} saved".format(made, attempted))

    try:
        coverage_report(ctx)
    except Exception as exc:  # noqa: BLE001
        warn("coverage report failed: {}".format(exc))

    if standalone:
        if S.ERRORS:
            unreal.log_error("APEX_WORLD_MATERIALS: FAILED ({} errors)".format(len(S.ERRORS)))
            raise RuntimeError("apex_world_materials failed with {} errors".format(len(S.ERRORS)))
        unreal.log("APEX_WORLD_MATERIALS: OK ({} warnings)".format(len(S.WARNINGS)))
    return ctx


if __name__ == "__main__":
    run()
