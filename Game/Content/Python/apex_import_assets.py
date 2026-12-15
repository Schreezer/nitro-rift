"""NEON APEX asset importer: assets-src/manifest.json -> /Game/NeonApex/Imported/... (Unreal Editor Python).

Reads the asset repo's manifest, imports meshes (FBX, GLB, GLTF, OBJ) and textures (PNG, JPG, TGA, EXR,
HDR) into /Game/NeonApex/Imported/<category>/<id>, then writes Game/Content/NeonApex/Data/imported_assets.json:

    {
      "version": 1,
      "cars":        {"<car_id>": {"body": "/Game/...SM_X_Body.SM_X_Body", "wheel": "...", "wheel_r": "...",
                                    "body_lods": 3, "scale": 1.0, "meta": {...car.json...}}},
      "props":       {"<id>": "/Game/..."},
      "environment": {"<id>": "/Game/..."},
      "track":       {"<id>": "/Game/..."},
      "vfx":         {"<id>": "/Game/..."},
      "ui":          {"<id>": "/Game/..."},
      "textures":    {"<id>": "/Game/..."},
      "other":       {"<id>": "/Game/..."}
    }

The C++ side (ApexCatalog) maps cars/<car_id>/body|wheel onto FApexCarSpec::BodyMesh/WheelMesh.

The manifest schema is owned by the asset thread, so the reader is tolerant. Accepted shapes:
  * a list of entries, or {"assets": [...]}, or {"<category>": [...]}, or {"<id>": {...entry...}}
  * entry fields (first match wins):
      id / name / asset / key                 asset id
      category / type / kind / group          car | wheel | prop | environment | track | ui | vfx | texture
      path / file / files / src / source / mesh / model / fbx / glb / gltf / obj / texture / textures
                                              file(s) relative to assets-src (string, list, or {"fbx": ...})
      body / wheel / wheel_r                  per-part files for a car entry
      lods                                    extra LOD files for the body mesh
      scale                                   uniform import scale (default 1.0; FBX exports are already cm)
      car_id / car / vehicle                  which game car a body/wheel belongs to
      role / part                             body | wheel | wheel_r
      status                                  "wip"/"draft"/"todo"/"broken" entries are skipped (see --include-wip)

It never writes inside assets-src: everything goes into /Game (the project's Content folder) and the JSON.

Run headless (scripts/setup_content.sh does this):
  UnrealEditor-Cmd Game/NeonApex.uproject -run=pythonscript -script="<abs path>/apex_import_assets.py" -unattended

Options come from environment variables (inherited by the editor process) or, when run as
"-script=\"apex_import_assets.py --flag\"", from argv:
  APEX_ASSETS_SRC=<dir>     asset repo root (default <repo>/assets-src)
  APEX_IMPORT_SCAN=1        --scan          no manifest.json: scan assets-src/cars/<id>/ for SM_*_Body/Wheel FBX
  APEX_IMPORT_WIP=1         --include-wip   import entries whose status is wip/draft
  APEX_IMPORT_FRESH=1       --fresh         drop previous imported_assets.json entries instead of merging
  APEX_IMPORT_NO_LODS=1     --no-lods       skip importing SM_*_LODn files into body LOD slots
  APEX_LEGACY_FBX=1         --legacy-fbx    force the legacy FBX importer (disables Interchange FBX for this run)
                            --dry-run       print the plan only (also works outside Unreal: python3 apex_import_assets.py --dry-run)
                            --alias src=dst map an asset-repo car id to a game car id (repeatable)

Last log line: "APEX_IMPORT: OK ..." or "APEX_IMPORT: FAILED (<n> errors)".
"""

import datetime
import json
import os
import re
import sys
import traceback

try:
    import unreal  # noqa: F401
    IN_UNREAL = True
except ImportError:
    unreal = None
    IN_UNREAL = False

PREFIX = "[apex_import]"
IMPORT_ROOT = "/Game/NeonApex/Imported"

MESH_EXTS = {".fbx", ".glb", ".gltf", ".obj"}
TEXTURE_EXTS = {".png", ".jpg", ".jpeg", ".tga", ".exr", ".hdr", ".bmp", ".psd"}
FILE_KEYS = ("path", "file", "files", "src", "source", "mesh", "meshes", "model", "fbx", "glb", "gltf", "obj",
             "texture", "textures")
