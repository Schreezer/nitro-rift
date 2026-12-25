"""NITRO RIFT asset importer: assets-src/MANIFEST.md -> /Game/NeonApex/Imported/... (Unreal Editor Python).

What it does
------------
1. Parses assets-src/MANIFEST.md (owned by the asset thread, read-only here):
   * the "Groups" table (Group | Folder | Manifest section | Status) says which groups are ready;
   * every markdown table with a "Path" column inside a ready group's section is an asset table. Columns are
     mapped by header name, so extra / missing / reordered columns are fine. Rows whose Status is "ready"
     (case-insensitive, first word) become import entries. Path cells may hold one path, a comma list
     ("ui/logo/A.png, B.png": later items are relative to the first item's folder), brace / range patterns
     ("T_X_{A,B,1..3}.png", "Fill_T1..T3", "_LOD1..3", optional "[R]"), globs ("*.png") or a folder
     ("environment/city/textures/": the names in the Asset cell pick the files, e.g. "T_Env_Sidewalk_BC/N/ORM").
     Parenthetical remarks such as "(+ .glb)" are ignored.
   * The rest of each section (intro text, usage notes, slot / emissive tables) is kept verbatim as the group's
     usage notes.
   * Cars: assets-src/cars/<id>/ folders are scanned (SM_<Name>_Body, _Wheel, _WheelR, _WheelRear,
     _WheelRearR, their _LODn files, T_*.png, car.json). A car is imported when MANIFEST.md lists it as ready
     (a ready group whose Folder is cars/ or cars/<id>/, or ready rows under cars/<id>/), or always with
     --include-wip / --scan. SK_* skeletal meshes and *.glb are never imported (FBX static meshes are the UE
     source); preview/, work/ and src/ folders are never imported.
2. Imports into /Game/NeonApex/Imported/<assets-src relative folder>/<file stem>, e.g.
   track_kit/roadside/barriers/SM_Roadside_JerseyBarrier_10m.fbx
       -> /Game/NeonApex/Imported/track_kit/roadside/barriers/SM_Roadside_JerseyBarrier_10m
   (the first folder level is the group's top-level slug: track_kit, environment, vfx, ui, cars, third_party).
   _LODn files are imported into the LOD slots of their base mesh, never as separate assets; <Name>_LODGroup.fbx
   (the same chain as one FBX LodGroup) is skipped when <Name>.fbx exists. LOD screen sizes come from the manifest
   ("Screen size LOD0/1/2/3" table columns, "Suggested LOD screen sizes: ..." lines), else the engine auto-computes.
3. Static mesh FBX settings (legacy FBX importer, so SOCKET_ nodes become sockets and UCX_ nodes collision;
   both root-level SOCKET_ empties (street kit) and SOCKET_ empties parented to the mesh (road kit) import):
   combine meshes (except where the manifest says otherwise), import materials, import textures only when the
   FBX references images that the manifest does not ship as separate texture rows, auto-generate collision OFF
   when the FBX contains UCX_ hulls (or the manifest says complex-as-simple / no collision), collision
   complexity = UseComplexAsSimple when the manifest says complex-as-simple, Nanite for LOD0 > 5000 tris and
   for the Rift Spire, except meshes that ship a hand-built _LOD1.._LOD3 chain (Nanite off: this Mac's Metal is
   SM5, where Nanite draws an auto-reduced fallback and ignores the chain; APEX_IMPORT_LOD_NANITE=1 keeps Nanite with
   a 100 % fallback instead), LOD group from the manifest's auto-LOD notes. "_NN" in a manifest path = 2-digit index.
   Sockets that a data JSON lists but the FBX does not carry (rooftops.json sockets_ue_cm: pole wire_top_* /
   sign_face / end ..., props.json sockets_cm) are added as mesh sockets after import (UE cm, relative to the pivot,
   "dir" -> socket X axis). Sockets are read back with GetSocketsByTag/FindSocket (StaticMesh.Sockets is protected
   in Python) and listed in the JSON as they are on the asset.
   _LODn files (manifest rows, or <Name>_LODn siblings of a mesh row on disk) are imported with ImportLOD on a
   StaticMeshEditorSubsystem object made with new_object (the subsystem has no instance under -run=pythonscript, so
   the deprecated EditorStaticMeshLibrary returns -1 there); a failed LOD is an error, and the JSON "lods" lists only
   slots that really exist.
4. Textures: _N -> TC_Normalmap, sRGB off, flip green (OpenGL normals); _ORM / _M / _WetMask -> TC_Masks, sRGB off;
   _BC / _E -> default, sRGB on; .exr / .hdr -> TC_HDR; ui/ -> UserInterface2D, Texture Group UI, no mips;
   per-texture overrides from the usage notes (8K sky, UI angle mask, clamped VFX strips).
5. Writes Game/Content/NeonApex/Data/imported_assets.json (merged with the previous file unless --fresh). Entries
   whose source file left assets-src are pruned from the JSON (the .uasset is not deleted), as are entries whose
   asset no longer exists.

imported_assets.json schema (read by C++; keys are stable, new keys may be added, never renamed)
-----------------------------------------------------------------------------------------------
{
  "schema": 2,
  "generated": "2026-12-15T12:00:00",                  # ISO 8601, local time, no microseconds
  "source": "assets-src/MANIFEST.md",
  "cars": {
    "<car id>": {                                       # assets-src/cars/<id>/ folder name (or --alias target)
      "body":          "/Game/.../SM_Vanta_Body.SM_Vanta_Body" | null,
      "body_lods":     [{"index": 1, "source": "cars/vanta/SM_Vanta_Body_LOD1.fbx"}, ...],  # LOD slots filled
      "wheel_front":   objpath | null,                  # SM_<Name>_Wheel      (left wheel, pivot at hub)
      "wheel_front_r": objpath | null,                  # SM_<Name>_WheelR     (right; null -> mirror front, scale Y -1)
      "wheel_rear":    objpath | null,                  # SM_<Name>_WheelRear  (null -> use wheel_front)
      "wheel_rear_r":  objpath | null,                  # SM_<Name>_WheelRearR (null -> mirror wheel_rear)
      "wheel_lods":    {"wheel_front": [{"index": 1, "source": ...}], ...},
      "textures":      {"<texture name>": objpath},     # T_* in the car folder + cars/_shared
      "car_json":      {...parsed car.json...} | null,  # UE-space metadata (dims, bones, exhausts, lights...)
      "status":        "ready" | "wip",
      "source_dir":    "cars/<id>"
    }
  },
  "assets": {
    "<asset name = file stem>": {
      "path":   objpath,                                # "/Game/NeonApex/Imported/<rel dir>/<name>.<name>"
      "group":  "<group slug>",
      "kind":   "mesh" | "texture",
      "source": "<path relative to assets-src>",
      "notes":  {"<manifest column header>": "<cell>", ..., "Asset": "<raw Asset cell>"},
      "import": {                                       # what the importer did (meshes)
        "collision": "ucx" | "complex_as_simple" | "auto" | "none",
        "nanite": bool, "combine_meshes": bool, "tris_lod0": int | null,
        "lods": [{"index": 1, "source": "..._LOD1.fbx"}], "lod_group": str | null,
        "sockets": ["End", "Lip", ...],                 # UE socket names (FBX SOCKET_ prefix stripped)
        "material_slots": ["M_Road", ...],
        "parts": [objpath, ...]                         # only when combine_meshes is false (debris chunks)
      }
      # textures: "import": {"compression": "TC_Normalmap", "srgb": false, "flip_green": true, ...}
    }
  },
  "groups": {
    "<group slug>": {"usage_notes": "<raw markdown>", "title": "...", "folder": "track_kit/road/",
                     "status": "ready"}
  },
  "data_files": {"<file name>": {"source": "track_kit/road/road_pieces.json", "group": "..."}}  # JSON metadata
}
Group slug = the group's Folder with "/" -> "_" (track_kit_road, track_kit_roadside, environment_city,
environment_props, vfx, ui, cars_<id> for cars). Asset names are unique across groups; on a clash the second
one is keyed "<name>@<group slug>" and a warning is printed.

Running
-------
Headless (scripts/setup_content.sh):
  UnrealEditor-Cmd Game/NeonApex.uproject -run=pythonscript -script="<abs>/apex_import_assets.py --flags" -unattended
Inside a live editor (Output Log, Python):
  py "<abs>/apex_import_assets.py" --only Ramp
  or: import apex_import_assets; apex_import_assets.main(["--dry-run"])
Outside Unreal (plan only, nothing imported or written):
  python3 -I Game/Content/Python/apex_import_assets.py --dry-run

Flags (env var in brackets; env vars help when sys.argv is empty, e.g. the editor's py command):
  --dry-run           [APEX_IMPORT_DRY_RUN=1]   print the plan only (always on outside Unreal)
  --only <substr>     [APEX_IMPORT_ONLY]        only entries whose name / source path / group / car id contains it
                                                (case-insensitive; comma-separated list = any of them)
  --include-wip       [APEX_IMPORT_WIP=1]       also non-ready groups / rows, and every cars/<id>/ folder
  --scan              [APEX_IMPORT_SCAN=1]      also every cars/<id>/ folder (cars only)
  --fresh             [APEX_IMPORT_FRESH=1]     rebuild imported_assets.json instead of merging
  --limit N           [APEX_IMPORT_LIMIT]       import at most N entries (after --only)
  --no-lods           [APEX_IMPORT_NO_LODS=1]   don't import _LODn files into LOD slots
  --fixup             [APEX_IMPORT_FIXUP=1]     no re-import: on existing assets re-apply texture settings, fill
                                                missing LOD slots, add data-JSON sockets, refresh the JSON facts
                                                (entries without an asset are imported normally)
  --interchange       [APEX_IMPORT_INTERCHANGE=1] keep the Interchange FBX importer (default: legacy for this run)
  --no-staging        [APEX_IMPORT_NO_STAGING=1] import FBX straight from assets-src (default: copy to
                                                Game/Saved/ApexImportStaging first, so the FBX SDK can never
                                                extract .fbm media next to the source files)
  --alias src=dst                               map an assets-src car id to a game car id (repeatable)
  --plan-out <file>                             also write the would-be JSON (planned object paths) to <file>
  --quiet                                       dry run: summary only, no per-entry lines
  APEX_ASSETS_SRC=<dir>                         asset repo root (default <repo>/assets-src)

Last log line: "APEX_IMPORT: OK (...)" or "APEX_IMPORT: FAILED (<n>)".
Never writes inside assets-src.
"""

import argparse
import datetime
import fnmatch
import glob
import json
import math
import os
import re
import shutil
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
SCHEMA_VERSION = 2

MESH_EXTS = {".fbx"}
TEXTURE_EXTS = {".png", ".exr", ".hdr", ".tga", ".jpg", ".jpeg"}
DATA_EXTS = {".json"}
# Never imported: glTF (FBX is the UE source), vector masters, icons, docs, Blender files.
SKIP_EXTS = {".glb", ".gltf", ".svg", ".icns", ".md", ".txt", ".blend", ".blend1", ".py", ".sh", ".gif", ".mp4"}
EXCLUDED_DIRS = {"work", "src", "preview", "previews", "__pycache__"}

NANITE_TRIS = 5000
# Low-poly city towers (98-1.3k tris) keep their hand-made LOD chains; Nanite would drop them. Only heavy meshes
# (facade buildings, set pieces, grandstands) and the Rift Spire landmark build Nanite.
NANITE_PATTERNS = ["environment/city/landmark/SM_Env_RiftSpire.fbx"]
# Meshes that ship a hand-built _LOD1.._LOD3 chain import without Nanite (see mesh_settings). APEX_IMPORT_LOD_NANITE=1
# keeps Nanite on them instead (fallback = 100 % of LOD0, the chain stays in the LOD slots) for A/B tests.
LOD_CHAIN_NANITE = os.environ.get("APEX_IMPORT_LOD_NANITE", "") not in ("", "0")
# LOD screen sizes that override the manifest's start values. OfficeBlock: the LOD0 alu mullion grid -> flat LOD1 panes
# reads as a brighter pop at 0.35, so LOD1 waits until the block is smaller on screen.
# ContainerYard_Runout: the set-piece section quotes no sizes, so it fell back to the engine defaults; use the street kit's
# 1.0 / 0.35 / 0.12 / 0.04 chain (apply on an existing asset with --fixup --only Runout).
SCREEN_SIZE_OVERRIDES = {
    "SM_Env_FacBld_OfficeBlock": [1.0, 0.25, 0.12, 0.04],
    "SM_SP_ContainerYard_Runout": [1.0, 0.35, 0.12, 0.04],
}
# Meshes without UCX that must not get auto-generated box collision (sky, backdrops, holograms, cards, wheels).
NO_COLLISION_PATTERNS = ["SM_Env_SkyDome", "SM_Env_Skyline*", "SM_Env_Mountain*", "*HoloRing*", "*_Beam",
                         "*CrowdCard*", "*GrandstandCrowd*", "SM_Env_HarborWater", "*_Wheel", "SM_VFX_*",
                         "SM_UI_*", "SM_Canyon_Decal_*", "SM_Canyon_CableSpan_*"]
# Auto LODs requested in the roadside usage notes ("LOD Group LevelArchitecture").
MESH_LOD_GROUP = {
    "SM_Roadside_TireWall_10m": "LevelArchitecture",
    "SM_Roadside_WaterBarrier_10m": "LevelArchitecture",
    "SM_Roadside_StartFinishGantry": "LevelArchitecture",
    "SM_Roadside_Grandstand_20m": "LevelArchitecture",
}
# Per-texture settings quoted from the usage notes.
TEXTURE_OVERRIDES = {
    # environment/city: 8192x4096 sky, "Maximum Texture Size 8192 ... NoMipmaps and Texture Group UI (or Skybox)"
    "T_Env_Sky_Neon_BC": {"max_texture_size": 8192, "mips": "none", "lod_group": "skybox"},
    # ui: "AngleMask needs sRGB off and compression Grayscale, filter Nearest"
    "T_UI_HUD_Speedo_AngleMask": {"compression": "grayscale", "srgb": False, "filter": "nearest"},
    # vfx: "SkidMark_BC and MetalScrape_E wrap in U only; set V to clamp", Ramps_E is a lookup strip
    "T_VFX_SkidMark_BC": {"address_y": "clamp"},
    "T_VFX_MetalScrape_E": {"address_y": "clamp"},
    "T_VFX_Ramps_E": {"address_x": "clamp", "address_y": "clamp", "mips": "none"},
}

