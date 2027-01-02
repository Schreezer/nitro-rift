"""What a surface is made of, seen from close by: scratched metal, gritty stone, grained leather.

One custom node for every master that needs it (apex_car_materials.py, apex_world_materials.py, apex_city_kit_materials.py). It lays a
tiling detail picture (Game/SourceArt/SurfaceDetail/build_detail.py) over the mesh by its position in centimetres, so it needs no
UVs, turns its height into a normal and hands back how rubbed and how scratched the spot is. Nothing is sampled once a pixel is
wider than the detail: far surfaces cost and look what they did.
"""
import os

import unreal

EAL = unreal.EditorAssetLibrary
DETAIL_DIR = "/Game/NeonApex/Materials/Detail"
TEXTURES = ("T_Surf_Metal", "T_Surf_Stone", "T_Surf_Leather")
_CACHE = {}

# Inputs: P (cm) and N (that space's geometric normal), Tex, Tile (cm across one repeat), Depth (cm of relief), Amount.
# Returns (normal offset x, y in tangent space, wear 0..1, bare / pit / crease 0..1). %TO_WORLD% takes the slope to world space.
_LOOKUP = r"""
float3 px = ddx(P), py = ddy(P);
float footprint = max(length(px), length(py));              // cm per pixel
float seen = Amount * saturate(1.25 - footprint * %FADE% / Tile);
if (seen <= 0.003) { return float4(0.0, 0.0, 0.5, 0.0); }
float3 a = abs(N);
float2 uv, dx, dy;
float3 T, B;
if (a.z >= max(a.x, a.y)) { uv = P.xy; dx = px.xy; dy = py.xy; T = float3(1, 0, 0); B = float3(0, 1, 0); }
else if (a.x >= a.y)      { uv = P.yz; dx = px.yz; dy = py.yz; T = float3(0, 1, 0); B = float3(0, 0, 1); }
else                      { uv = P.xz; dx = px.xz; dy = py.xz; T = float3(1, 0, 0); B = float3(0, 0, 1); }
uv /= Tile; dx /= Tile; dy /= Tile;
float o = max(1.0 / 1024.0, footprint / Tile);
"""
_SAMPLE = r"""
{
    float3 c = %TEX%.SampleGrad(%TEX%Sampler, uv, dx, dy).rgb;
    float hu = %TEX%.SampleGrad(%TEX%Sampler, uv + float2(o, 0.0), dx, dy).r;
    float hv = %TEX%.SampleGrad(%TEX%Sampler, uv + float2(0.0, o), dx, dy).r;
    s = c; g = float2(hu - c.r, hv - c.r) * (%DEPTH% / (o * Tile));
}
"""
_RESULT = r"""
float3 slope = (T * g.x + B * g.y) * seen;
slope -= N * dot(slope, N);
float3 t = TransformWorldVectorToTangent(Parameters.TangentToWorld, %TO_WORLD%);
return float4(-t.xy, lerp(0.5, s.g, seen), s.b * seen);
"""


def _code(local, two, fade=170.0):
    """fade: gone by 1.25 / fade of the picture per pixel. Fine scratches need 170; coarse grain still resolves at 80."""
    world = "TransformLocalVectorToWorld(Parameters, slope)" if local else "slope"
    body = _LOOKUP.replace("%FADE%", str(fade)) + "float3 s; float2 g;\n"
    if two:
        body += "if (Metal > 0.4)" + _SAMPLE.replace("%TEX%", "MetalTex").replace("%DEPTH%", "MetalDepth")
        body += "else" + _SAMPLE.replace("%TEX%", "Tex").replace("%DEPTH%", "Depth")
    else:
        body += _SAMPLE.replace("%TEX%", "Tex").replace("%DEPTH%", "Depth")
    return body + _RESULT.replace("%TO_WORLD%", world)


TWO_WORLD = _code(False, True)
FLAT_NORMAL = "return normalize(float3(D.xy, 1.0));"
NORMAL = "return normalize(float3(Base.xy / max(Base.z, 0.05) + D.xy, 1.0));"