ROLE_KEYS = {"body": "body", "body_mesh": "body", "wheel": "wheel", "wheel_mesh": "wheel", "wheel_l": "wheel",
             "wheel_r": "wheel_r", "wheel_right": "wheel_r", "wheelr": "wheel_r"}
ID_KEYS = ("id", "name", "asset", "key", "slug")
CATEGORY_KEYS = ("category", "type", "kind", "group", "class")
CAR_KEYS = ("car_id", "car", "vehicle", "vehicle_id")
SKIP_STATUS = {"wip", "draft", "todo", "broken", "blocked", "missing"}
META_KEYS = {"version", "schema", "generated", "updated", "conventions", "notes", "license", "licenses",
             "sources", "third_party", "units", "author", "description", "title"}

CATEGORY_ALIASES = {
    "car": "car", "cars": "car", "vehicle": "car", "vehicles": "car", "body": "car",
    "wheel": "wheel", "wheels": "wheel", "tire": "wheel", "tyre": "wheel",
    "prop": "prop", "props": "prop",
    "environment": "environment", "env": "environment", "building": "environment", "buildings": "environment",
    "scenery": "environment", "sky": "environment", "hdri": "environment",
    "track": "track", "track_kit": "track", "trackkit": "track", "road": "track", "tracks": "track",
    "ui": "ui", "hud": "ui", "icon": "ui", "icons": "ui", "logo": "ui",
    "vfx": "vfx", "fx": "vfx", "particle": "vfx", "particles": "vfx",
    "texture": "texture", "textures": "texture", "material": "texture", "materials": "texture",
}
# Output JSON section per category.
SECTION = {"car": "cars", "wheel": "cars", "prop": "props", "environment": "environment", "track": "track",
           "ui": "ui", "vfx": "vfx", "texture": "textures", "other": "other"}

# Game car ids (ApexCatalog) and words that identify them in asset-repo ids.
GAME_CARS = {
    "sparrow": ("sparrow",), "bulldog": ("bulldog",), "kestrel": ("kestrel",),
    "hexrunner": ("hexrunner", "hex"), "vanta": ("vanta", "spectre"), "ironclad": ("ironclad", "tempest"),
    "novazero": ("novazero", "nova"), "phantomx": ("phantomx", "phantom", "apexx"),
}

ERRORS = []
WARNINGS = []


# ----------------------------------------------------------------------------------------- logging / options

def log(msg):
    if IN_UNREAL:
        unreal.log("{} {}".format(PREFIX, msg))
    else:
        print("{} {}".format(PREFIX, msg))


def warn(msg):
    WARNINGS.append(msg)
    if IN_UNREAL:
        unreal.log_warning("{} WARNING: {}".format(PREFIX, msg))
    else:
        print("{} WARNING: {}".format(PREFIX, msg))


def error(msg):
    ERRORS.append(msg)
    if IN_UNREAL:
        unreal.log_error("{} ERROR: {}".format(PREFIX, msg))
    else:
        print("{} ERROR: {}".format(PREFIX, msg))


def env_flag(name):
    return os.environ.get(name, "").strip().lower() in ("1", "true", "yes", "on")


class Options(object):
    def __init__(self, argv):
        self.scan = env_flag("APEX_IMPORT_SCAN") or "--scan" in argv
        self.include_wip = env_flag("APEX_IMPORT_WIP") or "--include-wip" in argv
        self.fresh = env_flag("APEX_IMPORT_FRESH") or "--fresh" in argv
        self.lods = not (env_flag("APEX_IMPORT_NO_LODS") or "--no-lods" in argv)
        self.legacy_fbx = env_flag("APEX_LEGACY_FBX") or "--legacy-fbx" in argv
        self.dry_run = "--dry-run" in argv or not IN_UNREAL
        self.aliases = {}
        for i, arg in enumerate(argv):
            value = None
            if arg == "--alias" and i + 1 < len(argv):
                value = argv[i + 1]
            elif arg.startswith("--alias="):
                value = arg.split("=", 1)[1]
            if value and "=" in value:
                src, dst = value.split("=", 1)
                self.aliases[norm_id(src)] = norm_id(dst)


# ----------------------------------------------------------------------------------------- paths