# Data textures (linear, TC_Masks): ORM packs, masks, wet masks (T_Road_Ribbon_WetMask, T_Road_Ribbon2L_WetMask), AO.
LINEAR_MASK_SUFFIXES = ("ORM", "M", "MASK", "R", "AO", "WETMASK")

CAR_ROLE_SUFFIX = {"Body": "body", "Wheel": "wheel_front", "WheelR": "wheel_front_r",
                   "WheelRear": "wheel_rear", "WheelRearR": "wheel_rear_r"}
LOD_RE = re.compile(r"^(?P<base>.+)_LOD(?P<idx>\d+)$", re.I)

ERRORS = []
WARNINGS = []


# ----------------------------------------------------------------------------------------- logging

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


# ----------------------------------------------------------------------------------------- options

def env_flag(name):
    return os.environ.get(name, "").strip().lower() in ("1", "true", "yes", "on")


def parse_options(argv):
    parser = argparse.ArgumentParser(prog="apex_import_assets.py", add_help=True)
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--only", action="append", default=[])
    parser.add_argument("--include-wip", action="store_true")
    parser.add_argument("--scan", action="store_true")
    parser.add_argument("--fresh", action="store_true")
    parser.add_argument("--limit", type=int, default=None)
    parser.add_argument("--no-lods", action="store_true")
    parser.add_argument("--fixup", action="store_true")
    parser.add_argument("--interchange", action="store_true")
    parser.add_argument("--legacy-fbx", action="store_true", help="default anyway; kept for old callers")
    parser.add_argument("--no-staging", action="store_true")
    parser.add_argument("--alias", action="append", default=[])
    parser.add_argument("--plan-out", default=None)
    parser.add_argument("--quiet", action="store_true")
    opts, unknown = parser.parse_known_args(argv)
    for u in unknown:
        if u.strip():
            warn("ignoring unknown argument {!r}".format(u))

    opts.dry_run = opts.dry_run or env_flag("APEX_IMPORT_DRY_RUN") or not IN_UNREAL
    opts.include_wip = opts.include_wip or env_flag("APEX_IMPORT_WIP") or env_flag("APEX_IMPORT_INCLUDE_WIP")
    opts.scan = opts.scan or env_flag("APEX_IMPORT_SCAN") or opts.include_wip
    opts.fresh = opts.fresh or env_flag("APEX_IMPORT_FRESH")
    opts.no_lods = opts.no_lods or env_flag("APEX_IMPORT_NO_LODS")
    opts.fixup = opts.fixup or env_flag("APEX_IMPORT_FIXUP")
    opts.interchange = opts.interchange or env_flag("APEX_IMPORT_INTERCHANGE")
    opts.no_staging = opts.no_staging or env_flag("APEX_IMPORT_NO_STAGING")
    only = list(opts.only)
    if os.environ.get("APEX_IMPORT_ONLY"):
        only.append(os.environ["APEX_IMPORT_ONLY"])
    opts.only = [s.strip().lower() for chunk in only for s in chunk.split(",") if s.strip()]
    if opts.limit is None and os.environ.get("APEX_IMPORT_LIMIT", "").strip():
        try:
            opts.limit = int(os.environ["APEX_IMPORT_LIMIT"])
        except ValueError:
            warn("APEX_IMPORT_LIMIT is not an integer: {!r}".format(os.environ["APEX_IMPORT_LIMIT"]))
    opts.aliases = {}
    for value in opts.alias:
        if "=" in value:
            src, dst = value.split("=", 1)
            opts.aliases[src.strip().lower()] = dst.strip().lower()
    return opts


# ----------------------------------------------------------------------------------------- paths

def resolve_paths():
    """(project_dir, assets_src, output_json, staging_dir) as absolute OS paths."""
    project_dir = None
    if IN_UNREAL:
        try:
            project_dir = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())
        except Exception:  # noqa: BLE001
            project_dir = None
    if not project_dir:
        # <repo>/Game/Content/Python/apex_import_assets.py
        project_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
    project_dir = os.path.normpath(os.path.abspath(project_dir))
    repo_dir = os.path.dirname(project_dir)
    assets_src = os.path.normpath(os.path.abspath(os.environ.get("APEX_ASSETS_SRC")
                                                  or os.path.join(repo_dir, "assets-src")))
    output = os.path.join(project_dir, "Content", "NeonApex", "Data", "imported_assets.json")
    staging = os.path.join(project_dir, "Saved", "ApexImportStaging")
    return project_dir, assets_src, output, staging


def is_inside(path, root):
    path = os.path.realpath(path)
    root = os.path.realpath(root)
    return path == root or path.startswith(root + os.sep)


def rel_of(path, assets_src):
    return os.path.relpath(path, assets_src).replace(os.sep, "/")


def safe_segment(text):
    s = re.sub(r"[^A-Za-z0-9_]+", "_", str(text))
    return s if s.strip("_") else "x"


def dest_folder(rel_path):
    parts = [safe_segment(p) for p in rel_path.split("/")[:-1]]
    return "/".join([IMPORT_ROOT] + parts)


def object_path_for(rel_path, name):
    folder = dest_folder(rel_path)
    n = safe_segment(name)
    return "{}/{}.{}".format(folder, n, n)


def has_excluded_dir(rel_path):
    return any(p.lower() in EXCLUDED_DIRS for p in rel_path.split("/")[:-1])


def clean_md(text):
    """Strip markdown bold / code ticks from a cell (single '*' stays: it is a glob in Path cells)."""
    return re.sub(r"`|\*\*", "", str(text or "")).strip()


def status_word(text):
    s = clean_md(text).lower()
    m = re.match(r"[a-z\-]+", s)
    return m.group(0) if m else ""


def group_slug(folder):
    f = clean_md(folder).strip().strip("/")
    return re.sub(r"[^a-z0-9]+", "_", f.lower()).strip("_") or "misc"


# ----------------------------------------------------------------------------------------- markdown parsing

def split_row(line):
    s = line.strip()
    if s.startswith("|"):
        s = s[1:]
    if s.endswith("|") and not s.endswith("\\|"):
        s = s[:-1]
    cells, cur, i = [], [], 0
    while i < len(s):
        c = s[i]
        if c == "\\" and i + 1 < len(s) and s[i + 1] == "|":
            cur.append("|")
            i += 2
            continue
        if c == "|":
            cells.append("".join(cur).strip())
            cur = []
        else:
            cur.append(c)
        i += 1
    cells.append("".join(cur).strip())
    return cells


def is_separator(cells):
    return bool(cells) and all(re.match(r"^:?-{2,}:?$", c.strip()) for c in cells if c.strip()) and \
        any(c.strip() for c in cells)


def find_tables(lines):
    """Yield (start, end, headers, rows) for each markdown table; rows are lists of cells."""
    i, n = 0, len(lines)
    while i < n:
        if lines[i].lstrip().startswith("|") and i + 1 < n and lines[i + 1].lstrip().startswith("|"):
            headers = split_row(lines[i])
            sep = split_row(lines[i + 1])
            if is_separator(sep):
                j = i + 2
                rows = []
                while j < n and lines[j].lstrip().startswith("|"):
                    rows.append(split_row(lines[j]))
                    j += 1
                yield i, j, headers, rows
                i = j
                continue
        i += 1


def github_anchor(title):
    s = title.strip().lower()
    s = re.sub(r"[^\w\- ]", "", s)
    return s.replace(" ", "-")


class Section(object):
    def __init__(self, title, lines):
        self.title = title
        self.lines = lines
        self.asset_tables = []   # (headers, rows)
        notes = []
        last = 0
        for start, end, headers, rows in find_tables(lines):
            keys = [clean_md(h).lower() for h in headers]
            if "path" in keys:
                self.asset_tables.append((headers, rows))
                notes.extend(lines[last:start])
                last = end
        notes.extend(lines[last:])
        self.notes = "\n".join(notes).strip()


class Group(object):
    def __init__(self, title, folder, section_title, anchor, status):
        self.title = title
        self.folder = clean_md(folder)
        self.section_title = section_title
        self.anchor = anchor
        self.status = status
        self.slug = group_slug(self.folder)
        self.section = None
        self.file_filter = None   # canyon dependency groups: rel path -> bool (which files to import)

    @property
    def ready(self):
        return self.status == "ready"


def parse_manifest(text):
    lines = text.splitlines()
    sections = []
    cur_title, cur_lines = None, []
    for line in lines:
        m = re.match(r"^##\s+(?!#)(.*\S)\s*$", line)
        if m:
            if cur_title is not None:
                sections.append(Section(cur_title, cur_lines))
            cur_title, cur_lines = m.group(1), []
        elif cur_title is not None:
            cur_lines.append(line)
    if cur_title is not None:
        sections.append(Section(cur_title, cur_lines))

    groups = []
    groups_sec = next((s for s in sections if s.title.strip().lower() == "groups"), None)
    if groups_sec is None:
        error("MANIFEST.md has no '## Groups' section")
        return groups, sections
    for _s, _e, headers, rows in find_tables(groups_sec.lines):
        keys = [clean_md(h).lower() for h in headers]
        if "folder" not in keys or "status" not in keys:
            continue
        for cells in rows:
            row = {keys[k]: (cells[k] if k < len(cells) else "") for k in range(len(keys))}
            link = row.get("manifest section", "")
            lm = re.match(r"^\s*\[(.*)\]\((#[^)]*)\)\s*$", link)
            sec_title, anchor = (lm.group(1), lm.group(2)[1:]) if lm else (clean_md(link), "")
            groups.append(Group(clean_md(row.get("group", "")), row.get("folder", ""), sec_title, anchor,
                                status_word(row.get("status", ""))))
        break

    for g in groups:
        for s in sections:
            if s is groups_sec:
                continue
            if s.title.strip() == g.section_title.strip() or (g.anchor and github_anchor(s.title) == g.anchor):
                g.section = s
                break
        if g.section is None:
            for s in sections:
                if s is not groups_sec and g.folder.strip("/") and g.folder.strip("/") in s.title:
                    g.section = s
                    break
        if g.section is None:
            warn("group '{}': manifest section '{}' not found".format(g.title, g.section_title))
    return groups, sections


# ----------------------------------------------------------------------------------------- path cell expansion

RANGE_RE = re.compile(r"(\d+)\.\.([A-Za-z_]*?)(\d+)")
OPT_RE = re.compile(r"\[([A-Za-z0-9_]+)\]")
# Index placeholder in a file name: "..._Chunk_NN.fbx" (only as a whole _NN / _NNN token before the extension).
NN_RE = re.compile(r"(?<=_)N{2,3}(?=\.[A-Za-z0-9]+$)")


def split_top_level(text, sep=","):
    out, depth, cur = [], 0, []
    for c in text:
        if c in "{[":
            depth += 1
        elif c in "}]":
            depth = max(0, depth - 1)
        if c == sep and depth == 0:
            out.append("".join(cur))
            cur = []
        else:
            cur.append(c)
    out.append("".join(cur))
    return [s.strip() for s in out if s.strip()]


def expand_pattern(p):
    """Brace alternatives, optional [X], numeric ranges (1..3, T1..T3). Returns concrete strings / globs."""
    m = re.search(r"\{([^{}]*)\}", p)
    if m:
        out = []
        for alt in split_top_level(m.group(1)):
            out.extend(expand_pattern(p[:m.start()] + alt + p[m.end():]))
        return out
    m = OPT_RE.search(p)
    if m:
        return expand_pattern(p[:m.start()] + p[m.end():]) + expand_pattern(p[:m.start()] + m.group(1) + p[m.end():])
    m = RANGE_RE.search(p)
    if m:
        a, b = int(m.group(1)), int(m.group(3))
        width = len(m.group(1)) if m.group(1).startswith("0") else 0
        out = []
        for i in range(min(a, b), max(a, b) + 1):
            out.extend(expand_pattern(p[:m.start()] + str(i).zfill(width) + p[m.end():]))
        return out
    return [p]


def name_hints(asset_cell):
    """'T_Env_Sidewalk_BC/N/ORM, T_Env_Concrete_BC/N/ORM' -> [T_Env_Sidewalk_BC, T_Env_Sidewalk_N, ...]."""
    text = re.sub(r"\([^)]*\)", "", clean_md(asset_cell))
    names = []
    for token in split_top_level(text):
        word = token.split()[0] if token.split() else ""
        if not re.match(r"^[A-Za-z]{1,3}_[A-Za-z0-9_/]+$", word):
            continue
        parts = word.split("/")
        first = parts[0]
        names.append(first)
        prefix = first.rsplit("_", 1)[0]
        for alt in parts[1:]:
            names.append(prefix + "_" + alt)
    return names


def resolve_path_cell(path_cell, asset_cell, assets_src):
    """Returns (files, problems): files = absolute paths; problems = human-readable unresolved items."""
    text = clean_md(path_cell)
    text = re.sub(r"\([^)]*\)", "", text)          # "(+ .glb)", "(+ .svg, card_layout.json)"
    files, problems = [], []
    base_dir = None
    for item in split_top_level(text):
        item = item.strip().strip(",").strip()
        if not item or item in ("-", "n/a"):
            continue
        if "/" not in item and base_dir is not None:
            item = base_dir + "/" + item
        elif "/" in item.rstrip("/"):
            base_dir = item.rstrip("/") if item.endswith("/") else item.rsplit("/", 1)[0]
        elif item.endswith("/"):
            base_dir = item.rstrip("/")
        # "SM_SP_BreakBillboard_Chunk_NN.fbx (34 files)": NN / NNN stand for a zero-padded index.
        candidates = [NN_RE.sub(lambda m: "[0-9]" * len(m.group(0)), c) for c in expand_pattern(item)]
        item_files = []
        for cand in candidates:
            full = os.path.normpath(os.path.join(assets_src, cand))
            if any(ch in cand for ch in "*?["):
                item_files.extend(sorted(p for p in glob.glob(full) if os.path.isfile(p)))
            elif cand.endswith("/") or os.path.isdir(full):
                if not os.path.isdir(full):
                    continue
                listing = sorted(n for n in os.listdir(full) if os.path.isfile(os.path.join(full, n))
                                 and not n.startswith("."))
                hints = name_hints(asset_cell)
                if hints:
                    for h in hints:
                        match = [n for n in listing if os.path.splitext(n)[0] == h]
                        if match:
                            item_files.extend(os.path.join(full, n) for n in match)
                        else:
                            problems.append("{} (named in Asset cell, not in {})".format(h, cand))
                else:
                    item_files.extend(os.path.join(full, n) for n in listing)
            elif os.path.isfile(full):
                item_files.append(full)
            elif len(candidates) == 1:
                problems.append(cand)
        if not item_files and len(candidates) > 1:
            problems.append("{} (pattern matched nothing)".format(item))
        files.extend(item_files)
    seen, out = set(), []
    for f in files:
        if f not in seen:
            seen.add(f)
            out.append(f)
    return out, problems