def texture(name):
    """Loads a detail picture, importing it first when it is missing or older than its source."""
    if name in _CACHE:
        return _CACHE[name]
    root = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())
    src = os.path.join(root, "SourceArt", "SurfaceDetail", name + ".png")
    path = "{}/{}".format(DETAIL_DIR, name)
    disk = os.path.join(root, "Content", path[len("/Game/"):] + ".uasset")
    if os.path.isfile(src) and (not os.path.isfile(disk) or os.path.getmtime(disk) < os.path.getmtime(src)):
        task = unreal.AssetImportTask()
        for key, value in (("filename", src), ("destination_path", DETAIL_DIR), ("destination_name", name), ("automated", True),
                           ("replace_existing", True), ("save", False)):
            task.set_editor_property(key, value)
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        tex = unreal.load_asset(path)
        if tex is not None:
            tex.set_editor_property("srgb", False)
            tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
            tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_WORLD)
            EAL.save_asset(path, only_if_is_dirty=False)
    tex = unreal.load_asset(path)
    if tex is None:
        raise RuntimeError("{} is missing: run SourceArt/SurfaceDetail/build_detail.py".format(name))
    _CACHE[name] = tex
    return tex


def _object(g, name, x, y):
    return g.expr(unreal.MaterialExpressionTextureObject, x, y, texture=texture(name), sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)


def on_part(g, kind, tile, depth, amount=1.0, x=-1500, y=1500, fade=170.0):
    """Detail for a car part (apex_setup.Graph): fixed to the mesh, so it turns with a wheel. Returns the float4 node."""
    local = g.expr(unreal.MaterialExpressionLocalPosition, x, y)
    vn = g.expr(unreal.MaterialExpressionVertexNormalWS, x, y + 100)
    ln = g.expr(unreal.MaterialExpressionTransform, x + 200, y + 100,
                transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD,
                transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_LOCAL)
    g.link_any(vn, "", ln, ("Input", ""))
    return g.custom("SurfaceDetail", _code(True, False, fade),
                    [("P", local), ("N", ln), ("Tex", _object(g, kind, x, y + 200)),
                     ("Tile", g.scalar("DetailTile", tile, x, y + 300, "Detail")), ("Depth", g.scalar("DetailDepth", depth, x, y + 400, "Detail")),
                     ("Amount", g.scalar("DetailAmount", amount, x, y + 500, "Detail"))], 4, x + 500, y)


def in_world(w, metal, amount=1.0):
    """Detail for a standing thing (apex_world_materials.W): metal where the surface is metal, stone elsewhere."""
    return w.custom("SurfaceDetail", TWO_WORLD,
                    [("P", w.wp()), ("N", w.vnormal()), ("Metal", metal), ("MetalTex", _object(w.g, "T_Surf_Metal", *w.pos(4))),
                     ("Tex", _object(w.g, "T_Surf_Stone", *w.pos(4))), ("Tile", w.scalar("DetailTile", 110.0)),
                     ("MetalDepth", w.scalar("DetailMetalDepth", 0.035)), ("Depth", w.scalar("DetailStoneDepth", 0.11)),
                     ("Amount", w.scalar("DetailAmount", amount))], 4, col=2)


# Rubbed metal is dull, a scratch is rough and shows bright bare metal; dust dulls stone and its pits are dark.
WORLD_ROUGH = r"""
float metal = saturate(R + (D.z - 0.5) * 0.34 + D.w * 0.16);
float stone = saturate(R + (D.z - 0.5) * 0.20 + D.w * 0.12);
return max(Metal > 0.4 ? metal : stone, 0.04);
"""
WORLD_BASE = "return C * (Metal > 0.4 ? 1.0 + 0.55 * D.w - 0.16 * (D.z - 0.5) : (1.0 - 0.55 * D.w) * (1.0 + 0.22 * (D.z - 0.5)));"


def finish_world(w, base, rough, metal, normal, amount=1.0):
    """(base, roughness, normal) of a world master with the detail laid over them."""
    d = in_world(w, metal, amount)
    return (w.custom("DetailBase", WORLD_BASE, [("C", base), ("D", d), ("Metal", metal)], 3, col=1),
            w.custom("DetailRoughness", WORLD_ROUGH, [("R", rough), ("D", d), ("Metal", metal)], 1, col=1),
            w.custom("DetailNormal", NORMAL, [("Base", normal), ("D", d)], 3, col=1))