def resolve_paths():
    """(project_dir, repo_dir, assets_src, output_json) as absolute OS paths."""
    if IN_UNREAL:
        project_dir = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())
    else:
        # <repo>/Game/Content/Python/apex_import_assets.py
        project_dir = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
    project_dir = os.path.normpath(project_dir)
    repo_dir = os.path.dirname(project_dir)
    assets_src = os.path.normpath(os.environ.get("APEX_ASSETS_SRC") or os.path.join(repo_dir, "assets-src"))
    output = os.path.join(project_dir, "Content", "NeonApex", "Data", "imported_assets.json")
    return project_dir, repo_dir, assets_src, output


def is_inside(path, root):
    path = os.path.realpath(path)
    root = os.path.realpath(root)
    return path == root or path.startswith(root + os.sep)


def norm_id(text):
    return re.sub(r"[^a-z0-9]+", "", str(text).lower())


def safe_name(text):
    """Valid Unreal package path segment."""
    s = re.sub(r"[^A-Za-z0-9_]+", "_", str(text)).strip("_")
    return s or "asset"


def normalize_category(value):
    if value is None:
        return None
    return CATEGORY_ALIASES.get(str(value).strip().lower().replace("-", "_").replace(" ", "_"))


def map_car_id(raw, aliases):
    """Asset-repo car id -> game car id when it clearly names one; otherwise the normalised raw id."""
    n = norm_id(raw)
    if n in aliases:
        return aliases[n]
    if n in GAME_CARS:
        return n
    for game_id, words in GAME_CARS.items():
        if any(w in n for w in words):
            return game_id
    return n


# ----------------------------------------------------------------------------------------- manifest reading

class Entry(object):
    def __init__(self, asset_id, category, files, scale, car_id, status, raw):
        self.id = asset_id
        self.category = category
        self.files = files            # list of (abs_path, role_hint or None)
        self.scale = scale
        self.car_id = car_id
        self.status = status
        self.raw = raw

    def __repr__(self):
        return "Entry({}, {}, car={}, files={})".format(self.id, self.category, self.car_id,
                                                         [os.path.basename(f) for f, _ in self.files])


def first(d, keys):
    for k in keys:
        if k in d and d[k] not in (None, ""):
            return d[k]
    return None


def looks_like_entry(d):
    if not isinstance(d, dict):
        return False
    for key in FILE_KEYS + tuple(ROLE_KEYS.keys()) + ("lods",):
        v = d.get(key)
        if isinstance(v, str) and v:
            return True
        if isinstance(v, list) and any(isinstance(x, (str, dict)) for x in v):
            return True
        if isinstance(v, dict) and any(isinstance(x, str) for x in v.values()):
            return True
    return False


def collect_raw_entries(data):
    """Walk any reasonable manifest layout and return (entry_dict, category_hint, key_hint) tuples."""
    found = []

    def walk(obj, cat_hint, key_hint):
        if isinstance(obj, list):
            for item in obj:
                walk(item, cat_hint, None)
        elif isinstance(obj, dict):
            if looks_like_entry(obj):
                found.append((obj, cat_hint, key_hint))
                return
            for k, v in obj.items():
                if str(k).lower() in META_KEYS or not isinstance(v, (list, dict)):
                    continue
                cat = normalize_category(k)
                walk(v, cat or cat_hint, None if cat else k)

    walk(data, None, None)
    return found


def file_values(value):
    """Flatten a file field into a list of (path_string, role_hint)."""
    out = []
    if isinstance(value, str):
        out.append((value, None))
    elif isinstance(value, list):
        for item in value:
            if isinstance(item, str):
                out.append((item, None))
            elif isinstance(item, dict):
                p = first(item, ("path", "file", "src", "source"))
                if isinstance(p, str):
                    role = item.get("role") or item.get("part")
                    out.append((p, ROLE_KEYS.get(str(role).lower()) if role else None))
    elif isinstance(value, dict):
        for k, v in value.items():
            if isinstance(v, str):
                out.append((v, ROLE_KEYS.get(str(k).lower())))
    return out


def resolve_file(path_str, assets_src, manifest_dir):
    if os.path.isabs(path_str):
        candidates = [path_str]
    else:
        candidates = [os.path.join(assets_src, path_str), os.path.join(manifest_dir, path_str)]
    for c in candidates:
        c = os.path.normpath(c)
        if os.path.exists(c):
            return c
    return None