# ----------------------------------------------------------------------------------------- FBX inspection

_FBX_CACHE = {}


def fbx_info(path):
    """Grep the FBX (binary or ASCII) for UCX hulls, sockets, material slots and texture references."""
    if path in _FBX_CACHE:
        return _FBX_CACHE[path]
    info = {"ucx": 0, "sockets": [], "materials": [], "texture_refs": [], "models": 0, "readable": True}
    try:
        with open(path, "rb") as fh:
            data = fh.read()
    except OSError as exc:
        warn("cannot read {}: {}".format(path, exc))
        info["readable"] = False
        _FBX_CACHE[path] = info
        return info
    ucx = set(re.findall(rb"(UCX_[A-Za-z0-9_.]+)\x00\x01Model", data)) | set(re.findall(rb'Model::(UCX_[A-Za-z0-9_.]+)"', data))
    info["ucx"] = len(ucx) or len(set(re.findall(rb"UCX_[A-Za-z0-9_.]+", data)))
    info["sockets"] = sorted(set(m.decode("latin1")[len("SOCKET_"):]
                                 for m in re.findall(rb"SOCKET_[A-Za-z0-9_]+", data)))
    mats = set(re.findall(rb"([A-Za-z0-9_]+)\x00\x01Material", data))             # binary FBX
    mats |= set(re.findall(rb'Material::([A-Za-z0-9_]+)"', data))                   # ASCII FBX
    info["materials"] = sorted(m.decode("latin1") for m in mats)
    models = set(re.findall(rb"([A-Za-z0-9_]+)\x00\x01Model", data)) | set(re.findall(rb'Model::([A-Za-z0-9_]+)"', data))
    info["models"] = len([m for m in models if not m.startswith((b"UCX_", b"SOCKET_", b"UBX_", b"USP_", b"UCP_"))])
    refs = set()
    for m in re.findall(rb"[A-Za-z0-9_./\\:\- ]+\.(?:png|exr|jpg|jpeg|tga|hdr)", data, re.I):
        refs.add(os.path.splitext(m.decode("latin1").replace("\\", "/").rsplit("/", 1)[-1])[0])
    info["texture_refs"] = sorted(refs)
    _FBX_CACHE[path] = info
    return info


# ----------------------------------------------------------------------------------------- entries

class Entry(object):
    def __init__(self, abs_path, rel, group, cells=None, asset_label="", status="ready", group_notes=""):
        self.abs = abs_path
        self.rel = rel
        self.name = os.path.splitext(os.path.basename(rel))[0]
        self.ext = os.path.splitext(rel)[1].lower()
        self.kind = "mesh" if self.ext in MESH_EXTS else "texture"
        self.group = group                 # slug
        self.cells = dict(cells or {})     # header -> cell (all non Path/Status columns)
        self.asset_label = asset_label
        self.status = status
        self.group_notes = group_notes
        self.lods = []                     # [(index, rel, abs)]
        self.override = False              # abs points into Game/SourceArt (apply_overrides)
        self.car_id = None
        self.car_role = None
        self.key = self.name
        self.settings = {}
        self.data_sockets = {}             # socket -> {"loc", "dir", "source"} from the group's data JSON
        self.screen_sizes = None           # [LOD0, LOD1, ...] screen sizes from the manifest (None = engine auto)

    def dest(self):
        return dest_folder(self.rel)

    def objpath(self):
        return object_path_for(self.rel, self.name)


def tris_from_cell(text):
    m = re.search(r"\d[\d,]*", clean_md(text or ""))
    if not m:
        return None
    try:
        return int(m.group(0).replace(",", ""))
    except ValueError:
        return None


def cell_by(cells, *names):
    lower = {clean_md(k).lower(): v for k, v in cells.items()}
    for n in names:
        if n in lower:
            return lower[n]
    for k, v in lower.items():
        if any(k.startswith(n) for n in names):
            return v
    return ""


class Plan(object):
    def __init__(self):
        self.entries = []            # Entry, import order
        self.cars = {}               # car_id -> dict(roles, textures, car_json_path, status, source_dir, group)
        self.groups = {}             # slug -> dict(usage_notes, title, folder, status)
        self.data_files = {}         # name -> dict(source, group)
        self.skipped = []            # (rel, reason, group)
        self.unresolved = []         # (group, asset label, problem)
        self.by_rel = {}


CAR_DATA_RE = re.compile(r"^cars/([^/_.][^/]*)/")


def add_data_file(plan, rel, g):
    """A JSON row of a manifest group -> plan.data_files, keyed by file name. Car data (cars/<id>/car.json) belongs to the
    car folder scan, which keys it "<id>/car.json"; a manifest line that mentions it from another group's section (a
    usage note quoting "cars/sparrow/car.json", or a car table sitting under the wrong heading) must not add a second,
    bare "car.json" in that group. Same for any file outside the group's folder whose name is already taken."""
    base = os.path.basename(rel)
    if CAR_DATA_RE.match(rel):
        plan.skipped.append((rel, "car data file (listed by the cars/<id>/ scan)", g.slug))
        return
    have = plan.data_files.get(base)
    if have and have.get("source") != rel:
        folder = g.folder.strip().strip("/")
        if folder and not rel.startswith(folder + "/"):
            plan.skipped.append((rel, "data file name '{}' already taken by {}".format(base, have["source"]), g.slug))
            return
        warn("data file name '{}' is used by {} and {}; keeping the first".format(base, have["source"], rel))
        return
    plan.data_files.setdefault(base, {"source": rel, "group": g.slug})


# ----------------------------------------------------------------------------------------- Solar Canyon kit parts

# The canyon kit (assets-src/environment/canyon/<group>/) documents each group in its own MANIFEST.part.md; MANIFEST.md
# lists a group only after review. Two additions for it:
#  * the shared "materials" group is a dependency of every reviewed canyon group (its tileable strata / detail / sand /
#    varnish / warp / blend textures are what the M_Canyon_* slots sample), so its texture rows import together with
#    the first ready canyon group even before the group itself is listed (its test-fixture meshes are skipped);
#  * other canyon groups that MANIFEST.md does not list yet (pending review) import only with --include-wip.
CANYON_ROOT = "environment/canyon"
# Canyon groups whose part quotes no LOD screen sizes (formations: arch, hoodoos, slot walls): same chain as the cliffs.
CANYON_SCREEN_SIZES = {"environment_canyon_formations": [1.0, 0.45, 0.2, 0.07], "environment_canyon_outpost": [1.0, 0.3, 0.1, 0.03]}
CANYON_DEPENDENCIES = {
    "materials": lambda rel: rel.lower().endswith(".png") and "/textures/t_canyon_" in rel.lower(),
    # Desert town at the start line. Parked by the asset thread with its fixes committed but not re-reviewed; re-reviewed
    # for round 7 (marquee bulbs sit on the DinerSign box, the pump readout is no longer mirrored).
    "outpost": lambda rel: "/outpost/meshes/" in rel.lower() or "/outpost/textures/" in rel.lower(),
}

# Meshes rebuilt for this game replace the kit's FBX of the same name: Game/SourceArt/CanyonRock (walls and mesas with
# baked maps, see rock/build_rock.py) and Game/SourceArt/StreetTrees (night trees with real leaf sizes), Game/SourceArt/Cables (wires with smooth normals).
# Everything else about the entry
# (collision, LOD screen sizes, sockets) stays as the manifest says.
_SOURCE_ART = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "SourceArt"))
OVERRIDE_DIRS = ((CANYON_ROOT + "/", os.path.join(_SOURCE_ART, "CanyonRock", "meshes")),
                 ("environment/street/", os.path.join(_SOURCE_ART, "StreetTrees", "meshes")),
                 ("environment/setpieces/", os.path.join(_SOURCE_ART, "HarborRoof", "meshes")),   # hotel sign pylons, water tower
                 ("environment/", os.path.join(_SOURCE_ART, "Cables", "meshes")))


# New meshes (no kit file of that name) that join a kit group and use its material slots: the desert town houses in
# Game/SourceArt/CanyonTown, eight more shopfronts in Game/SourceArt/HarborShops, the expressway's portals and masts in
# Game/SourceArt/HarborLine, the bay tunnel's lining in Game/SourceArt/HarborTunnel. (mesh folder, files)
EXTRA_DIRS = (("environment/canyon/outpost/meshes", os.path.join(_SOURCE_ART, "CanyonTown", "meshes")),
              ("environment/canyon/cliffs/meshes", os.path.join(_SOURCE_ART, "CanyonRock", "variants")),   # more wall pieces
              ("environment/canyon/ground/meshes", os.path.join(_SOURCE_ART, "CanyonGround", "meshes")),   # sand and gravel over the road's edge
              ("environment/city/ground", os.path.join(_SOURCE_ART, "HarborShops", "meshes")),
              ("environment/city/ground", os.path.join(_SOURCE_ART, "HarborLine", "meshes")),
              ("environment/city/ground", os.path.join(_SOURCE_ART, "HarborTunnel", "meshes")),
              ("environment/city/ground", os.path.join(_SOURCE_ART, "HarborQuay", "meshes")),    # quay edge, jetty, boats
              ("environment/city/ground", os.path.join(_SOURCE_ART, "HarborSigns", "meshes")),   # blade sign
              ("environment/setpieces/rooftop", os.path.join(_SOURCE_ART, "HarborRoof", "meshes")))   # pylons and water tower


def source_art_file(rel):
    """True when an imported source path stands for a file in Game/SourceArt."""
    folder, base = os.path.split(rel.replace("\\", "/"))
    dirs = [d for root, d in OVERRIDE_DIRS if (folder + "/").startswith(root)] + \
        [d for root, d in EXTRA_DIRS if folder.startswith(root)]
    return any(os.path.isfile(os.path.join(d, base)) for d in dirs)


def add_extras(plan):
    slugs = {os.path.dirname(e.rel): e.group for e in plan.entries if e.kind == "mesh"}
    for folder, src in EXTRA_DIRS:
        if folder not in slugs or not os.path.isdir(src):
            continue
        for n in sorted(os.listdir(src)):
            if n.startswith("SM_") and n.lower().endswith(".fbx") and "{}/{}".format(folder, n) not in plan.by_rel:
                e = add_entry(plan, Entry(os.path.join(src, n), "{}/{}".format(folder, n), slugs[folder],
                                          asset_label="Game/SourceArt", status="ready"))
                e.override = True


def apply_overrides(plan):
    n = 0
    for e in plan.entries:
        for root, folder in OVERRIDE_DIRS:
            cand = os.path.join(folder, os.path.basename(e.abs))
            if e.kind != "mesh" or not e.rel.startswith(root) or not os.path.isfile(cand):
                continue
            e.abs = cand
            e.override = True
            stem = os.path.splitext(os.path.basename(cand))[0]
            e.lods = [(i, "{}/{}_LOD{}.fbx".format(e.rel.rsplit("/", 1)[0], stem, i), os.path.join(folder, "{}_LOD{}.fbx".format(stem, i)))
                      for i in range(1, 8) if os.path.isfile(os.path.join(folder, "{}_LOD{}.fbx".format(stem, i)))]
            n += 1
    if n:
        log("{} meshes come from SourceArt overrides".format(n))


def canyon_path_cell(path_cell, folder):
    """Canyon manifests write paths three ways the generic resolver does not know: relative to the group folder
    ("meshes/SM_X.fbx (+_LOD1-3, _LODGroup)"), without the extension ("environment/.../SM_X(.fbx, _LOD1-3)") and with
    the folder elided (".../meshes/SM_X.fbx, _TileEnd.fbx"). Rewritten here to plain assets-src paths."""
    text = clean_md(path_cell)
    text = re.sub(r"\(\s*(\.fbx)\b[^)]*\)", r"\1", text)             # "SM_X(.fbx, _LOD1-3, _LODGroup)"
    text = re.sub(r"(/meshes/[A-Za-z0-9_]+)\(\.\.\.\)", r"\1.fbx", text)   # "SM_X(...)"
    folder = folder.strip().strip("/")
    out = []
    prev = None
    for item in split_top_level(re.sub(r"\([^)]*\)", "", text)):
        if item.startswith(".../"):
            item = folder + item[3:]
        elif re.match(r"^(meshes|textures)/", item):
            item = folder + "/" + item
        elif item.startswith("_") and prev is not None and item.lower().endswith(".fbx"):
            # "SM_X_TileStart.fbx, _TileEnd.fbx": the suffix replaces the last _part of the previous file name.
            item = os.path.splitext(prev)[0].rsplit("_", 1)[0] + item
        prev = item
        out.append(item)
    return ", ".join(out)


def add_canyon_textures(plan, assets_src, g):
    """Every textures/T_Canyon_*.png of a ready canyon group: some manifests (solar) name them only in the slot table."""
    tdir = os.path.join(assets_src, *(g.folder.strip().strip("/") + "/textures").split("/"))
    if not os.path.isdir(tdir):
        return
    for n in sorted(os.listdir(tdir)):
        rel = "{}/textures/{}".format(g.folder.strip().strip("/"), n)
        if not re.match(r"^T_Canyon_\w+\.png$", n) or rel in plan.by_rel:
            continue
        add_entry(plan, Entry(os.path.join(tdir, n), rel, g.slug, asset_label="canyon group texture", status="ready"))