def expand_dir(path):
    """A directory entry means: its meshes and textures (plus a textures/ subfolder)."""
    files = []
    for root in (path, os.path.join(path, "textures")):
        if not os.path.isdir(root):
            continue
        for name in sorted(os.listdir(root)):
            full = os.path.join(root, name)
            ext = os.path.splitext(name)[1].lower()
            if os.path.isfile(full) and (ext in MESH_EXTS or ext in TEXTURE_EXTS):
                files.append(full)
    return files


def guess_category_from_path(path, assets_src):
    rel = os.path.relpath(path, assets_src).replace("\\", "/").lower()
    top = rel.split("/", 1)[0]
    cat = normalize_category(top)
    if cat:
        return cat
    if os.path.splitext(path)[1].lower() in TEXTURE_EXTS:
        return "texture"
    return None


def car_folder_id(path, assets_src):
    rel = os.path.relpath(path, assets_src).replace("\\", "/").split("/")
    if len(rel) >= 2 and rel[0].lower() == "cars":
        return rel[1]
    return None


def parse_entry(raw, cat_hint, key_hint, assets_src, manifest_dir, opts):
    asset_id = first(raw, ID_KEYS) or key_hint
    had_id = bool(asset_id)
    files = []
    for key in FILE_KEYS:
        if key in raw:
            files.extend(file_values(raw[key]))
    for key, role in ROLE_KEYS.items():
        v = raw.get(key)
        if isinstance(v, str):
            files.append((v, role))
        elif isinstance(v, (list, dict)):
            files.extend((p, role) for p, _ in file_values(v))
    lods = raw.get("lods")
    if lods is not None:
        files.extend((p, "lod") for p, _ in file_values(lods))

    resolved = []
    seen = set()
    for path_str, role in files:
        full = resolve_file(path_str, assets_src, manifest_dir)
        if full is None:
            warn("{}: file not found: {}".format(asset_id or "?", path_str))
            continue
        expanded = expand_dir(full) if os.path.isdir(full) else [full]
        for f in expanded:
            if f not in seen:
                seen.add(f)
                resolved.append((f, role))

    category = normalize_category(first(raw, CATEGORY_KEYS)) or cat_hint
    if category is None and resolved:
        category = guess_category_from_path(resolved[0][0], assets_src)
    category = category or "other"

    if not asset_id and resolved:
        asset_id = os.path.splitext(os.path.basename(resolved[0][0]))[0]
    asset_id = str(asset_id or "unnamed")

    scale = raw.get("scale", raw.get("import_scale", 1.0))
    try:
        if isinstance(scale, (list, tuple)):
            scale = float(scale[0])
        scale = float(scale)
    except (TypeError, ValueError):
        warn("{}: bad scale {!r}, using 1.0".format(asset_id, scale))
        scale = 1.0

    car_raw = first(raw, CAR_KEYS)
    if car_raw is None and category in ("car", "wheel"):
        # Explicit entry id first ("kestrel_body" -> "kestrel"), then the cars/<folder>/ name.
        stripped = re.sub(r"(?i)[_\-]?(body|wheel[_\-]?r?|wheels)$", "", asset_id) if had_id else ""
        folder = car_folder_id(resolved[0][0], assets_src) if resolved else None
        car_raw = stripped or folder or asset_id
    car_id = map_car_id(car_raw, opts.aliases) if car_raw else None

    role = raw.get("role") or raw.get("part")
    if role:
        r = ROLE_KEYS.get(str(role).lower())
        resolved = [(f, rh or r) for f, rh in resolved]

    status = str(raw.get("status", "")).strip().lower()
    return Entry(asset_id, category, resolved, scale, car_id, status, raw)


def scan_cars(assets_src, opts):
    """Fallback when there is no manifest.json: one entry per assets-src/cars/<id>/ folder."""
    entries = []
    cars_dir = os.path.join(assets_src, "cars")
    if not os.path.isdir(cars_dir):
        return entries
    for folder in sorted(os.listdir(cars_dir)):
        d = os.path.join(cars_dir, folder)
        if not os.path.isdir(d):
            continue
        files = []
        for name in sorted(os.listdir(d)):
            if name.lower().endswith(".fbx") and name.startswith("SM_"):
                files.append((os.path.join(d, name), None))
        if not files:
            glbs = [n for n in sorted(os.listdir(d)) if n.lower().endswith((".glb", ".gltf"))]
            files = [(os.path.join(d, n), "body") for n in glbs[:1]]
        if files:
            entries.append(Entry(folder, "car", files, 1.0, map_car_id(folder, opts.aliases), "", {}))
    return entries


def load_entries(assets_src, opts):
    manifest = os.path.join(assets_src, "manifest.json")
    if not os.path.isfile(manifest):
        if opts.scan:
            warn("no manifest.json in {}; scanning cars/ folders (--scan)".format(assets_src))
            return scan_cars(assets_src, opts)
        warn("no manifest.json in {} yet; nothing to import (pass --scan / APEX_IMPORT_SCAN=1 to scan "
             "cars/<id>/ folders instead)".format(assets_src))
        return []
    try:
        with open(manifest, "r", encoding="utf-8") as fh:
            data = json.load(fh)
    except (OSError, ValueError) as exc:
        error("could not read {}: {}".format(manifest, exc))
        return []
    entries = []
    for raw, cat_hint, key_hint in collect_raw_entries(data):
        try:
            e = parse_entry(raw, cat_hint, key_hint, assets_src, os.path.dirname(manifest), opts)
        except Exception as exc:  # noqa: BLE001 - one bad entry must not stop the rest
            error("bad manifest entry {!r}: {}".format(raw, exc))
            continue
        if e.status in SKIP_STATUS and not opts.include_wip:
            log("skip {} (status {})".format(e.id, e.status))
            continue
        if not e.files:
            warn("skip {}: no importable files".format(e.id))
            continue
        entries.append(e)
    log("manifest: {} importable entries".format(len(entries)))
    return entries


# ----------------------------------------------------------------------------------------- planning

LOD_RE = re.compile(r"(?i)_LOD(\d+)$")


def file_role(path, hint):
    if hint:
        return hint
    stem = os.path.splitext(os.path.basename(path))[0].lower()
    if LOD_RE.search(stem) and not stem.endswith("_lod0"):
        return "lod"
    if re.search(r"wheel_?r$|wheelright$|_wheel_r_", stem):
        return "wheel_r"
    if "wheel" in stem or "tire" in stem or "tyre" in stem:
        return "wheel"
    if "body" in stem:
        return "body"
    return None


def plan_entry(entry):
    """Return (imports, lods): imports = [(path, role)], lods = [(base_role, lod_index, path)]."""
    meshes = [(f, r) for f, r in entry.files if os.path.splitext(f)[1].lower() in MESH_EXTS]
    textures = [(f, r) for f, r in entry.files if os.path.splitext(f)[1].lower() in TEXTURE_EXTS]

    # Skeletal meshes (SK_*) are for a future Chaos Vehicle path; the arcade vehicle uses static meshes.
    meshes = [(f, r) for f, r in meshes if not os.path.basename(f).upper().startswith("SK_")]
    # Prefer FBX over GLB/GLTF of the same asset (the FBX exports are cm-baked for UE).
    if any(f.lower().endswith(".fbx") for f, _ in meshes):
        meshes = [(f, r) for f, r in meshes if not f.lower().endswith((".glb", ".gltf"))]

    imports, lods = [], []
    for f, hint in meshes:
        role = file_role(f, hint)
        if role == "lod":
            stem = os.path.splitext(os.path.basename(f))[0]
            m = LOD_RE.search(stem)
            if m:
                base = file_role(LOD_RE.sub("", stem), None) or "body"
                lods.append((base, int(m.group(1)), f))
            continue
        imports.append((f, role))
    imports.extend((f, r or "texture") for f, r in textures)
    lods.sort(key=lambda t: (t[0], t[1]))
    return imports, lods


# ----------------------------------------------------------------------------------------- Unreal import

def object_path(asset):
    """'/Game/Dir/Name.Name' for an asset object."""
    try:
        return asset.get_path_name()
    except Exception:  # noqa: BLE001
        return None