def canyon_part_groups(assets_src, groups, opts):
    root = os.path.join(assets_src, *CANYON_ROOT.split("/"))
    if not os.path.isdir(root):
        return []
    listed = {g.folder.strip().strip("/") for g in groups}
    any_ready = any(g.ready and g.folder.strip().strip("/").startswith(CANYON_ROOT + "/") for g in groups)
    out = []
    for name in sorted(os.listdir(root)):
        folder = "{}/{}".format(CANYON_ROOT, name)
        part = os.path.join(root, name, "MANIFEST.part.md")
        if folder in listed or not os.path.isfile(part):
            continue
        dep = CANYON_DEPENDENCIES.get(name)
        if dep is not None and any_ready:
            status = "ready"
        elif opts.include_wip:
            status = "wip"
        else:
            log("canyon group '{}' is pending review (not in MANIFEST.md) -> skipped (use --include-wip)".format(folder))
            continue
        with open(part, "r", encoding="utf-8") as fh:
            lines = fh.read().splitlines()
        title, body = folder, []
        for i, line in enumerate(lines):
            m = re.match(r"^##\s+(?!#)(.*\S)\s*$", line)
            if m:
                title, body = m.group(1), lines[i + 1:]
                break
        # "T_Canyon_Strata_BC / _N / _ORM" -> "T_Canyon_Strata_BC/N/ORM" (the form name_hints() expands).
        body = [re.sub(r"\s*/\s*_(?=[A-Za-z])", "/", l) if l.lstrip().startswith("|") else l for l in body]
        g = Group(title, folder + "/", title, "", status)
        g.section = Section(title, body)
        g.file_filter = dep
        log("canyon group '{}' from MANIFEST.part.md ({})".format(
            folder, "shared dependency of the ready canyon groups" if dep is not None and any_ready else status))
        out.append(g)
    return out


def collect(assets_src, opts):
    plan = Plan()
    manifest_path = os.path.join(assets_src, "MANIFEST.md")
    if not os.path.isfile(manifest_path):
        error("no MANIFEST.md in {}".format(assets_src))
        return plan
    with open(manifest_path, "r", encoding="utf-8") as fh:
        groups, _sections = parse_manifest(fh.read())
    log("MANIFEST.md: {} groups ({} ready)".format(len(groups), sum(1 for g in groups if g.ready)))
    groups = groups + canyon_part_groups(assets_src, groups, opts)

    # Cars that MANIFEST.md marks ready.
    ready_cars = set()
    cars_dir = os.path.join(assets_src, "cars")
    all_car_ids = sorted(d for d in (os.listdir(cars_dir) if os.path.isdir(cars_dir) else [])
                         if os.path.isdir(os.path.join(cars_dir, d)) and not d.startswith((".", "_")))
    for g in groups:
        folder = g.folder.strip().strip("/")
        if folder == "cars" or folder.startswith("cars/"):
            if g.ready or opts.include_wip:
                parts = folder.split("/")
                ready_cars.update(all_car_ids if len(parts) == 1 else [parts[1]])
    for g in groups:
        if not (g.ready and g.section):
            continue
        for headers, rows in g.section.asset_tables:
            keys = [clean_md(h).lower() for h in headers]
            if "path" not in keys or "status" not in keys:
                continue
            for cells in rows:
                row = {keys[k]: (cells[k] if k < len(cells) else "") for k in range(len(keys))}
                m = re.match(r"^cars/([^/_.][^/]*)/", clean_md(row.get("path", "")))
                if m and status_word(row.get("status", "")) == "ready":
                    ready_cars.add(m.group(1))

    # 1) cars (folder scan) first, so manifest rows under cars/<id>/ dedupe against them.
    car_ids = sorted(set(ready_cars) | (set(all_car_ids) if opts.scan else set()))
    shared_added = False
    for cid in car_ids:
        cdir = os.path.join(cars_dir, cid)
        if not os.path.isdir(cdir):
            plan.unresolved.append(("cars", cid, "cars/{}/ listed as ready but the folder is missing".format(cid)))
            continue
        status = "ready" if cid in ready_cars else "wip"
        gslug = "cars_" + group_slug(cid)
        game_id = opts.aliases.get(cid.lower(), cid)
        add_car(plan, assets_src, cdir, cid, game_id, gslug, status)
        if not shared_added:
            shared = os.path.join(cars_dir, "_shared")
            if os.path.isdir(shared):
                for n in sorted(os.listdir(shared)):
                    full = os.path.join(shared, n)
                    if os.path.isfile(full) and os.path.splitext(n)[1].lower() in TEXTURE_EXTS:
                        e = Entry(full, rel_of(full, assets_src), "cars_shared", status="ready",
                                  asset_label="shared car texture")
                        add_entry(plan, e)
                plan.groups.setdefault("cars_shared", {"usage_notes": "", "title": "cars/_shared",
                                                       "folder": "cars/_shared/", "status": "ready"})
            shared_added = True

    # 2) manifest groups.
    for g in groups:
        if not g.section:
            continue
        if not (g.ready or opts.include_wip):
            log("group '{}' is {} -> skipped (use --include-wip)".format(g.slug, g.status or "not ready"))
            continue
        plan.groups[g.slug] = {"usage_notes": g.section.notes, "title": g.title, "folder": g.folder,
                               "status": g.status}
        for headers, rows in g.section.asset_tables:
            keys_raw = [clean_md(h) for h in headers]
            keys = [k.lower() for k in keys_raw]
            for cells in rows:
                row_raw = {keys_raw[k]: (cells[k] if k < len(cells) else "") for k in range(len(keys))}
                row = {keys[k]: (cells[k] if k < len(cells) else "") for k in range(len(keys))}
                label = clean_md(row.get("asset", "")) or clean_md(row.get("path", ""))
                status = status_word(row.get("status", "")) if "status" in keys else g.status
                if status != "ready" and not opts.include_wip:
                    plan.skipped.append((clean_md(row.get("path", "")), "row status '{}'".format(status or "?"),
                                         g.slug))
                    continue
                path_cell = row.get("path", "")
                if not clean_md(path_cell):
                    continue
                if "not for import" in label.lower():
                    plan.skipped.append((clean_md(path_cell), "marked 'not for import'", g.slug))
                    continue
                if g.folder.strip().strip("/").startswith(CANYON_ROOT + "/"):
                    if "MatTest" in label:
                        plan.skipped.append((clean_md(path_cell), "canyon material test fixture", g.slug))
                        continue
                    path_cell = canyon_path_cell(path_cell, g.folder)
                files, problems = resolve_path_cell(path_cell, row.get("asset", ""), assets_src)
                for p in problems:
                    plan.unresolved.append((g.slug, label, p))
                notes = {k: clean_md(v) for k, v in row_raw.items() if k.lower() not in ("path", "status")}
                for f in files:
                    rel = rel_of(f, assets_src)
                    if rel in plan.by_rel:
                        continue
                    if getattr(g, "file_filter", None) is not None and not g.file_filter(rel):
                        plan.skipped.append((rel, "not needed from a canyon dependency group", g.slug))
                        continue
                    ext = os.path.splitext(f)[1].lower()
                    base = os.path.basename(f)
                    if is_inside(f, assets_src) is False:
                        plan.skipped.append((rel, "outside assets-src", g.slug))
                        continue
                    if has_excluded_dir(rel):
                        plan.skipped.append((rel, "preview/work/src folder", g.slug))
                        continue
                    if ext in DATA_EXTS:
                        add_data_file(plan, rel, g)
                        continue
                    if base.upper().startswith("SK_"):
                        plan.skipped.append((rel, "skeletal mesh (SK_*)", g.slug))
                        continue
                    stem = os.path.splitext(base)[0]
                    if ext in MESH_EXTS and stem.endswith("_LODGroup") and \
                            os.path.isfile(os.path.join(os.path.dirname(f), stem[:-len("_LODGroup")] + ext)):
                        # Same LOD chain as <Name>.fbx + <Name>_LODn.fbx, which we import (one asset per mesh name).
                        plan.skipped.append((rel, "_LODGroup.fbx (imported as <Name>.fbx + _LODn files)", g.slug))
                        continue
                    if ext in SKIP_EXTS or (ext not in MESH_EXTS and ext not in TEXTURE_EXTS):
                        plan.skipped.append((rel, "{} not imported".format(ext or "no extension"), g.slug))
                        continue
                    e = Entry(f, rel, g.slug, cells=notes, asset_label=label, status=status,
                              group_notes=g.section.notes)
                    add_entry(plan, e)
        if g.ready and g.folder.strip().strip("/").startswith(CANYON_ROOT + "/"):
            add_canyon_textures(plan, assets_src, g)

    attach_lods(plan)
    sizes_by_name, sizes_by_group = collect_screen_sizes(groups, opts)
    for slug, sizes in CANYON_SCREEN_SIZES.items():
        sizes_by_group.setdefault(slug, sizes)
    data_sockets = collect_data_sockets(plan, assets_src)
    for e in plan.entries:
        e.settings = mesh_settings(e, plan) if e.kind == "mesh" else texture_settings(e)
        if e.kind == "mesh" and e.name in data_sockets:
            e.data_sockets = data_sockets[e.name]
        if e.kind == "mesh" and e.car_role == "body":
            e.data_sockets = car_body_sockets(plan, e)
        if e.kind == "mesh" and e.lods:
            e.screen_sizes = SCREEN_SIZE_OVERRIDES.get(e.name) or sizes_by_name.get(e.name) or \
                sizes_by_group.get(e.group)
    return plan


SIZES_RE = re.compile(r"^\s*(\d+(?:\.\d+)?)(?:\s*/\s*(\d+(?:\.\d+)?))+\s*$")


def parse_sizes(text):
    s = clean_md(text)
    if not SIZES_RE.match(s):
        return None
    vals = [float(x) for x in s.split("/")]
    return vals if all(vals[i] > vals[i + 1] for i in range(len(vals) - 1)) else None


def collect_screen_sizes(groups, opts):
    """LOD screen sizes the manifest asks for: tables with a "Screen size LOD0/1/2/3" column (first column = asset name,
    facades / rooftops) and a "Suggested LOD screen sizes: **1.0 / 0.35 / 0.12 / 0.04**" line (group default, street).
    Returns ({asset: [sizes]}, {group slug: [sizes]})."""
    by_name, by_group = {}, {}
    for g in groups:
        if not g.section or not (g.ready or opts.include_wip):
            continue
        for _s, _e, headers, rows in find_tables(g.section.lines):
            keys = [clean_md(h).lower() for h in headers]
            col = next((i for i, k in enumerate(keys) if k.startswith("screen size")), None)
            if col is None:
                continue
            for cells in rows:
                if col < len(cells) and cells:
                    sizes = parse_sizes(cells[col])
                    name = clean_md(cells[0]).split()[0] if clean_md(cells[0]) else ""
                    if sizes and name.startswith("SM_"):
                        by_name[name] = sizes
        m = re.search(r"suggested lod screen sizes:?\s*\**\s*([0-9.]+(?:\s*/\s*[0-9.]+)+)", "\n".join(g.section.lines),
                      re.I)
        if not m and g.folder.strip().strip("/").startswith(CANYON_ROOT + "/"):
            # Canyon parts phrase it "screen sizes suggested 1.0 / 0.45 / 0.2 / 0.07" or "Suggested screen sizes: ...".
            m = re.search(r"(?:suggested\s+(?:lod\s+)?screen\s+sizes|screen\s+sizes\s+suggested(?:\s+in\s+`[^`]*`)?)"
                          r"\s*:?\s*\**\s*([0-9]+(?:\.[0-9]+)?(?:\s*/\s*[0-9]+(?:\.[0-9]+)?)+)", "\n".join(g.section.lines), re.I)
        if m and parse_sizes(m.group(1)):
            by_group[g.slug] = parse_sizes(m.group(1))
    return by_name, by_group


def car_body_sockets(plan, e):
    """Body mesh sockets from car.json (UE space, car pivot): exhaust_l/_r, headlight_l/_r, taillight_l/_r. The car
    FBX files carry no SOCKET_ nodes. All car sockets stay unrotated (identity, the car's +X): the vfx manifest
    attaches SM_VFX_NitroCone (flame along its -X) to exhaust_l/_r "with no rotation", so turning the socket X axis
    to car.json's exhaust dir (-X) would point the flame forward through the car."""
    car = plan.cars.get(e.car_id) or {}
    path = car.get("car_json")
    if not path:
        return {}
    try:
        with open(path, "r", encoding="utf-8") as fh:
            cj = json.load(fh)
    except (OSError, ValueError):
        return {}
    src = rel_of(path, os.path.dirname(os.path.dirname(os.path.dirname(path))))
    out = {}
    for name, spec in sorted((cj.get("exhaust_bones") or {}).items()):
        if isinstance(spec, dict) and isinstance(spec.get("pos"), list) and len(spec["pos"]) == 3:
            out[name] = {"loc": [float(x) for x in spec["pos"]], "dir": None, "source": src}
    for key, base in (("headlights", "headlight"), ("taillights", "taillight")):
        pts = [p for p in (cj.get(key) or []) if isinstance(p, list) and len(p) == 3]
        if len(pts) == 2:
            left, right = sorted(pts, key=lambda p: p[1])   # UE +Y is right
            out[base + "_l"] = {"loc": [float(x) for x in left], "dir": None, "source": src}
            out[base + "_r"] = {"loc": [float(x) for x in right], "dir": None, "source": src}
    return out


DATA_SOCKET_KEYS = ("sockets_ue_cm", "sockets_cm")


def collect_data_sockets(plan, assets_src):
    """Sockets that a group's data JSON gives in UE space (cm, X fwd, Y right, Z up, relative to the pivot) but its FBX
    does not carry as SOCKET_ nodes: rooftops.json assets.<SM>.sockets_ue_cm {name: {loc, dir?}} and props.json
    props.<SM>.sockets_cm {name: [x, y, z]}. Returns {mesh name: {socket: {"loc": [..], "dir": [..] | None,
    "source": json rel}}}. Sockets that already exist on the mesh (from the FBX) are never touched."""
    out = {}

    def walk(node, source):
        if isinstance(node, dict):
            for key, val in node.items():
                if isinstance(key, str) and key.startswith("SM_") and isinstance(val, dict):
                    for skey in DATA_SOCKET_KEYS:
                        socks = val.get(skey)
                        if not isinstance(socks, dict):
                            continue
                        for sname, spec in socks.items():
                            loc = spec.get("loc") if isinstance(spec, dict) else spec
                            if not (isinstance(loc, (list, tuple)) and len(loc) == 3):
                                continue
                            d = spec.get("dir") if isinstance(spec, dict) else None
                            out.setdefault(key, {})[str(sname)] = {
                                "loc": [float(x) for x in loc],
                                "dir": [float(x) for x in d] if isinstance(d, (list, tuple)) and len(d) == 3 else None,
                                "source": source}
                walk(val, source)
        elif isinstance(node, list):
            for item in node:
                walk(item, source)

    for _name, d in sorted(plan.data_files.items()):
        path = os.path.join(assets_src, d.get("source", ""))
        if not path.lower().endswith(".json") or not os.path.isfile(path):
            continue
        try:
            with open(path, "r", encoding="utf-8") as fh:
                walk(json.load(fh), d.get("source", ""))
        except (OSError, ValueError) as exc:
            warn("data sockets: cannot read {}: {}".format(path, exc))
    return out