def fbx_options(scale, category):
    ui = unreal.FbxImportUI()
    ui.set_editor_property("import_mesh", True)
    ui.set_editor_property("import_as_skeletal", False)
    ui.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
    ui.set_editor_property("import_materials", True)
    ui.set_editor_property("import_textures", True)
    ui.set_editor_property("import_animations", False)
    ui.set_editor_property("create_physics_asset", False)
    ui.set_editor_property("automated_import_should_detect_type", False)
    sm = ui.get_editor_property("static_mesh_import_data")
    sm.set_editor_property("combine_meshes", True)
    sm.set_editor_property("import_uniform_scale", float(scale))
    # Cars use the box physics body; props and track pieces want collision (UCX_ hulls win when present).
    sm.set_editor_property("auto_generate_collision", category not in ("car", "wheel"))
    sm.set_editor_property("generate_lightmap_u_vs", False)  # Lumen only, no baked lighting
    sm.set_editor_property("remove_degenerates", True)
    for name, value in (("build_nanite", False), ("one_convex_hull_per_ucx", True)):
        try:
            sm.set_editor_property(name, value)  # UE-API-CHECK: build_nanite exists on FbxStaticMeshImportData in 5.8
        except Exception:  # noqa: BLE001
            pass
    return ui


def make_task(path, dest, category, scale):
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", path)
    task.set_editor_property("destination_path", dest)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    try:
        task.set_editor_property("replace_existing_settings", True)
    except Exception:  # noqa: BLE001 - older engines
        pass
    if path.lower().endswith(".fbx"):
        # UE-API-CHECK: with Interchange FBX on (5.5+ default), FbxImportUI is converted to pipeline settings.
        task.set_editor_property("options", fbx_options(scale, category))
    return task


def configure_texture(tex, path):
    stem = os.path.splitext(os.path.basename(path))[0]
    suffix = stem.rsplit("_", 1)[-1].upper() if "_" in stem else ""
    lower = stem.lower()
    changed = False
    try:
        if suffix == "N" or "normal" in lower:
            tex.set_editor_property("srgb", False)
            tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
            # Asset repo bakes OpenGL normals (CONVENTIONS.md); UE is DirectX.
            if not ("directx" in lower or "normaldx" in lower or lower.endswith("_dx")):
                tex.set_editor_property("flip_green_channel", True)
            changed = True
        elif suffix in ("ORM", "M", "R", "AO") or "roughness" in lower or "ambientocclusion" in lower:
            tex.set_editor_property("srgb", False)
            tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
            changed = True
    except Exception as exc:  # noqa: BLE001 - e.g. HDR cubes have different settings
        warn("texture settings for {}: {}".format(path, exc))
    if changed:
        unreal.EditorAssetLibrary.save_loaded_asset(tex, only_if_is_dirty=False)


def import_lod(mesh, lod_index, path):
    """Import an extra LOD file into a static mesh slot. Returns True on success."""
    for getter in (
        lambda: unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem),
        lambda: unreal.EditorStaticMeshLibrary,
    ):
        try:
            lib = getter()
            result = lib.import_lod(mesh, lod_index, path)  # UE-API-CHECK: import_lod(mesh, index, filename) -> int
            if isinstance(result, int) and result < 0:
                continue
            return True
        except Exception:  # noqa: BLE001
            continue
    return False


def import_entry(entry, opts, tools):
    """Imports one entry. Returns {"role": object_path, ...} plus "<role>_lods" counts."""
    imports, lods = plan_entry(entry)
    dest = "{}/{}/{}".format(IMPORT_ROOT, safe_name(entry.category), safe_name(entry.id))
    result = {}
    tasks = [(make_task(f, dest, entry.category, entry.scale), f, role) for f, role in imports]
    if not tasks:
        return result
    tools.import_asset_tasks([t for t, _, _ in tasks])

    for task, path, role in tasks:
        objs = []
        for p in task.get_editor_property("imported_object_paths") or []:
            a = unreal.EditorAssetLibrary.load_asset(str(p))
            if a is not None:
                objs.append(a)
        if not objs:
            # Interchange can leave imported_object_paths empty; fall back to listing the folder.
            stem = safe_name(os.path.splitext(os.path.basename(path))[0]).lower()
            for p in unreal.EditorAssetLibrary.list_assets(dest, recursive=True, include_folder=False):
                if stem in p.lower():
                    a = unreal.EditorAssetLibrary.load_asset(p)
                    if a is not None:
                        objs.append(a)
        if not objs:
            error("{}: import produced nothing for {}".format(entry.id, path))
            continue

        meshes = [o for o in objs if isinstance(o, unreal.StaticMesh)]
        textures = [o for o in objs if isinstance(o, unreal.Texture)]
        for t in textures:
            configure_texture(t, path)
        if meshes:
            # Largest mesh wins if a GLB/OBJ split into several.
            def size(m):
                try:
                    b = m.get_bounding_box()
                    e = b.max - b.min
                    return e.x * e.y * e.z
                except Exception:  # noqa: BLE001
                    return 0.0
            mesh = max(meshes, key=size)
            key = role or "mesh"
            if key in result and key != "mesh":
                warn("{}: two files claim role {}; keeping the first".format(entry.id, key))
            else:
                result[key] = object_path(mesh)
            result.setdefault("_mesh_objs", {})[key] = mesh
        elif textures:
            result.setdefault("textures", {})[safe_name(os.path.splitext(os.path.basename(path))[0])] = \
                object_path(textures[0])
        log("  imported {} -> {}".format(os.path.basename(path), ", ".join(o.get_name() for o in objs[:4])))

    mesh_objs = result.pop("_mesh_objs", {})
    if opts.lods:
        for base_role, lod_index, path in lods:
            target = mesh_objs.get(base_role) or mesh_objs.get("body") or mesh_objs.get("mesh")
            if target is None:
                continue
            if import_lod(target, lod_index, path):
                result["{}_lods".format(base_role)] = max(result.get("{}_lods".format(base_role), 0), lod_index)
                log("  LOD{} <- {}".format(lod_index, os.path.basename(path)))
            else:
                warn("{}: could not import LOD{} from {}".format(entry.id, lod_index, path))
        for m in mesh_objs.values():
            unreal.EditorAssetLibrary.save_loaded_asset(m, only_if_is_dirty=True)
    return result


# ----------------------------------------------------------------------------------------- output

def car_meta(entry, assets_src):
    """car.json next to the car's files (wheel positions, exhausts, lights), if present and small."""
    dirs = {os.path.dirname(f) for f, _ in entry.files}
    for d in sorted(dirs):
        candidate = os.path.join(d, "car.json")
        if os.path.isfile(candidate) and os.path.getsize(candidate) < 256 * 1024:
            try:
                with open(candidate, "r", encoding="utf-8") as fh:
                    return json.load(fh)
            except (OSError, ValueError) as exc:
                warn("could not read {}: {}".format(candidate, exc))
    return None


def load_previous(output):
    if not os.path.isfile(output):
        return {}
    try:
        with open(output, "r", encoding="utf-8") as fh:
            data = json.load(fh)
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def asset_exists(obj_path):
    if not IN_UNREAL or not isinstance(obj_path, str):
        return True
    return unreal.EditorAssetLibrary.does_asset_exist(obj_path.split(".", 1)[0])


def prune_missing(doc):
    """Drop entries whose asset no longer exists, so stale paths never reach the game."""
    for section, items in list(doc.items()):
        if not isinstance(items, dict):
            continue
        for key, value in list(items.items()):
            if isinstance(value, str):
                if not asset_exists(value):
                    del items[key]
            elif isinstance(value, dict):
                for role in ("body", "wheel", "wheel_r", "mesh"):
                    if role in value and not asset_exists(value[role]):
                        del value[role]
                if section == "cars" and "body" not in value and "wheel" not in value:
                    del items[key]


def write_output(doc, output, assets_src):
    if is_inside(output, assets_src):
        raise RuntimeError("refusing to write inside assets-src: {}".format(output))
    os.makedirs(os.path.dirname(output), exist_ok=True)
    tmp = output + ".tmp"
    with open(tmp, "w", encoding="utf-8") as fh:
        json.dump(doc, fh, indent=2, sort_keys=True)
        fh.write("\n")
    os.replace(tmp, output)


# ----------------------------------------------------------------------------------------- main