def add_entry(plan, e):
    if e.rel in plan.by_rel:
        return plan.by_rel[e.rel]
    plan.by_rel[e.rel] = e
    plan.entries.append(e)
    return e


def add_car(plan, assets_src, cdir, cid, game_id, gslug, status):
    car = {"roles": {}, "textures": [], "car_json": None, "status": status, "source_dir": rel_of(cdir, assets_src),
           "group": gslug, "repo_id": cid}
    notes = ""
    part = os.path.join(cdir, "MANIFEST.part.md")
    if os.path.isfile(part):
        try:
            with open(part, "r", encoding="utf-8") as fh:
                notes = Section("cars/" + cid, fh.read().splitlines()).notes
        except OSError:
            notes = ""
    plan.groups[gslug] = {"usage_notes": notes, "title": "cars/{}".format(cid), "folder": "cars/{}/".format(cid),
                          "status": status}
    names = sorted(os.listdir(cdir))
    for n in names:
        full = os.path.join(cdir, n)
        if not os.path.isfile(full):
            continue
        stem, ext = os.path.splitext(n)
        ext = ext.lower()
        rel = rel_of(full, assets_src)
        if n == "car.json":
            car["car_json"] = full
            plan.data_files.setdefault("{}/car.json".format(cid), {"source": rel, "group": gslug})
            continue
        if stem.upper().startswith("SK_"):
            plan.skipped.append((rel, "skeletal mesh (SK_*)", gslug))
            continue
        if ext in MESH_EXTS and stem.startswith("SM_"):
            m = re.match(r"^SM_(?P<car>[A-Za-z0-9]+)_(?P<role>Body|Wheel|WheelR|WheelRear|WheelRearR)(?:_LOD\d+)?$",
                         stem)
            e = Entry(full, rel, gslug, asset_label="car part", status=status, group_notes=notes)
            e.car_id = game_id
            if m:
                e.car_role = CAR_ROLE_SUFFIX[m.group("role")]
            add_entry(plan, e)
        elif ext in TEXTURE_EXTS:
            e = Entry(full, rel, gslug, asset_label="car texture", status=status, group_notes=notes)
            e.car_id = game_id
            add_entry(plan, e)
            car["textures"].append(e)
        elif ext in (".glb", ".gltf"):
            plan.skipped.append((rel, "glTF (FBX is the UE source)", gslug))
    plan.cars[game_id] = car


def attach_lods(plan):
    add_extras(plan)
    by_dir_stem = {}
    for e in plan.entries:
        by_dir_stem[(os.path.dirname(e.rel), e.name.lower())] = e
    keep = []
    for e in plan.entries:
        m = LOD_RE.match(e.name) if e.kind == "mesh" else None
        if m and int(m.group("idx")) > 0:
            base = by_dir_stem.get((os.path.dirname(e.rel), m.group("base").lower()))
            if base is not None and base is not e:
                base.lods.append((int(m.group("idx")), e.rel, e.abs))
                continue
            warn("{}: no base mesh {} in the plan; importing the LOD as its own asset".format(e.rel, m.group("base")))
        keep.append(e)
    for e in keep:
        if e.kind == "mesh" and not LOD_RE.match(e.name):
            # Sibling <Name>_LODn files that the manifest names only inside a cell (signage: "LODs LOD1 ... (path)")
            # and not as their own rows, so they never became plan entries.
            have = set(i for i, _r, _a in e.lods)
            rel_dir = e.rel.rsplit("/", 1)[0] if "/" in e.rel else ""
            for i in range(1, 8):
                if i in have:
                    continue
                fname = "{}_LOD{}{}".format(e.name, i, os.path.splitext(e.abs)[1])
                cand = os.path.join(os.path.dirname(e.abs), fname)
                if not os.path.isfile(cand):
                    break
                e.lods.append((i, "{}/{}".format(rel_dir, fname) if rel_dir else fname, cand))
        e.lods.sort()
        idx = [i for i, _r, _a in e.lods]
        if idx and idx != list(range(1, len(idx) + 1)):
            warn("{}: LOD indices {} are not contiguous from 1; UE needs LOD1 before LOD2".format(e.rel, idx))
    plan.entries = keep
    apply_overrides(plan)


# ----------------------------------------------------------------------------------------- per-entry settings

def entry_text(e):
    """Manifest text that talks about this entry: its row cells plus bullet lines naming it in the notes."""
    parts = [" ".join(e.cells.values()), e.asset_label]
    if e.group_notes:
        for line in e.group_notes.splitlines():
            if e.name in line and line.lstrip().startswith(("-", "*")):
                parts.append(line)
    return " ".join(parts).lower()


def mesh_settings(e, plan):
    info = fbx_info(e.abs)
    text = entry_text(e)
    cells = " ".join(e.cells.values()).lower()
    complex_as_simple = bool(re.search(r"complex[- ]as[- ]simple|complex collision as simple", cells)) or \
        bool(re.search(r"\*\*{}\*\*[^\n]*complex[- ]as[- ]simple".format(re.escape(e.name.lower())), text))
    no_collision = bool(re.search(r"\bno collision\b|\(0 ucx", text)) or \
        any(fnmatch.fnmatchcase(e.name, p) for p in NO_COLLISION_PATTERNS) or e.car_id is not None
    if info["ucx"]:
        collision = "ucx"
    elif complex_as_simple:
        collision = "complex_as_simple"
    elif no_collision:
        collision = "none"
    else:
        collision = "auto"

    tris = tris_from_cell(cell_by(e.cells, "tris (lod0)", "tris"))
    if tris is None and e.car_id:
        tris = car_tris(plan, e)
    nanite = (tris is not None and tris > NANITE_TRIS) or any(fnmatch.fnmatchcase(e.rel, p) for p in NANITE_PATTERNS)
    if e.rel.startswith("cars/") and e.name.endswith("_Body"):
        nanite = False  # car bodies carry translucent glass (Nanite can't draw it) and keep their hand-made LODs
    if nanite and e.lods and not LOD_CHAIN_NANITE:
        # Hand-built non-Nanite LOD chain (facades, rooftop clusters, lantern strings, street clusters, yard runout):
        # this Mac's Metal runs SM5, where a Nanite mesh draws its auto-reduced fallback and ignores the chain.
        # Nanite off -> the authored LOD0..LOD3 draw at the manifest screen sizes.
        nanite = False

    combine = True
    pattern = r'combine meshes"?\s+on for everything except\s+`?([A-Za-z0-9_]+)`?'
    for m in re.finditer(pattern, (e.group_notes or "").lower()):
        if m.group(1) == e.name.lower():
            combine = False

    import_textures = False
    if info["texture_refs"]:
        shipped = {x.name for x in plan.entries if x.kind == "texture"}
        missing = [t for t in info["texture_refs"] if t not in shipped]
        off = re.search(r'leave\s+"?import textures"?\s+off', (e.group_notes or "").lower())
        import_textures = bool(missing) and not off

    return {
        "collision": collision,
        "ucx_hulls": info["ucx"],
        "auto_generate_collision": collision == "auto",
        "complex_as_simple": collision == "complex_as_simple",
        "nanite": bool(nanite),
        "combine_meshes": combine,
        "import_materials": True,
        "import_textures": import_textures,
        "tris_lod0": tris,
        "lod_group": MESH_LOD_GROUP.get(e.name),
        "sockets": info["sockets"],
        "material_slots": info["materials"],
    }


def car_tris(plan, e):
    car = plan.cars.get(e.car_id) or {}
    path = car.get("car_json")
    if not path:
        return None
    try:
        with open(path, "r", encoding="utf-8") as fh:
            tris = json.load(fh).get("tris", {})
        key = "body" if e.car_role == "body" else ("wheel_rear" if (e.car_role or "").startswith("wheel_rear")
                                                   else "wheel_front")
        v = tris.get(key, {}).get("LOD0")
        return int(v) if v is not None else None
    except (OSError, ValueError, AttributeError, TypeError):
        return None


def texture_settings(e):
    name = e.name
    suffix = name.rsplit("_", 1)[-1].upper() if "_" in name else ""
    fmt = " ".join([cell_by(e.cells, "format"), e.asset_label]).lower()
    s = {"compression": "default", "srgb": True, "flip_green": False, "lod_group": None, "mips": None,
         "filter": None, "max_texture_size": None, "address_x": None, "address_y": None}
    if e.rel.startswith("ui/"):
        # ui notes: every HUD PNG is UserInterface2D, sRGB on, group UI, no mips (the data mask is an override).
        s.update(compression="ui", srgb=True, lod_group="ui", mips="none")
    elif e.ext in (".exr", ".hdr"):
        s.update(compression="hdr", srgb=False)
    elif suffix in ("N", "NORMAL") or name.lower().endswith("_normaldx"):
        s.update(compression="normalmap", srgb=False, flip_green=not ("directx" in fmt or name.lower().endswith("dx")))
    elif suffix in LINEAR_MASK_SUFFIXES:
        s.update(compression="masks", srgb=False)
    s.update(TEXTURE_OVERRIDES.get(name, {}))
    return s


# ----------------------------------------------------------------------------------------- filtering

def apply_filters(plan, opts):
    entries = plan.entries
    if opts.only:
        def hit(e):
            hay = " ".join([e.name, e.rel, e.group, e.car_id or ""]).lower()
            return any(s in hay for s in opts.only)
        entries = [e for e in entries if hit(e)]
    # Textures first, so FBX materials can find them and the JSON lists them even if a mesh fails.
    entries = sorted(entries, key=lambda e: 0 if e.kind == "texture" else 1)
    if opts.limit is not None and opts.limit >= 0:
        entries = entries[:opts.limit]
    seen = {}
    for e in entries:
        if e.name in seen and seen[e.name] != e.rel:
            e.key = "{}@{}".format(e.name, e.group)
            warn("asset name clash: {} ({} vs {}); keyed as {}".format(e.name, seen[e.name], e.rel, e.key))
        else:
            seen[e.name] = e.rel
    return entries


# ----------------------------------------------------------------------------------------- output document

def planned_doc(plan, entries, results, assets_src):
    """Build the JSON document. results: rel -> dict(path, parts, lods, sockets, slots) from Unreal (or None)."""
    doc = {"schema": SCHEMA_VERSION, "generated": datetime.datetime.now().replace(microsecond=0).isoformat(),
           "source": "assets-src/MANIFEST.md", "cars": {}, "assets": {}, "groups": {}, "data_files": {}}
    selected = {e.rel for e in entries}
    for e in entries:
        r = results.get(e.rel) if results is not None else {"path": e.objpath()}
        if not r or not r.get("path"):
            continue
        rec = {"path": r["path"], "group": e.group, "kind": e.kind, "source": e.rel,
               "notes": dict(e.cells, **({"Asset": e.asset_label} if e.asset_label else {}))}
        st = dict(e.settings)
        if e.kind == "mesh":
            lods = r.get("lods") if results is not None else [{"index": i, "source": rel} for i, rel, _a in e.lods]
            rec["import"] = {
                "collision": st["collision"], "nanite": st["nanite"], "combine_meshes": st["combine_meshes"],
                "tris_lod0": st["tris_lod0"], "lods": lods or [], "lod_group": st["lod_group"],
                "sockets": r.get("sockets", st["sockets"]), "material_slots": r.get("material_slots",
                                                                                     st["material_slots"]),
            }
            if r.get("parts"):
                rec["import"]["parts"] = r["parts"]
        else:
            rec["import"] = {k: v for k, v in st.items() if v not in (None, False) or k in ("srgb", "flip_green")}
        doc["assets"][e.key] = rec

    for car_id, car in plan.cars.items():
        parts = [e for e in entries if e.car_id == car_id]
        if not parts:
            continue
        out = {"body": None, "body_lods": [], "wheel_front": None, "wheel_front_r": None, "wheel_rear": None,
               "wheel_rear_r": None, "wheel_lods": {}, "textures": {}, "car_json": None, "status": car["status"],
               "source_dir": car["source_dir"]}
        for e in parts:
            path = (results.get(e.rel) or {}).get("path") if results is not None else e.objpath()
            if e.kind == "texture":
                if path:
                    out["textures"][e.name] = path
                continue
            if e.car_role and path:
                out[e.car_role] = path
                lods = doc["assets"].get(e.key, {}).get("import", {}).get("lods", [])
                if e.car_role == "body":
                    out["body_lods"] = lods
                else:
                    out["wheel_lods"][e.car_role] = lods
        for e in entries:
            if e.group == "cars_shared" and e.kind == "texture":
                path = (results.get(e.rel) or {}).get("path") if results is not None else e.objpath()
                if path:
                    out["textures"][e.name] = path
        if car.get("car_json"):
            try:
                with open(car["car_json"], "r", encoding="utf-8") as fh:
                    out["car_json"] = json.load(fh)
            except (OSError, ValueError) as exc:
                warn("could not read {}: {}".format(car["car_json"], exc))
        doc["cars"][car_id] = out

    used_groups = {e.group for e in entries}
    for slug, g in plan.groups.items():
        if slug in used_groups or not entries:
            doc["groups"][slug] = g
    for name, d in plan.data_files.items():
        if d["group"] in used_groups or not selected:
            doc["data_files"][name] = d
    return doc


def load_previous(output):
    if not os.path.isfile(output):
        return {}
    try:
        with open(output, "r", encoding="utf-8") as fh:
            data = json.load(fh)
        return data if isinstance(data, dict) and data.get("schema") == SCHEMA_VERSION else {}
    except (OSError, ValueError):
        return {}