def main(argv):
    opts = Options(argv)
    project_dir, repo_dir, assets_src, output = resolve_paths()
    log("assets-src: {}".format(assets_src))
    log("output:     {}".format(output))
    if is_inside(output, assets_src) or is_inside(project_dir, assets_src):
        error("project or output path is inside assets-src; refusing to run")
        return finish()
    if not os.path.isdir(assets_src):
        warn("assets-src not found at {} (set APEX_ASSETS_SRC); nothing to import".format(assets_src))

    entries = load_entries(assets_src, opts) if os.path.isdir(assets_src) else []

    if opts.dry_run:
        for e in entries:
            imports, lods = plan_entry(e)
            log("{} [{}] car={} scale={} -> {}/{}/{}".format(e.id, e.category, e.car_id, e.scale,
                                                             IMPORT_ROOT, safe_name(e.category), safe_name(e.id)))
            for f, role in imports:
                log("    {:8} {}".format(role or "-", os.path.relpath(f, assets_src)))
            for base, idx, f in lods:
                log("    {}_LOD{} {}".format(base, idx, os.path.relpath(f, assets_src)))
        log("dry run: nothing imported, nothing written")
        return finish()

    if opts.legacy_fbx:
        # UE-API-CHECK: Interchange feature-flag cvar name for FBX in 5.8
        unreal.SystemLibrary.execute_console_command(None, "Interchange.FeatureFlags.Import.FBX 0")
        log("legacy FBX importer forced for this run")

    doc = {} if opts.fresh else load_previous(output)
    for section in set(SECTION.values()):
        doc.setdefault(section, {})

    tools = unreal.AssetToolsHelpers.get_asset_tools()
    imported = 0
    for e in entries:
        log("{} [{}]{}".format(e.id, e.category, " car=" + e.car_id if e.car_id else ""))
        try:
            res = import_entry(e, opts, tools)
        except Exception as exc:  # noqa: BLE001
            error("{}: {}\n{}".format(e.id, exc, traceback.format_exc()))
            continue
        if not res:
            continue
        imported += 1
        section = SECTION.get(e.category, "other")
        if section == "cars" and e.car_id:
            car = doc["cars"].setdefault(e.car_id, {})
            for role in ("body", "wheel", "wheel_r", "body_lods"):
                if role in res:
                    car[role] = res[role]
            if "mesh" in res:
                # An unlabelled mesh on a car entry is the body; on a wheel entry it is the wheel.
                car.setdefault("wheel" if e.category == "wheel" else "body", res["mesh"])
            if e.scale != 1.0:
                car["scale"] = e.scale
            meta = car_meta(e, assets_src)
            if meta is not None:
                car["meta"] = meta
            if res.get("textures"):
                car.setdefault("textures", {}).update(res["textures"])
        else:
            key = safe_name(e.id).lower()
            mesh = res.get("mesh") or res.get("body") or res.get("wheel")
            texs = res.get("textures") or {}
            if mesh:
                doc[section][key] = mesh
            if not mesh and len(texs) == 1:
                doc[section][key] = list(texs.values())[0]
            else:
                # Textures that came with a mesh go to "textures"; a texture-only entry keeps its section.
                tsection = "textures" if mesh else section
                for tname, tpath in texs.items():
                    doc[tsection][tname.lower()] = tpath

    prune_missing(doc)
    doc["version"] = 1
    doc["generated"] = datetime.datetime.now().replace(microsecond=0).isoformat()
    doc["source"] = "assets-src/manifest.json"
    try:
        write_output(doc, output, assets_src)
        log("wrote {} ({} cars, {} props)".format(output, len(doc["cars"]), len(doc["props"])))
    except Exception as exc:  # noqa: BLE001
        error("could not write {}: {}".format(output, exc))
    log("imported {}/{} entries".format(imported, len(entries)))
    return finish()


def finish():
    if ERRORS:
        line = "APEX_IMPORT: FAILED ({} errors)".format(len(ERRORS))
        if IN_UNREAL:
            unreal.log_error(line)
            raise RuntimeError(line)
        print(line)
        return 1
    line = "APEX_IMPORT: OK ({} warnings)".format(len(WARNINGS))
    if IN_UNREAL:
        unreal.log(line)
    else:
        print(line)
    return 0


# Unreal's -script runner executes the file as __main__; never run on a plain "import apex_import_assets".
if __name__ != "apex_import_assets":
    _code = main(sys.argv[1:])
    if not IN_UNREAL:
        sys.exit(_code)