def merge_docs(old, new):
    if not old:
        return new
    merged = dict(new)
    for section in ("cars", "assets", "groups", "data_files"):
        combined = dict(old.get(section) or {})
        combined.update(new.get(section) or {})
        merged[section] = combined
    # A run with --only sees part of a car (just the bodies, say): what it did not look at stays as it was. Losing the wheel paths
    # here gave every car the grey placeholder wheels.
    for cid, car in (new.get("cars") or {}).items():
        was = (old.get("cars") or {}).get(cid) or {}
        out = dict(was, **{k: v for k, v in car.items() if v not in (None, [], {})})
        for part in ("textures", "wheel_lods"):
            out[part] = dict(was.get(part) or {}, **(car.get(part) or {}))
        merged["cars"][cid] = out
    # One key per data file source: an old entry for a source that the new plan lists under another name is stale
    # (e.g. a bare "car.json" in environment_setpieces for cars/sparrow/car.json, now keyed "sparrow/car.json").
    new_data = new.get("data_files") or {}
    keyed = {d.get("source"): k for k, d in new_data.items()}
    for k, d in list(merged["data_files"].items()):
        owner = keyed.get(d.get("source"))
        if k not in new_data and owner is not None and owner != k:
            log("prune: data file {} (same source as {})".format(k, owner))
            del merged["data_files"][k]
    # Car data files only come from the car folder scan ("<id>/car.json"): drop bare / misgrouped leftovers.
    for k, d in list(merged["data_files"].items()):
        m = CAR_DATA_RE.match(d.get("source") or "")
        if m and not (k.startswith(m.group(1) + "/") and (d.get("group") or "").startswith("cars_")):
            log("prune: data file {} (car data outside its car group)".format(k))
            del merged["data_files"][k]
    return merged


def asset_exists(obj_path):
    if not IN_UNREAL or not isinstance(obj_path, str):
        return True
    try:
        return unreal.EditorAssetLibrary.does_asset_exist(obj_path.split(".", 1)[0])
    except Exception:  # noqa: BLE001
        return True


def prune_stale_sources(doc, assets_src):
    """Drop entries whose source file is gone from assets-src (renamed / retired assets, e.g. the retired
    T_Ad_{Volta,Skydash,Qubyte,RocketRamen}_BC), so a merged JSON never keeps them. The .uasset itself is left alone
    (it may still be referenced); the dropped object paths are logged. Returns the dropped keys."""
    dropped = []
    for key, rec in list((doc.get("assets") or {}).items()):
        src = rec.get("source")
        if src and not os.path.isfile(os.path.join(assets_src, src)) and not source_art_file(src):
            dropped.append(key)
            log("prune: {} (source {} is gone; asset {} not deleted)".format(key, src, rec.get("path")))
            del doc["assets"][key]
    gone_paths = set()
    for key in dropped:
        gone_paths.add(key.split("@")[0])
    for car in (doc.get("cars") or {}).values():
        for tname in list((car.get("textures") or {}).keys()):
            if tname in gone_paths:
                del car["textures"][tname]
    for name, d in list((doc.get("data_files") or {}).items()):
        src = d.get("source")
        if src and not os.path.isfile(os.path.join(assets_src, src)):
            dropped.append(name)
            log("prune: data file {} (source {} is gone)".format(name, src))
            del doc["data_files"][name]
    return dropped


def prune_missing(doc):
    """Drop entries whose asset no longer exists, so stale paths never reach the game."""
    for key, rec in list((doc.get("assets") or {}).items()):
        if not asset_exists(rec.get("path")):
            del doc["assets"][key]
    for cid, car in list((doc.get("cars") or {}).items()):
        for role in ("body", "wheel_front", "wheel_front_r", "wheel_rear", "wheel_rear_r"):
            if car.get(role) and not asset_exists(car[role]):
                car[role] = None
        for tname, tpath in list((car.get("textures") or {}).items()):
            if not asset_exists(tpath):
                del car["textures"][tname]
        if not car.get("body"):
            del doc["cars"][cid]


def stage_data_files(doc, path, assets_src):
    """Copy every data file (traffic.json, props.json, placement lists...) next to imported_assets.json so packaged
    builds can read them (Content/NeonApex/Data is staged as UFS). Adds "staged": "NeonApex/Data/src/<group>/<name>"."""
    data_dir = os.path.dirname(os.path.abspath(path))
    for name, d in doc.get("data_files", {}).items():
        src = os.path.join(assets_src, d.get("source", ""))
        if not os.path.isfile(src):
            warn("data file missing: {}".format(src))
            continue
        rel = os.path.join("src", d.get("group", "misc"), name)
        dst = os.path.join(data_dir, rel)
        if is_inside(dst, assets_src):
            raise RuntimeError("refusing to write inside assets-src: {}".format(dst))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
        d["staged"] = "NeonApex/Data/" + rel.replace(os.sep, "/")


def remove_orphan_staged(doc, path):
    """Delete staged copies under Data/src that no data_files entry points at any more (left by pruned entries)."""
    data_dir = os.path.dirname(os.path.abspath(path))
    src_dir = os.path.join(data_dir, "src")
    if not os.path.isdir(src_dir):
        return
    keep = {os.path.normpath(os.path.join(data_dir, os.path.relpath(d["staged"], "NeonApex/Data")))
            for d in (doc.get("data_files") or {}).values() if d.get("staged")}
    for dp, _dn, fn in os.walk(src_dir, topdown=False):
        for n in fn:
            full = os.path.normpath(os.path.join(dp, n))
            if n.lower().endswith(".json") and full not in keep:
                log("prune: staged copy {}".format(os.path.relpath(full, data_dir)))
                os.remove(full)
        if dp != src_dir and not os.listdir(dp):
            os.rmdir(dp)


def write_json(doc, path, assets_src, stage=True):
    if is_inside(path, assets_src):
        raise RuntimeError("refusing to write inside assets-src: {}".format(path))
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    if stage:
        stage_data_files(doc, path, assets_src)
        remove_orphan_staged(doc, path)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as fh:
        json.dump(doc, fh, indent=2, sort_keys=True)
        fh.write("\n")
    os.replace(tmp, path)


# ----------------------------------------------------------------------------------------- Unreal helpers

def uenum(enum_name, *members):
    cls = getattr(unreal, enum_name, None)
    if cls is None:
        return None
    for m in members:
        v = getattr(cls, m, None)
        if v is not None:
            return v
    return None


def set_prop(obj, names, value, what=None):
    """set_editor_property with alternative names (Python names differ between UE versions). True on success."""
    if isinstance(names, str):
        names = (names,)
    for n in names:
        try:
            obj.set_editor_property(n, value)
            return True
        except Exception:  # noqa: BLE001
            continue
    if what:
        warn("{}: none of {} exists on {}".format(what, list(names), type(obj).__name__))
    return False


def get_prop(obj, names, default=None):
    if isinstance(names, str):
        names = (names,)
    for n in names:
        try:
            return obj.get_editor_property(n)
        except Exception:  # noqa: BLE001
            continue
    return default


_SUBSYSTEM = []


def mesh_subsystem():
    """StaticMeshEditorSubsystem, or None (it has no instance under -run=pythonscript: its module loads after the
    editor subsystems are created). Looked up once per run."""
    if not _SUBSYSTEM:
        sub = None
        try:
            import warnings
            with warnings.catch_warnings():
                warnings.simplefilter("ignore")
                sub = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
        except Exception:  # noqa: BLE001
            sub = None
        _SUBSYSTEM.append(sub)
    return _SUBSYSTEM[0]


def console(cmd):
    try:
        unreal.SystemLibrary.execute_console_command(None, cmd)
        return True
    except Exception as exc:  # noqa: BLE001
        warn("console command '{}' failed: {}".format(cmd, exc))
        return False


INTERCHANGE_FBX_CVAR = "Interchange.FeatureFlags.Import.FBX"   # present in UE 5.9 (UnrealEd + InterchangeImport)


def force_legacy_fbx():
    """Disable Interchange for FBX for this run. Returns the previous value (or None if unknown)."""
    prev = None
    try:
        prev = unreal.SystemLibrary.get_console_variable_bool_value(INTERCHANGE_FBX_CVAR)
    except Exception:  # noqa: BLE001
        prev = None
    if console("{} 0".format(INTERCHANGE_FBX_CVAR)):
        log("legacy FBX importer forced ({} 0, was {})".format(INTERCHANGE_FBX_CVAR, prev))
    return prev


def restore_fbx(prev):
    if prev is not None:
        console("{} {}".format(INTERCHANGE_FBX_CVAR, 1 if prev else 0))


def stage_file(e, staging, opts):
    """Copy an FBX outside assets-src before import (the FBX SDK may extract .fbm media next to its input)."""
    if opts.no_staging or e.ext not in MESH_EXTS:
        return e.abs
    dst = os.path.join(staging, e.rel)
    try:
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if not os.path.isfile(dst) or os.path.getmtime(dst) < os.path.getmtime(e.abs) or \
                os.path.getsize(dst) != os.path.getsize(e.abs):
            shutil.copy2(e.abs, dst)
        return dst
    except OSError as exc:
        warn("staging {} failed ({}); importing from assets-src".format(e.rel, exc))
        return e.abs


def fbx_options(e):
    st = e.settings
    ui = unreal.FbxImportUI()
    set_prop(ui, "import_mesh", True)
    set_prop(ui, "import_as_skeletal", False)
    set_prop(ui, "mesh_type_to_import", uenum("FBXImportType", "FBXIT_STATIC_MESH"))
    set_prop(ui, "import_materials", st["import_materials"])
    set_prop(ui, "import_textures", st["import_textures"])
    set_prop(ui, "import_animations", False)
    set_prop(ui, "create_physics_asset", False)
    set_prop(ui, "automated_import_should_detect_type", False)
    set_prop(ui, ("reset_to_fbx_on_material_conflict",), False)
    sm = get_prop(ui, "static_mesh_import_data")
    if sm is None:
        warn("{}: FbxImportUI has no static_mesh_import_data".format(e.name))
        return ui
    set_prop(sm, "combine_meshes", st["combine_meshes"], e.name)
    set_prop(sm, "auto_generate_collision", st["auto_generate_collision"], e.name)
    set_prop(sm, "one_convex_hull_per_ucx", True)
    set_prop(sm, "build_nanite", st["nanite"], e.name)
    set_prop(sm, ("generate_lightmap_u_vs", "generate_lightmap_uvs"), False)   # Lumen, no baked lighting
    set_prop(sm, "remove_degenerates", True)
    set_prop(sm, "import_uniform_scale", 1.0)          # export_ue_fbx already writes cm
    set_prop(sm, "convert_scene_unit", False)
    set_prop(sm, ("import_mesh_lo_ds", "import_mesh_lods"), False)   # LODs come from separate _LODn files
    if not st["combine_meshes"]:
        set_prop(sm, "transform_vertex_to_absolute", False)
        set_prop(sm, "bake_pivot_in_vertex", False)
    if st["lod_group"]:
        set_prop(sm, "static_mesh_lod_group", st["lod_group"], e.name)
    if e.rel.startswith("cars/") and e.name.endswith("_Body"):
        # The bodies' split normals are weighted by hand-set creases. Computed anew they showed the big triangles round every cut in
        # the skin: flat facets on the haunches right in front of the chase camera.
        value = uenum("FBXNormalImportMethod", "FBXNIM_IMPORT_NORMALS")
        if value is not None:
            set_prop(sm, "normal_import_method", value, e.name)
    if e.rel.startswith(CANYON_ROOT + "/") or e.override:
        # Canyon kit: authored split normals (hard ledge lips, foliage card normals) and vertex colour (rock R = varnish,
        # G = sand allowance; plants R = sway, G = phase, B = flutter) must arrive as exported.
        for prop, enum_name, member in (("normal_import_method", "FBXNormalImportMethod", "FBXNIM_IMPORT_NORMALS"),
                                        ("vertex_color_import_option", "VertexColorImportOption", "REPLACE")):
            value = uenum(enum_name, member)
            if value is None:
                warn("{}: unreal.{}.{} missing; {} left at its default".format(e.name, enum_name, member, prop))
            else:
                set_prop(sm, prop, value, e.name)
    return ui


def make_task(e, filename):
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", filename)
    task.set_editor_property("destination_path", e.dest())
    if e.kind != "mesh" or e.settings.get("combine_meshes", True):
        # Non-combined FBX: UE names each part after its node (SM_X_Chunk01...); a fixed name would collide.
        task.set_editor_property("destination_name", safe_segment(e.name))
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    set_prop(task, "replace_existing_settings", True)
    if e.kind == "mesh":
        task.set_editor_property("options", fbx_options(e))
    return task


def find_imported(task, e):
    objs = []
    try:
        paths = list(task.get_editor_property("imported_object_paths") or [])
    except Exception:  # noqa: BLE001
        paths = []
    for p in paths:
        a = unreal.EditorAssetLibrary.load_asset(str(p))
        if a is not None:
            objs.append(a)
    if not objs:
        pkg = "{}/{}".format(e.dest(), safe_segment(e.name))
        if unreal.EditorAssetLibrary.does_asset_exist(pkg):
            a = unreal.EditorAssetLibrary.load_asset(pkg)
            if a is not None:
                objs.append(a)
    if not objs and e.kind == "mesh" and not e.settings.get("combine_meshes", True):
        for p in unreal.EditorAssetLibrary.list_assets(e.dest(), recursive=False, include_folder=False):
            if p.rsplit("/", 1)[-1].startswith(safe_segment(e.name)):
                a = unreal.EditorAssetLibrary.load_asset(p)
                if a is not None:
                    objs.append(a)
    return objs


TEX_COMPRESSION = {
    "default": ("TC_DEFAULT",), "normalmap": ("TC_NORMALMAP",), "masks": ("TC_MASKS",),
    "grayscale": ("TC_GRAYSCALE",), "hdr": ("TC_HDR", "TC_HDR_F32"), "ui": ("TC_EDITOR_ICON",),
}
TEX_GROUP = {"ui": ("TEXTUREGROUP_UI",), "skybox": ("TEXTUREGROUP_SKYBOX",)}


def configure_texture(tex, e):
    s = e.settings
    ok = True
    comp = uenum("TextureCompressionSettings", *TEX_COMPRESSION.get(s["compression"], ("TC_DEFAULT",)))
    if comp is not None:
        ok &= set_prop(tex, "compression_settings", comp, e.name)
    ok &= set_prop(tex, "srgb", bool(s["srgb"]), e.name)
    if s["flip_green"]:
        ok &= set_prop(tex, "flip_green_channel", True, e.name)
    if s["lod_group"]:
        v = uenum("TextureGroup", *TEX_GROUP.get(s["lod_group"], ()))
        if v is not None:
            set_prop(tex, "lod_group", v, e.name)
    if s["mips"] == "none":
        v = uenum("TextureMipGenSettings", "TMGS_NO_MIPMAPS")
        if v is not None:
            set_prop(tex, "mip_gen_settings", v, e.name)
    if s["filter"] == "nearest":
        v = uenum("TextureFilter", "TF_NEAREST")
        if v is not None:
            set_prop(tex, "filter", v, e.name)
    if s["max_texture_size"]:
        set_prop(tex, "max_texture_size", int(s["max_texture_size"]), e.name)
    for axis in ("address_x", "address_y"):
        if s.get(axis) == "clamp":
            v = uenum("TextureAddress", "TA_CLAMP")
            if v is not None:
                set_prop(tex, axis, v, e.name)
    unreal.EditorAssetLibrary.save_loaded_asset(tex, only_if_is_dirty=False)
    return ok


_LOD_LIBS = []


def lod_libraries():
    """Objects that implement ImportLOD, best first. Under -run=pythonscript the StaticMeshEditorSubsystem has no
    instance and the deprecated EditorStaticMeshLibrary forwards to that missing instance (every call returns -1,
    which is why no LOD1 was ever imported headless). ImportLOD keeps no subsystem state, so a free-standing
    UStaticMeshEditorSubsystem object created with new_object runs it fine."""
    if not _LOD_LIBS:
        libs = []
        sub = mesh_subsystem()
        if sub is not None:
            libs.append(sub)
        try:
            libs.append(unreal.new_object(unreal.StaticMeshEditorSubsystem))
        except Exception as exc:  # noqa: BLE001
            warn("cannot create a StaticMeshEditorSubsystem object: {}".format(exc))
        esml = getattr(unreal, "EditorStaticMeshLibrary", None)
        if esml is not None:
            libs.append(esml)
        _LOD_LIBS.extend(libs)
    return _LOD_LIBS


def texture_matches(tex, e):
    """True when the texture already has the planned sRGB flag and compression (nothing to re-apply)."""
    s = e.settings
    comp = uenum("TextureCompressionSettings", *TEX_COMPRESSION.get(s["compression"], ("TC_DEFAULT",)))
    try:
        return bool(tex.get_editor_property("srgb")) == bool(s["srgb"]) and \
            (comp is None or tex.get_editor_property("compression_settings") == comp)
    except Exception:  # noqa: BLE001
        return False


def import_lod(mesh, index, filename):
    for lib in lod_libraries():
        if not hasattr(lib, "import_lod"):
            continue
        try:
            result = lib.import_lod(mesh, index, filename)
            if isinstance(result, int) and result < 0:
                continue
            return True
        except Exception as exc:  # noqa: BLE001
            warn("import_lod({}, {}) via {}: {}".format(mesh.get_name(), index, type(lib).__name__, exc))
    return False


def apply_complex_as_simple(mesh, e):
    body = get_prop(mesh, "body_setup")
    flag = uenum("CollisionTraceFlag", "CTF_USE_COMPLEX_AS_SIMPLE")
    if body is None or flag is None:
        warn("{}: cannot set UseComplexAsSimple (no body_setup / CollisionTraceFlag)".format(e.name))
        return False
    ok = set_prop(body, "collision_trace_flag", flag, e.name)
    try:
        mesh.modify()
    except Exception:  # noqa: BLE001
        pass
    return ok


def set_nanite(mesh, e, enabled, full_fallback=False):
    """Make the mesh's Nanite flag match the plan (a re-import onto an existing asset keeps its old NaniteSettings, so
    a mesh that used to be Nanite must be switched off explicitly). With full_fallback (Nanite kept on a mesh with a
    hand-built LOD chain) the SM5 fallback is 100 % of LOD0. Returns True when the mesh changed."""
    settings = get_prop(mesh, "nanite_settings")
    if settings is None:
        if enabled:
            warn("{}: no nanite_settings on StaticMesh".format(e.name))
        return False
    changed = bool(get_prop(settings, "enabled", False)) != bool(enabled)
    if changed:
        set_prop(settings, "enabled", bool(enabled), e.name)
    if enabled and full_fallback:
        target = uenum("NaniteFallbackTarget", "PERCENT_TRIANGLES")
        if target is not None and get_prop(settings, "fallback_target") != target:
            set_prop(settings, "fallback_target", target, e.name)
            set_prop(settings, "fallback_percent_triangles", 1.0, e.name)
            changed = True
    if not changed:
        return False
    sub = mesh_subsystem()
    if sub is not None and hasattr(sub, "set_nanite_settings"):
        try:
            sub.set_nanite_settings(mesh, settings, True)
            log("    nanite {}".format("on" + (" (fallback 100 %)" if full_fallback else "") if enabled else "off"))
            return True
        except Exception:  # noqa: BLE001
            pass
    ok = set_prop(mesh, "nanite_settings", settings, e.name)
    if ok:
        try:
            mesh.build()   # set_prop bypasses PostEditChange: rebuild so the render data matches the flag
        except Exception:  # noqa: BLE001
            pass
        log("    nanite {}".format("on" if enabled else "off"))
    return ok


def mesh_sockets(mesh, expected=()):
    """Socket names on the mesh. UStaticMesh.Sockets is a protected property in UE 5.9 Python (get_editor_property
    raises), so read them through GetSocketsByTag("") (every socket without a tag) plus FindSocket for the names we
    expect (FBX SOCKET_ nodes, data-file sockets)."""
    names = []
    try:
        for s in mesh.get_sockets_by_tag("") or []:
            n = str(s.get_editor_property("socket_name"))
            if n not in names:
                names.append(n)
    except Exception as exc:  # noqa: BLE001
        warn("{}: get_sockets_by_tag failed: {}".format(mesh.get_name(), exc))
    for n in expected:
        if n in names:
            continue
        try:
            if mesh.find_socket(n) is not None:
                names.append(n)
        except Exception:  # noqa: BLE001
            pass
    return names


def data_socket_rotation(spec):
    """Socket rotation for a data-JSON socket: "dir" -> socket X axis (yaw, pitch), else identity."""
    rot = unreal.Rotator()
    d = spec.get("dir")
    if d and any(abs(c) > 1e-6 for c in d):
        rot.yaw = math.degrees(math.atan2(d[1], d[0]))
        rot.pitch = math.degrees(math.atan2(d[2], math.hypot(d[0], d[1])))
        rot.roll = 0.0
    return rot


def apply_data_sockets(mesh, e):
    """Add the data-JSON sockets (collect_data_sockets) that the mesh does not have yet, and re-sync the location /
    rotation of data sockets added by an earlier run (never FBX SOCKET_ sockets). Returns the names added/changed."""
    added, synced = [], []
    fbx_sockets = set(e.settings.get("sockets") or [])
    for sname, spec in sorted(e.data_sockets.items()):
        try:
            loc = spec["loc"]
            want_loc = unreal.Vector(loc[0], loc[1], loc[2])
            want_rot = data_socket_rotation(spec)
            sock = mesh.find_socket(sname)
            if sock is not None:
                if sname in fbx_sockets:
                    continue
                have_loc = sock.get_editor_property("relative_location")
                have_rot = sock.get_editor_property("relative_rotation")
                if all(abs(a - b) < 0.01 for a, b in ((have_loc.x, want_loc.x), (have_loc.y, want_loc.y),
                                                      (have_loc.z, want_loc.z), (have_rot.pitch, want_rot.pitch),
                                                      (have_rot.yaw, want_rot.yaw), (have_rot.roll, want_rot.roll))):
                    continue
                sock.set_editor_property("relative_location", want_loc)
                sock.set_editor_property("relative_rotation", want_rot)
                synced.append(sname)
                continue
            sock = unreal.new_object(unreal.StaticMeshSocket, outer=mesh)
            sock.set_editor_property("socket_name", sname)
            sock.set_editor_property("relative_location", want_loc)
            sock.set_editor_property("relative_rotation", want_rot)
            mesh.add_socket(sock)
            added.append(sname)
        except Exception as exc:  # noqa: BLE001
            warn("{}: could not add data socket {} ({}): {}".format(e.name, sname, spec.get("source"), exc))
    if added or synced:
        try:
            mesh.modify()
        except Exception:  # noqa: BLE001
            pass
    if added:
        log("    + {} socket(s) from {}: {}".format(len(added), e.data_sockets[added[0]]["source"], ",".join(added)))
    if synced:
        log("    ~ {} socket(s) re-synced from {}: {}".format(len(synced), e.data_sockets[synced[0]]["source"],
                                                           ",".join(synced)))
    return added + synced


def snapshot_sockets(mesh):
    """[(name, location, rotation, scale, tag)] of every socket. ImportLOD (legacy FBX LOD import) rebuilds the
    mesh and dropped the SOCKET_ sockets of the street clusters; restore_sockets puts them back."""
    out = []
    try:
        socks = list(mesh.get_sockets_by_tag("") or [])
    except Exception:  # noqa: BLE001
        socks = []
    for s in socks:
        try:
            out.append((str(s.get_editor_property("socket_name")), s.get_editor_property("relative_location"),
                        s.get_editor_property("relative_rotation"), s.get_editor_property("relative_scale"),
                        str(s.get_editor_property("tag"))))
        except Exception:  # noqa: BLE001
            continue
    return out


def restore_sockets(mesh, e, kept):
    restored = []
    for name, loc, rot, scale, tag in kept:
        try:
            if mesh.find_socket(name) is not None:
                continue
            sock = unreal.new_object(unreal.StaticMeshSocket, outer=mesh)
            sock.set_editor_property("socket_name", name)
            sock.set_editor_property("relative_location", loc)
            sock.set_editor_property("relative_rotation", rot)
            sock.set_editor_property("relative_scale", scale)
            if tag:
                sock.set_editor_property("tag", tag)
            mesh.add_socket(sock)
            restored.append(name)
        except Exception as exc:  # noqa: BLE001
            warn("{}: could not restore socket {} after the LOD import: {}".format(e.name, name, exc))
    if restored:
        log("    sockets restored after the LOD import: {}".format(",".join(restored)))
    return restored


def apply_screen_sizes(mesh, e):
    """Manifest LOD screen sizes (Auto Compute LOD Screen Size off). True when the mesh changed."""
    if not e.screen_sizes:
        return False
    n = lod_count(mesh)
    if n < 2 or len(e.screen_sizes) < n:
        return False
    want = [float(x) for x in e.screen_sizes[:n]]
    for lib in lod_libraries():
        if not hasattr(lib, "set_lod_screen_sizes"):
            continue
        try:
            have = [float(x) for x in (lib.get_lod_screen_sizes(mesh) or [])]
            if len(have) == n and all(abs(a - b) < 1e-4 for a, b in zip(have, want)) and \
                    not get_prop(mesh, "auto_compute_lod_screen_size", False):
                return False
            if lib.set_lod_screen_sizes(mesh, want):
                log("    LOD screen sizes {}".format(" / ".join("{:g}".format(x) for x in want)))
                return True
        except Exception as exc:  # noqa: BLE001
            warn("{}: set_lod_screen_sizes via {}: {}".format(e.name, type(lib).__name__, exc))
    return False


def mesh_facts(mesh, expected_sockets=()):
    sockets, slots = mesh_sockets(mesh, expected_sockets), []
    for m in get_prop(mesh, "static_materials", []) or []:
        n = get_prop(m, ("material_slot_name", "imported_material_slot_name"))
        if n is not None:
            slots.append(str(n))
    return sockets, slots


def unreal_import(entries, opts, staging):
    """Imports entries; returns rel -> result dict."""
    results = {}
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    prev_fbx = None
    if any(e.kind == "mesh" for e in entries) and not opts.interchange:
        if not hasattr(unreal, "FbxImportUI"):
            warn("unreal.FbxImportUI is missing; falling back to Interchange (sockets/UCX still import)")
        else:
            prev_fbx = force_legacy_fbx()
    try:
        chunk = 20
        for start in range(0, len(entries), chunk):
            batch = entries[start:start + chunk]
            tasks = []
            for e in batch:
                try:
                    tasks.append((make_task(e, stage_file(e, staging, opts)), e))
                except Exception as exc:  # noqa: BLE001
                    error("{}: could not build import task: {}".format(e.rel, exc))
            if not tasks:
                continue
            try:
                tools.import_asset_tasks([t for t, _e in tasks])
            except Exception as exc:  # noqa: BLE001
                error("import batch {}..{} failed: {}".format(start, start + len(batch), exc))
                continue
            for task, e in tasks:
                try:
                    results[e.rel] = post_import(task, e, opts, staging)
                except Exception as exc:  # noqa: BLE001
                    error("{}: post-import failed: {}\n{}".format(e.rel, exc, traceback.format_exc()))
    finally:
        restore_fbx(prev_fbx)
    return results


def post_import(task, e, opts, staging):
    objs = find_imported(task, e)
    if not objs:
        error("{}: import produced nothing".format(e.rel))
        return None
    if e.kind == "texture":
        tex = next((o for o in objs if isinstance(o, unreal.Texture)), None)
        if tex is None:
            error("{}: imported object is not a texture ({})".format(e.rel, type(objs[0]).__name__))
            return None
        configure_texture(tex, e)
        log("  texture {} -> {}".format(e.rel, tex.get_path_name()))
        return {"path": tex.get_path_name()}

    meshes = [o for o in objs if isinstance(o, unreal.StaticMesh)]
    if not meshes:
        error("{}: no StaticMesh among {}".format(e.rel, [type(o).__name__ for o in objs]))
        return None
    return finish_mesh(meshes, e, opts, staging, fresh=True)


def lod_count(mesh):
    try:
        return int(mesh.get_num_lods())
    except Exception:  # noqa: BLE001
        lib = getattr(unreal, "EditorStaticMeshLibrary", None)
        return int(lib.get_lod_count(mesh)) if lib is not None else 1


def import_lods(mesh, e, opts, staging, fresh):
    """Fill LOD slots 1..n from the _LODn files. A fresh base import replaces the LOD chain, so every file is
    imported; in --fixup mode only the slots the mesh is missing are. Returns the LOD list for the JSON."""
    lods = []
    if not e.lods or opts.no_lods:
        return lods
    have = lod_count(mesh)
    for idx, rel, abs_path in e.lods:
        if not fresh and idx < have:
            lods.append({"index": idx, "source": rel})
            continue
        src = abs_path
        if not opts.no_staging:
            src = stage_file(Entry(abs_path, rel, e.group), staging, opts)
        if import_lod(mesh, idx, src) and lod_count(mesh) > idx:
            lods.append({"index": idx, "source": rel})
            log("    LOD{} <- {}".format(idx, rel))
        else:
            error("{}: LOD{} import failed ({}); mesh has {} LOD(s)".format(e.name, idx, rel, lod_count(mesh)))
            break   # later LOD slots need this one
    return lods


def baked_rock_slot(mesh, e):
    """The canyon's walls and mesas have one material each, named after the piece (SourceArt/CanyonRock/rock). A re-import keeps
    the slots and the LOD section table of the mesh that was there before, so both are set here: one slot, on every LOD."""
    piece = e.name.replace("SM_Canyon_", "", 1)
    if not os.path.isfile(os.path.join(_SOURCE_ART, "CanyonRock", "textures", "T_CanyonR_{}_M.png".format(piece))):
        return False
    sms = mesh_subsystem() or unreal.new_object(unreal.StaticMeshEditorSubsystem)
    for lod in range(lod_count(mesh)):
        for sec in range(mesh.get_num_sections(lod)):
            if sms.get_lod_material_slot(mesh, lod, sec) != 0:
                sms.set_lod_material_slot(mesh, 0, lod, sec)
    mats = list(mesh.get_editor_property("static_materials"))[:1]
    mats[0].set_editor_property("material_slot_name", "M_CanyonR_" + piece)
    mesh.set_editor_property("static_materials", mats)
    names = [str(m.material_slot_name) for m in mesh.get_editor_property("static_materials")]
    slots = [sms.get_lod_material_slot(mesh, lod, 0) for lod in range(lod_count(mesh))]
    if names != ["M_CanyonR_" + piece] or any(slots):
        error("{}: baked rock slot not set: {} {}".format(e.name, names, slots))
    return True


def finish_mesh(meshes, e, opts, staging, fresh):
    """Post-import (or --fixup) steps on an imported mesh: collision flag, LODs, Nanite, data sockets, facts, save."""
    expected = "{}/{}".format(e.dest(), safe_segment(e.name))
    mesh = next((m for m in meshes if m.get_path_name().split(".")[0] == expected), meshes[0])
    st = e.settings
    if st["complex_as_simple"] and fresh:
        apply_complex_as_simple(mesh, e)
    kept = snapshot_sockets(mesh)
    lods_before = lod_count(mesh)
    # Nanite first: every ImportLOD rebuilds the mesh, and a re-import onto a formerly Nanite asset would otherwise
    # rebuild Nanite data once per LOD before the flag is switched off.
    nanite_changed = set_nanite(mesh, e, st["nanite"], full_fallback=bool(e.lods))
    lods = import_lods(mesh, e, opts, staging, fresh)
    lods_changed = fresh or lod_count(mesh) != lods_before
    if lods and baked_rock_slot(mesh, e):
        log("    baked rock: one slot on every LOD")
    restored = restore_sockets(mesh, e, kept) if lods else []
    sized = apply_screen_sizes(mesh, e)
    added = apply_data_sockets(mesh, e) if e.data_sockets else []
    added = added + restored + (["(screen sizes)"] if sized else []) + (["(nanite)"] if nanite_changed else [])
    sockets, slots = mesh_facts(mesh, list(st["sockets"]) + sorted(e.data_sockets))
    if lods_changed or added:
        for m in meshes:
            unreal.EditorAssetLibrary.save_loaded_asset(m, only_if_is_dirty=False)
    missing_socks = [s for s in st["sockets"] if s not in sockets]
    if missing_socks:
        warn("{}: FBX SOCKET_ nodes {} did not become mesh sockets (has {})".format(e.name, missing_socks, sockets))
    result = {"path": mesh.get_path_name(), "lods": lods, "sockets": sockets,
              "material_slots": slots or st["material_slots"]}
    if len(meshes) > 1:
        result["parts"] = sorted(m.get_path_name() for m in meshes)
    log("  mesh {} -> {} (collision {}, nanite {}, {} LOD(s) total, sockets {})".format(
        e.rel, mesh.get_path_name(), st["collision"], st["nanite"], lod_count(mesh), ",".join(sockets) or "-"))
    return result


def unreal_fixup(entries, opts, staging):
    """--fixup: no re-import. For entries whose asset already exists: re-apply texture settings, fill missing LOD slots
    from the _LODn files, add data-JSON sockets, and refresh the JSON facts. Entries without an asset are imported."""
    results = {}
    todo = []
    prev_fbx = force_legacy_fbx() if (not opts.interchange and hasattr(unreal, "FbxImportUI")) else None
    try:
        for e in entries:
            pkg = "{}/{}".format(e.dest(), safe_segment(e.name))
            if e.kind == "mesh" and not e.settings.get("combine_meshes", True):
                parts = [p for p in unreal.EditorAssetLibrary.list_assets(e.dest(), recursive=False, include_folder=False)
                         if p.rsplit("/", 1)[-1].startswith(safe_segment(e.name) + "_")]
                if parts:
                    results[e.rel] = {"path": parts[0], "parts": sorted(parts), "lods": [],
                                      "sockets": [], "material_slots": e.settings["material_slots"]}
                    continue
            if not unreal.EditorAssetLibrary.does_asset_exist(pkg):
                todo.append(e)
                continue
            try:
                obj = unreal.EditorAssetLibrary.load_asset(pkg)
                if e.kind == "texture":
                    if isinstance(obj, unreal.Texture):
                        if not texture_matches(obj, e):
                            configure_texture(obj, e)
                            log("  texture {}: settings re-applied".format(e.name))
                        results[e.rel] = {"path": obj.get_path_name()}
                    continue
                if isinstance(obj, unreal.StaticMesh):
                    results[e.rel] = finish_mesh([obj], e, opts, staging, fresh=False)
            except Exception as exc:  # noqa: BLE001
                error("{}: fixup failed: {}\n{}".format(e.rel, exc, traceback.format_exc()))
    finally:
        restore_fbx(prev_fbx)
    if todo:
        log("fixup: {} entries have no asset yet; importing them".format(len(todo)))
        results.update(unreal_import(todo, opts, staging))
    return results


# ----------------------------------------------------------------------------------------- reporting

def print_plan(plan, entries, opts, assets_src):
    if not opts.quiet:
        log("{:<10} {:<20} {:<42} {}".format("kind", "group", "asset", "details"))
        for e in entries:
            st = e.settings
            if e.kind == "mesh":
                bits = ["col=" + st["collision"] + ("({})".format(st["ucx_hulls"]) if st["ucx_hulls"] else "")]
                if st["nanite"]:
                    bits.append("nanite")
                if not st["combine_meshes"]:
                    bits.append("no-combine")
                if st["import_textures"]:
                    bits.append("fbx-textures")
                if e.lods:
                    bits.append("LODs=" + ",".join(str(i) for i, _r, _a in e.lods))
                if st["lod_group"]:
                    bits.append("lodgroup=" + st["lod_group"])
                if st["sockets"]:
                    bits.append("sockets=" + ",".join(st["sockets"][:6]) + ("..." if len(st["sockets"]) > 6 else ""))
                if e.car_role:
                    bits.append("car={}:{}".format(e.car_id, e.car_role))
            else:
                bits = [st["compression"], "sRGB" if st["srgb"] else "linear"]
                if st["flip_green"]:
                    bits.append("flipG")
                for k in ("lod_group", "mips", "filter", "max_texture_size", "address_x", "address_y"):
                    if st.get(k):
                        bits.append("{}={}".format(k, st[k]))
            log("{:<10} {:<20} {:<42} {}  <- {}".format(e.kind, e.group, e.key, " ".join(bits), e.rel))

    # Summary table per group.
    rows = {}
    for e in entries:
        r = rows.setdefault(e.group, {"mesh": 0, "texture": 0, "lods": 0, "nanite": 0, "ucx": 0, "cas": 0})
        r[e.kind] += 1
        r["lods"] += len(e.lods)
        if e.kind == "mesh":
            r["nanite"] += 1 if e.settings["nanite"] else 0
            r["ucx"] += 1 if e.settings["collision"] == "ucx" else 0
            r["cas"] += 1 if e.settings["collision"] == "complex_as_simple" else 0
    skipped = {}
    for _rel, _why, g in plan.skipped:
        if g in rows or not (opts.only or opts.limit is not None):
            skipped[g] = skipped.get(g, 0) + 1
    log("")
    log("{:<22} {:>6} {:>8} {:>6} {:>5} {:>5} {:>7} {:>8}".format(
        "group", "meshes", "textures", "LODs", "UCX", "CaS", "nanite", "skipped"))
    tot = {"mesh": 0, "texture": 0, "lods": 0, "ucx": 0, "cas": 0, "nanite": 0, "skipped": 0}
    for g in sorted(set(rows) | set(skipped)):
        r = rows.get(g, {"mesh": 0, "texture": 0, "lods": 0, "nanite": 0, "ucx": 0, "cas": 0})
        log("{:<22} {:>6} {:>8} {:>6} {:>5} {:>5} {:>7} {:>8}".format(
            g, r["mesh"], r["texture"], r["lods"], r["ucx"], r["cas"], r["nanite"], skipped.get(g, 0)))
        for k in ("mesh", "texture", "lods", "ucx", "cas", "nanite"):
            tot[k] += r[k]
        tot["skipped"] += skipped.get(g, 0)
    log("{:<22} {:>6} {:>8} {:>6} {:>5} {:>5} {:>7} {:>8}".format(
        "TOTAL", tot["mesh"], tot["texture"], tot["lods"], tot["ucx"], tot["cas"], tot["nanite"], tot["skipped"]))
    if plan.cars:
        for cid, car in plan.cars.items():
            roles = sorted({e.car_role for e in entries if e.car_id == cid and e.car_role})
            log("car {} [{}]: roles {} car.json {}".format(cid, car["status"], ",".join(roles) or "-",
                                                           "yes" if car.get("car_json") else "no"))
    if plan.data_files:
        log("data files (not imported, listed in JSON): {}".format(", ".join(sorted(plan.data_files))))
    reasons = {}
    for rel, why, _g in plan.skipped:
        reasons[why] = reasons.get(why, 0) + 1
    if reasons:
        log("skipped: " + "; ".join("{} x{}".format(k, v) for k, v in sorted(reasons.items())))
    if plan.unresolved:
        log("unresolved manifest items ({}):".format(len(plan.unresolved)))
        for g, label, problem in plan.unresolved:
            log("  [{}] {}: {}".format(g, label, problem))


def finish(raise_on_fail=False):
    if ERRORS:
        line = "APEX_IMPORT: FAILED ({})".format(len(ERRORS))
        if IN_UNREAL:
            unreal.log_error(line)
            if raise_on_fail:
                raise RuntimeError(line)
        else:
            print(line)
        return 1
    line = "APEX_IMPORT: OK ({} warnings)".format(len(WARNINGS))
    if IN_UNREAL:
        unreal.log(line)
    else:
        print(line)
    return 0


# ----------------------------------------------------------------------------------------- main

def main(argv=None, raise_on_fail=False):
    del ERRORS[:]
    del WARNINGS[:]
    del _SUBSYSTEM[:]
    del _LOD_LIBS[:]
    _FBX_CACHE.clear()
    if argv is None:
        argv = [a for a in sys.argv[1:] if a and a.strip()]
    elif isinstance(argv, str):
        argv = argv.split()
    try:
        opts = parse_options(argv)
    except SystemExit as exc:      # argparse --help / bad args must not kill the editor
        return int(exc.code or 0)

    project_dir, assets_src, output, staging = resolve_paths()
    log("assets-src: {}".format(assets_src))
    log("output:     {}".format(output))
    for p in (output, staging, project_dir):
        if is_inside(p, assets_src):
            error("{} is inside assets-src; refusing to run".format(p))
            return finish(raise_on_fail)
    if not os.path.isdir(assets_src):
        error("assets-src not found at {} (set APEX_ASSETS_SRC)".format(assets_src))
        return finish(raise_on_fail)

    try:
        plan = collect(assets_src, opts)
    except Exception as exc:  # noqa: BLE001
        error("manifest parsing failed: {}\n{}".format(exc, traceback.format_exc()))
        return finish(raise_on_fail)
    entries = apply_filters(plan, opts)
    if opts.only or opts.limit is not None:
        log("filters: only={} limit={} -> {} of {} entries".format(opts.only or "-", opts.limit, len(entries),
                                                                  len(plan.entries)))

    if opts.dry_run:
        print_plan(plan, entries, opts, assets_src)
        if opts.plan_out:
            try:
                write_json(planned_doc(plan, entries, None, assets_src), os.path.abspath(opts.plan_out), assets_src, stage=False)
                log("plan written to {}".format(os.path.abspath(opts.plan_out)))
            except Exception as exc:  # noqa: BLE001
                error("could not write plan: {}".format(exc))
        log("dry run: nothing imported, {} not written".format(os.path.basename(output)))
        return finish(raise_on_fail)

    results = unreal_fixup(entries, opts, staging) if opts.fixup else unreal_import(entries, opts, staging)
    doc = planned_doc(plan, entries, results, assets_src)
    if not opts.fresh:
        doc = merge_docs(load_previous(output), doc)
    prune_stale_sources(doc, assets_src)
    prune_missing(doc)
    try:
        write_json(doc, output, assets_src)
        log("wrote {} ({} cars, {} assets)".format(output, len(doc["cars"]), len(doc["assets"])))
    except Exception as exc:  # noqa: BLE001
        error("could not write {}: {}".format(output, exc))
    opts.quiet = True
    print_plan(plan, entries, opts, assets_src)
    ok = sum(1 for e in entries if results.get(e.rel))
    log("imported {}/{} entries".format(ok, len(entries)))
    return finish(raise_on_fail)


# Unreal's -script runner and the editor's "py file.py" execute the file as __main__; a plain
# "import apex_import_assets" only defines main().
if __name__ != "apex_import_assets":
    _code = main(raise_on_fail=IN_UNREAL)
    if not IN_UNREAL:
        sys.exit(_code)
