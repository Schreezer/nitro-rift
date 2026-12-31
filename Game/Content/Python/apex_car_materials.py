"""NITRO RIFT car materials (Unreal Editor Python). Safe to run any number of times.

Builds the AAA car material library under /Game/NeonApex/Materials/Car/ and one material instance per car
material slot, driven entirely by Game/Content/NeonApex/Data/imported_assets.json -> "cars" (each car's
car_json: materials, material_slots, paint_setup, paint_variants, exhaust_heat_tint, textures). Nothing in
here is specific to one car: a new car with the same car.json keys gets its instances on the next run.

Master materials (graphs are rebuilt from scratch on every run; existing assets are kept)
----------------------------------------------------------------------------------------
  M_Apex_CarPaint     clear coat: BaseColor, AccentColor (pearl), Metallic, Roughness, ClearCoat,
                      ClearCoatRoughness, flake layer (FlakeNormal, FlakeScale, FlakeIntensity, sparkle that
                      crowds into the highlights), fresnel rim tint, Dirt (0 = clean), EmissiveStrength
  M_Apex_CarGlass     dark tinted translucent, Surface ForwardShading + SSR, fresnel opacity
  M_Apex_Mirror       chrome, roughness ~0; optional CaptureTexture (rear-view scene capture) via CaptureAmount
  M_Apex_Chrome       polished metal
  M_Apex_CarTrim      trim sheet BC/N/ORM (UseBaseColorTexture / UseNormalTexture / UseORMTexture switches)
  M_Apex_Carbon       clear-coated carbon twill (N/ORM), weave visible through the coat
  M_Apex_Tire         trim sheet BC/N/ORM (sidewall + tread bands), Dust
  M_Apex_Rim          clear-coated painted/anodised metal, BrakeDust
  M_Apex_Caliper      clear-coated caliper paint, BrakeDust, EmissiveStrength
  M_Apex_BrakeDisc    metal disc, Glow 0..1 -> dark red -> orange -> yellow-hot emissive
  M_Apex_CarLight     LED strips: Color (emission), Intensity, BrakeIntensity + Braking, LensColor
  M_Apex_CarInterior  grained leather with a soft sheen (apex_surface_detail.py)
  M_Apex_Exhaust      titanium heat-tint ramp along UV0.v (TintColor0..7 / TintPos0..7), HeatGlow for nitro
  M_Apex_ExhaustFlame unlit additive nitro cone/plume: Color, OuterColor, Intensity, noise flicker
  M_Apex_HeatShimmer  refraction-only quad: Amount, Strength, Speed, Scale
  M_Apex_HeadlightPool  road decal: the player's dipped beams on the asphalt at night (Beam, Reach, Gain)

Material instances
------------------
  MI_Car_<Slot>                 one per material slot (slot name without the "M_" prefix: M_Paint -> MI_Car_Paint),
                                values/textures from the first car (ready cars first, then by id) that defines it.
                                Created for the union of: every car's car.json material_slots + materials keys,
                                the slots actually found on the imported meshes, and the standard slots of
                                assets-src/CONVENTIONS.md.
  MI_Car_<Car>_<Slot>           per-car override of every slot that car has (its own colours and trim textures).
                                Game code should try MI_Car_<Car>_<Slot> first, then MI_Car_<Slot>.
  MI_Car_Caliper                M_Apex_Caliper with the reference car's accent paint (calipers use M_PaintAccent;
                                optional override for the caliper meshes).
  MI_CarPaint_<Car>_<Variant>   one per car.json paint variant (M_Paint), e.g. MI_CarPaint_Vanta_RiftViolet
  MI_CarPaintAccent_<Car>_<Variant>  the same variant's accent colour for the M_PaintAccent slot
  <Car> = the car id (the "cars" key, which the game also uses: AApexVehicle::FindCarMaterialInstance) and
  <Variant> = variant "name", both with every word capitalised and non-alphanumerics removed ("vanta" -> "Vanta").

How to run
----------
Interactive: Tools > Execute Python Script... and pick this file, or from the Python console:
    import apex_car_materials; apex_car_materials.main()
Headless:
    UnrealEditor-Cmd Game/NeonApex.uproject -run=pythonscript -script=<abs path to this file> -unattended -nosplash
The last log line is "APEX_CAR_MATERIALS: OK" or "APEX_CAR_MATERIALS: FAILED (<n> errors)". When executed as a
script it raises on failure so a commandlet exits non-zero; main() itself returns the error count.

Outside Unreal (plain python3) the script prints the material/instance plan it would create, which is handy for
checking a new car.json:  python3 Game/Content/Python/apex_car_materials.py
"""

import json
import math
import os
import re
import traceback

try:
    import unreal
except ImportError:  # plain python3: plan-only mode, see plan_main()
    unreal = None

PREFIX = "[apex_car_materials]"
CAR_DIR = "/Game/NeonApex/Materials/Car"
DATA_REL = "NeonApex/Data/imported_assets.json"
STAGED_REL = "NeonApex/Data/src"

ERRORS = []
WARNINGS = []

if unreal is not None:
    import apex_surface_detail as DETAIL
    MEL = unreal.MaterialEditingLibrary
    EAL = unreal.EditorAssetLibrary
    MP = unreal.MaterialProperty

# Standard slots from assets-src/CONVENTIONS.md ("keep them stable across LODs and across cars").
STANDARD_SLOTS = (
    "M_Paint", "M_PaintAccent", "M_Carbon", "M_Glass", "M_Chrome", "M_Trim", "M_Tire", "M_Rim", "M_Brake",
    "M_Headlight", "M_Taillight", "M_Brakelight", "M_NeonUnderglow", "M_Interior", "M_Exhaust", "M_Mirror",
)

# Known slot -> master. Unknown slots of future cars are classified from their car.json entry (master_for_slot).
SLOT_MASTERS = {
    "M_Paint": "M_Apex_CarPaint",
    "M_PaintAccent": "M_Apex_CarPaint",
    "M_Glass": "M_Apex_CarGlass",
    "M_Mirror": "M_Apex_Mirror",
    "M_Chrome": "M_Apex_Chrome",
    "M_Trim": "M_Apex_CarTrim",
    "M_Carbon": "M_Apex_Carbon",
    "M_Tire": "M_Apex_Tire",
    "M_Rim": "M_Apex_Rim",
    "M_Brake": "M_Apex_BrakeDisc",
    "M_Caliper": "M_Apex_Caliper",
    "M_Headlight": "M_Apex_CarLight",
    "M_Taillight": "M_Apex_CarLight",
    "M_Brakelight": "M_Apex_CarLight",
    "M_NeonUnderglow": "M_Apex_CarLight",
    "M_Interior": "M_Apex_CarInterior",
    "M_Exhaust": "M_Apex_Exhaust",
    # Extra slots of single cars (assets-src/cars/README.md "Extra material slots").
    "M_PaintLivery": "M_Apex_CarPaint",       # Nova Zero livery panels: car paint in the variant's livery_hex
    "M_InteriorAccent": "M_Apex_CarInterior",  # Aurora two-tone cabin: "build it like M_Interior with its own colour"
    "M_LightBar": "M_Apex_CarLight",          # Ironclad amber roof bar
}

# Base colour parameter name per master (everything else uses "Color").
COLOR_PARAM = {"M_Apex_CarPaint": "BaseColor", "M_Apex_CarLight": "LensColor"}

MAX_TINT_STOPS = 8

# Rear lamp bars, measured from the body meshes: slot -> up to 4 of (|y|, z, half width, half height) in cm and the angle in
# degrees, car space, right half (the left mirrors it). The light material draws a bulb line and lens depth inside each one;
# without an entry a lamp is an even strip.
MAX_LAMP_BARS = 4
LAMP_BARS = {
    ("aurora", "M_Taillight"): ((39.7, 64.8, 19.9, 2.25, -6), (0.0, 41.2, 2.25, 4.0, 0)),
    ("aurora", "M_Brakelight"): ((10.0, 66.8, 7.0, 1.2, 0),),
    ("bulldog", "M_Taillight"): ((30.0, 74.5, 6.9, 6.9, 0), (57.5, 74.5, 6.9, 6.9, 0)),
    ("bulldog", "M_Brakelight"): ((30.0, 74.5, 4.3, 4.3, 0), (57.5, 74.5, 4.3, 4.3, 0)),
    ("hexrunner", "M_Taillight"): ((70.0, 77.5, 4.4, 5.0, 0), (26.0, 77.5, 24.0, 0.7, 0)),
    ("hexrunner", "M_Brakelight"): ((57.0, 77.5, 4.4, 5.0, 0),),
    ("ironclad", "M_Taillight"): ((66.0, 80.0, 18.0, 1.5, 0),),
    ("ironclad", "M_Brakelight"): ((23.0, 80.0, 17.0, 1.5, 0),),
    ("kestrel", "M_Taillight"): ((62.0, 71.5, 16.0, 0.7, 0), (63.5, 68.5, 15.5, 0.5, 0), (65.0, 65.7, 15.0, 0.4, 0)),
    ("kestrel", "M_Brakelight"): ((24.0, 70.0, 14.0, 1.1, 0), (0.0, 36.8, 7.0, 1.1, 0)),
    ("novazero", "M_Taillight"): ((95.6, 96.5, 0.74, 10.4, 0), (61.5, 66.1, 20.5, 1.56, 1), (85.2, 59.0, 1.08, 9.1, 0)),
    ("novazero", "M_Brakelight"): ((34.5, 65.9, 3.5, 1.5, 0), (0.0, 46.5, 5.0, 1.5, 0)),
    ("phantomx", "M_Taillight"): ((40.3, 63.0, 18.3, 1.13, -1),),
    ("phantomx", "M_Brakelight"): ((0.0, 63.8, 20.0, 1.1, 0),),
    ("sparrow", "M_Taillight"): ((72.5, 74.0, 2.0, 13.5, 0), (0.0, 59.0, 5.0, 1.2, 0)),
    ("sparrow", "M_Brakelight"): ((0.0, 120.1, 25.9, 0.54, 0), (63.5, 74.0, 1.5, 12.0, 0)),
    ("spectre", "M_Brakelight"): ((0.0, 64.0, 20.0, 1.3, 0),),
    ("vanta", "M_Taillight"): ((57.0, 70.0, 17.0, 1.7, 0), (78.4, 60.5, 1.41, 8.6, 0)),
    ("vanta", "M_Brakelight"): ((20.0, 70.0, 16.0, 1.7, 0),),
}

# A generic polished-titanium ramp used as the master default; instances get each car's exhaust_heat_tint.
DEFAULT_TINT_RAMP = (
    (0.0, "#C8CCD2"), (0.06, "#D2AE66"), (0.14, "#B97F2C"), (0.24, "#3C5ED0"),
    (0.38, "#6E3AF0"), (0.68, "#24143A"), (1.0, "#09080E"),
)

# Engine textures used as master defaults when no car ships a texture for that role.
ENGINE_TEXTURES = {  # UE-API-CHECK: engine content paths (stable since UE4)
    "color": "/Engine/EngineResources/DefaultTexture.DefaultTexture",
    "normal": "/Engine/EngineMaterials/DefaultNormal.DefaultNormal",
    "masks": "/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture",
    "black": "/Engine/EngineResources/Black.Black",
}


# ----------------------------------------------------------------------------------------- logging

def log(msg):
    if unreal is not None:
        unreal.log("{} {}".format(PREFIX, msg))
    else:
        print("{} {}".format(PREFIX, msg))


def warn(msg):
    WARNINGS.append(msg)
    if unreal is not None:
        unreal.log_warning("{} WARNING: {}".format(PREFIX, msg))
    else:
        print("{} WARNING: {}".format(PREFIX, msg))


def error(msg):
    ERRORS.append(msg)
    if unreal is not None:
        unreal.log_error("{} ERROR: {}".format(PREFIX, msg))
    else:
        print("{} ERROR: {}".format(PREFIX, msg))


_WARNED_ONCE = set()


def warn_once(key, msg):
    if key not in _WARNED_ONCE:
        _WARNED_ONCE.add(key)
        warn(msg)


# ----------------------------------------------------------------------------------------- small utils

def srgb_to_linear(c):
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def hex_rgb(value, default=(1.0, 1.0, 1.0)):
    """'#RRGGBB' (sRGB, as written in car.json) -> linear (r, g, b)."""
    if not isinstance(value, str):
        return default
    h = value.strip().lstrip("#")
    if len(h) != 6 or not re.match(r"^[0-9A-Fa-f]{6}$", h):
        return default
    return tuple(srgb_to_linear(int(h[i:i + 2], 16) / 255.0) for i in (0, 2, 4))


def pascal(text):
    """'Rift Violet' -> 'RiftViolet', 'vanta' -> 'Vanta', 'gt-r 2' -> 'GtR2'."""
    words = [w for w in re.split(r"[^A-Za-z0-9]+", str(text or "")) if w]
    return "".join(w[:1].upper() + w[1:] for w in words)


def slot_suffix(slot):
    """Material slot -> instance suffix: 'M_Paint' -> 'Paint', 'M_NeonUnderglow' -> 'NeonUnderglow'."""
    s = str(slot)
    if s.startswith("M_"):
        s = s[2:]
    return re.sub(r"[^A-Za-z0-9_]", "", s)


def slot_mi_name(slot):
    return "MI_Car_{}".format(slot_suffix(slot))


def car_slot_mi_name(car_name, slot):
    return "MI_Car_{}_{}".format(car_name, slot_suffix(slot))


def num(value, default):
    try:
        return float(value)
    except (TypeError, ValueError):
        return float(default)


def enum_value(enum_cls, *names):
    """First enum member that exists. Enum names occasionally get renamed between engine versions."""
    for name in names:
        if hasattr(enum_cls, name):
            return getattr(enum_cls, name)
    raise AttributeError("{} has none of {}".format(getattr(enum_cls, "__name__", enum_cls), names))


def set_prop(obj, name, value, required=True):
    try:
        obj.set_editor_property(name, value)
        return True
    except Exception as exc:  # noqa: BLE001 - editor property errors come in several types
        msg = "{}.{} = {!r} failed: {}".format(obj.get_name(), name, value, exc)
        if required:
            error(msg)
        else:
            warn_once(name, msg)
        return False


def get_prop(obj, name, default=None):
    try:
        return obj.get_editor_property(name)
    except Exception:  # noqa: BLE001
        return default


# ----------------------------------------------------------------------------------------- car data

class Car(object):
    """One entry of imported_assets.json "cars" plus its car.json."""

    def __init__(self, cid, entry, cj):
        self.id = cid
        self.entry = entry or {}
        self.cj = cj or {}
        # Asset token for MI_Car_<Car>_<Slot>: from the id (not car.json "name", which may differ from the id and
        # would no longer match the C++ lookup, which only knows the id).
        self.name = pascal(cid) or pascal(self.cj.get("name")) or "Car"
        self.status = str(self.entry.get("status") or "wip")
        self.textures = dict(self.entry.get("textures") or {})      # texture name -> object path
        self.tex_info = dict(self.cj.get("textures") or {})         # texture name -> {used_by, normal, ...}
        self.materials = dict(self.cj.get("materials") or {})       # slot -> {color, metallic, ...}
        self.mesh_slots = {}                                         # slot -> [mesh names] (filled at runtime)

    def slots(self):
        out = set(self.cj.get("material_slots") or [])
        out.update(self.materials.keys())
        out.update(self.mesh_slots.keys())
        return out

    def slot_textures(self, slot):
        """{role: object path} for textures whose car.json used_by lists this slot. Roles: BC, N, ORM, E, M."""
        out = {}
        for tname, info in sorted(self.tex_info.items()):
            used = [str(u).split("(")[0].strip() for u in (info or {}).get("used_by", [])]
            if slot not in used:
                continue
            path = self.textures.get(tname)
            role = texture_role(tname)
            if path and role and role not in out:
                out[role] = path
        return out

    def flake_texture(self):
        tex = self.slot_textures("M_Paint").get("N")
        if tex:
            return tex
        for tname, path in sorted(self.textures.items()):
            if "flake" in tname.lower() and texture_role(tname) == "N":
                return path
        # Shared flake normal imported from assets-src/cars/_shared (not listed per car).
        shared = "/Game/NeonApex/Imported/cars/_shared/T_CarPaint_Flake_N.T_CarPaint_Flake_N"
        if unreal is not None and unreal.EditorAssetLibrary.does_asset_exist(shared.split(".")[0]):
            return shared
        return None

    def default_variant(self):
        variants = [v for v in (self.cj.get("paint_variants") or []) if isinstance(v, dict)]
        want = self.cj.get("default_variant")
        for v in variants:
            if v.get("name") == want:
                return v
        return variants[0] if variants else None

    def mesh_paths(self):
        """Object paths of every imported mesh of this car (body, wheels, calipers, other SM_ in the folder)."""
        paths = []
        for key in ("body", "wheel_front", "wheel_front_r", "wheel_rear", "wheel_rear_r"):
            p = self.entry.get(key)
            if p:
                paths.append(p)
        folder = self.folder()
        for cal in (self.cj.get("calipers") or {}).values():
            mesh = (cal or {}).get("mesh")
            if mesh and folder:
                paths.append("{}/{}.{}".format(folder, mesh, mesh))
        out = []
        for p in paths:
            if p not in out:
                out.append(p)
        return out

    def folder(self):
        src = self.entry.get("source_dir") or "cars/{}".format(self.id)
        return "/Game/NeonApex/Imported/{}".format(src.strip("/"))


def texture_role(tname):
    m = re.search(r"_(BC|N|ORM|E|M)$", tname)
    return m.group(1) if m else None


def content_dir():
    if unreal is not None:
        return unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_content_dir())
    return os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def load_staged_car_json(cid):
    base = os.path.join(content_dir(), STAGED_REL)
    for rel in ("cars_{0}/{0}/car.json".format(cid), "cars_{0}/car.json".format(cid), "cars/{0}/car.json".format(cid)):
        path = os.path.join(base, rel)
        if os.path.isfile(path):
            try:
                with open(path, "r") as fh:
                    return json.load(fh)
            except (IOError, OSError, ValueError) as exc:
                warn("could not read {}: {}".format(path, exc))
    return None


def load_cars():
    path = os.path.join(content_dir(), DATA_REL)
    if not os.path.isfile(path):
        error("{} not found: run apex_import_assets.py first".format(path))
        return [], {}
    try:
        with open(path, "r") as fh:
            doc = json.load(fh)
    except (IOError, OSError, ValueError) as exc:
        error("could not read {}: {}".format(path, exc))
        return [], {}
    cars = []
    for cid, entry in sorted((doc.get("cars") or {}).items()):
        cj = (entry or {}).get("car_json") or load_staged_car_json(cid)
        if not cj:
            warn("car {} has no car_json (and no staged car.json); skipped".format(cid))
            continue
        cars.append(Car(cid, entry, cj))
    # Ready cars provide the shared MI_Car_<Slot> values before work-in-progress ones.
    cars.sort(key=lambda c: (c.status.lower() != "ready", c.id))
    log("cars: {}".format(", ".join("{} ({}, {})".format(c.id, c.name, c.status) for c in cars) or "none"))
    return cars, doc


def master_for_slot(slot, mat, textures):
    if slot in SLOT_MASTERS:
        return SLOT_MASTERS[slot]
    low = slot.lower()
    mat = mat or {}
    if "emission" in mat or any(k in low for k in ("light", "glow", "led", "lamp")):
        return "M_Apex_CarLight"
    if "alpha" in mat or "glass" in low:
        return "M_Apex_CarGlass"
    if "mirror" in low:
        return "M_Apex_Mirror"
    if "exhaust" in low:
        return "M_Apex_Exhaust"
    if "caliper" in low:
        return "M_Apex_Caliper"
    if "brake" in low or "disc" in low:
        return "M_Apex_BrakeDisc"
    if "tire" in low or "tyre" in low:
        return "M_Apex_Tire"
    if "carbon" in low:
        return "M_Apex_Carbon"
    if "paint" in low:
        return "M_Apex_CarPaint"
    if textures:
        return "M_Apex_CarTrim"
    if num(mat.get("metallic"), 0.0) >= 0.9 and num(mat.get("roughness"), 1.0) <= 0.1:
        return "M_Apex_Chrome"
    if "coat" in mat:
        return "M_Apex_Rim"
    return "M_Apex_CarTrim"


# ----------------------------------------------------------------------------------------- parameter plans

class ParamSet(object):
    def __init__(self):
        self.scalars = {}
        self.vectors = {}
        self.textures = {}

    def s(self, name, value):
        self.scalars[name] = float(value)

    def v(self, name, rgb):
        self.vectors[name] = tuple(rgb)

    def t(self, name, path):
        if path:
            self.textures[name] = path


def tint_ramp(car, slot):
    tint = car.cj.get("exhaust_heat_tint") or {}
    if tint.get("slot", "M_Exhaust") != slot:
        return None
    stops = []
    for stop in tint.get("ramp") or []:
        if isinstance(stop, dict) and "pos" in stop and "hex" in stop:
            stops.append((num(stop["pos"], 0.0), stop["hex"]))
    stops.sort(key=lambda s: s[0])
    if len(stops) > MAX_TINT_STOPS:
        warn("{}: exhaust_heat_tint has {} stops, using the first {}".format(car.id, len(stops), MAX_TINT_STOPS))
        stops = stops[:MAX_TINT_STOPS]
    return stops or None


def apply_tint_ramp(ps, stops):
    last_pos, last_hex = stops[-1]
    for i in range(MAX_TINT_STOPS):
        pos, hx = stops[i] if i < len(stops) else (max(last_pos, 1.0), last_hex)
        ps.s("TintPos{}".format(i), pos)
        ps.v("TintColor{}".format(i), hex_rgb(hx))


def paint_params(car, slot, mat, variant=None):
    """M_Apex_CarPaint values for M_Paint / M_PaintAccent, optionally for one paint variant."""
    ps = ParamSet()
    setup = car.cj.get("paint_setup") or {}
    accent_slot = slot == "M_PaintAccent"
    livery_slot = slot not in ("M_Paint", "M_PaintAccent")
    v = variant if variant is not None else car.default_variant()
    if livery_slot:
        # Third paint (M_PaintLivery): the variant's livery_hex, else the slot's car.json colour; the slot's finish.
        base_hex = (v or {}).get("livery_hex") or mat.get("color") or setup.get("base_hex")
        accent_hex = base_hex
        metallic = num(mat.get("metallic"), 0.5)
        roughness = num(mat.get("roughness"), 0.3)
        coat = num(mat.get("coat"), 1.0)
    elif accent_slot:
        base_hex = (v or {}).get("accent_hex") or mat.get("color")
        accent_hex = (v or {}).get("base_hex") or mat.get("color")
        metallic = num(mat.get("metallic"), 0.4)
        roughness = num(mat.get("roughness"), 0.3)
        coat = num(mat.get("coat"), 1.0)
    else:
        base_hex = (v or {}).get("base_hex") or mat.get("color") or setup.get("base_hex")
        accent_hex = (v or {}).get("accent_hex") or base_hex
        metallic = num((v or {}).get("metallic", mat.get("metallic", setup.get("metallic"))), 0.6)
        roughness = num((v or {}).get("roughness", mat.get("roughness", setup.get("roughness"))), 0.27)
        coat = num((v or {}).get("coat", mat.get("coat", setup.get("clearcoat"))), 1.0)
    ps.v("BaseColor", hex_rgb(base_hex, (0.3, 0.05, 0.9)))
    ps.v("AccentColor", hex_rgb(accent_hex, (0.0, 0.8, 1.0)))
    ps.s("Metallic", metallic)
    ps.s("Roughness", roughness)
    ps.s("ClearCoat", coat)
    ps.s("ClearCoatRoughness", num(mat.get("coat_roughness", setup.get("clearcoat_roughness")), 0.03))
    if "flake_intensity" in setup:
        ps.s("FlakeIntensity", num(setup["flake_intensity"], 0.35) * (0.6 if (accent_slot or livery_slot) else 1.0))
    if "flake_uv_scale" in setup:
        ps.s("FlakeScale", num(setup["flake_uv_scale"], 15.625))
    name = str((v or {}).get("name", ""))
    pearl = (v or {}).get("pearl")
    if pearl is None:
        pearl = 0.45 if "pearl" in name.lower() else 0.0
    ps.s("Pearl", num(pearl, 0.0))
    ps.t("FlakeNormal", car.flake_texture())
    cell = gap_cells().get(car.id)
    if cell is not None:
        # z=0 disables the atlas, 1 draws shut lines, 2 also carries the body graphic.
        # Calipers, steering-wheel marks, and pre-painted livery panels keep their own colours.
        ps.v("GapCell", (cell % 3 * 592.0, cell // 3 * 256.0, 2.0 if slot == "M_Paint" else 1.0))
    return ps


_GAP_CELLS = {}


def gap_dir():
    return os.path.join(os.path.dirname(content_dir().rstrip("/")), "SourceArt", "CarGaps")


def gap_cells():
    """Car id -> cell of T_CarGaps (SourceArt/CarGaps/bake_gaps.py)."""
    if not _GAP_CELLS:
        path = os.path.join(gap_dir(), "cells.json")
        if os.path.isfile(path):
            with open(path) as fh:
                _GAP_CELLS.update(json.load(fh))
    return _GAP_CELLS


def import_gap_texture():
    src = os.path.join(gap_dir(), "T_CarGaps.png")
    path = asset_path("T_CarGaps")
    disk = os.path.join(content_dir(), path[len("/Game/"):] + ".uasset")
    if os.path.isfile(src) and (not os.path.isfile(disk) or os.path.getmtime(disk) < os.path.getmtime(src)):
        task = unreal.AssetImportTask()
        for key, value in (("filename", src), ("destination_path", CAR_DIR), ("destination_name", "T_CarGaps"), ("automated", True),
                           ("replace_existing", True), ("save", True)):
            task.set_editor_property(key, value)
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        tex = load_texture(path)
        if tex is not None:
            set_prop(tex, "compression_settings", enum_value(unreal.TextureCompressionSettings, "TC_VECTOR_DISPLACEMENTMAP", "TC_VECTORDISPLACEMENTMAP"))   # RGBA8: distances, no blocks
            set_prop(tex, "srgb", False)
            set_prop(tex, "mip_gen_settings", enum_value(unreal.TextureMipGenSettings, "TMGS_NO_MIPMAPS"))
            set_prop(tex, "never_stream", True, required=False)
            EAL.save_asset(path, only_if_is_dirty=False)
    tex = load_texture(path)
    if tex is None:
        error("T_CarGaps is missing: run SourceArt/CarGaps/bake_gaps.py")
    return tex


def textured_params(ps, car, slot, mat, textures):
    for role, param, flag in (("BC", "BaseColorTexture", "UseBaseColorTexture"),
                              ("N", "NormalTexture", "UseNormalTexture"),
                              ("ORM", "ORMTexture", "UseORMTexture")):
        if textures.get(role):
            ps.t(param, textures[role])
            ps.s(flag, 1.0)
        else:
            ps.s(flag, 0.0)
    if "specular" in mat:
        ps.s("Specular", num(mat["specular"], 0.5))


def slot_params(car, slot, master):
    """Parameter values for one car's slot on the given master."""
    mat = car.materials.get(slot) or {}
    textures = car.slot_textures(slot)
    if master == "M_Apex_CarPaint":
        return paint_params(car, slot, mat)
    ps = ParamSet()
    color_param = COLOR_PARAM.get(master, "Color")
    if "color" in mat:
        ps.v(color_param, hex_rgb(mat["color"]))
    if "metallic" in mat and master not in ("M_Apex_ExhaustFlame", "M_Apex_HeatShimmer"):
        ps.s("Metallic", num(mat["metallic"], 0.0))
    if "roughness" in mat:
        ps.s("Roughness", num(mat["roughness"], 0.5))
    if master == "M_Apex_Chrome":
        # Machined lips: a mirror-smooth one is a white hoop in the sun and the brightest thing on the car.
        ps.s("Roughness", max(num(mat.get("roughness"), 0.07), 0.24))
        ps.v("Color", tuple(0.52 * c for c in hex_rgb(mat.get("color"), (0.79, 0.81, 0.86))))
    if master in ("M_Apex_Carbon", "M_Apex_Rim", "M_Apex_Caliper"):
        if "coat" in mat:
            ps.s("ClearCoat", num(mat["coat"], 1.0))
        if "coat_roughness" in mat:
            ps.s("ClearCoatRoughness", num(mat["coat_roughness"], 0.05))
    if master in ("M_Apex_CarTrim", "M_Apex_Tire", "M_Apex_Carbon"):
        textured_params(ps, car, slot, mat, textures)
    elif master == "M_Apex_CarGlass":
        if "alpha" in mat:
            ps.s("Opacity", num(mat["alpha"], 0.4))
        if "ior" in mat:
            ior = max(num(mat["ior"], 1.5), 1.0)
            f0 = ((ior - 1.0) / (ior + 1.0)) ** 2
            ps.s("Specular", min(f0 / 0.08, 1.0))  # UE Specular 0.5 == F0 0.04
    elif master == "M_Apex_CarLight":
        if "emission" in mat:
            ps.v("Color", hex_rgb(mat["emission"]))
        strength = num(mat.get("strength"), 10.0)
        ps.s("Intensity", strength)
        ps.s("BrakeIntensity", num(mat.get("brake_strength"), strength))
        for i, (y, z, half_w, half_h, deg) in enumerate(LAMP_BARS.get((car.id, slot), ())):
            ps.v("LampBar{}".format(i), (y, z, half_w))
            a = math.radians(deg)
            ps.v("LampShape{}".format(i), (half_h, math.cos(a), math.sin(a)))
    elif master == "M_Apex_Exhaust":
        stops = tint_ramp(car, slot)
        if stops:
            apply_tint_ramp(ps, stops)
            ps.s("HeatTintAmount", 1.0)
    return ps


# ----------------------------------------------------------------------------------------- graph helpers

class Graph(object):
    """Small wrapper around MaterialEditingLibrary that fails loudly on bad connections (as in apex_setup.py)."""

    def __init__(self, material):
        self.mat = material
        self.params = {}  # name -> "scalar" | "vector" | "texture"

    def expr(self, cls, x, y, **props):
        node = MEL.create_material_expression(self.mat, cls, x, y)
        if node is None:
            raise RuntimeError("could not create {}".format(cls.__name__))
        for key, value in props.items():
            node.set_editor_property(key, value)
        return node

    def _record(self, name, kind):
        if name in self.params:
            raise RuntimeError("duplicate parameter {}".format(name))
        self.params[name] = kind

    def scalar(self, name, value, x, y, group="Apex"):
        self._record(name, "scalar")
        return self.expr(unreal.MaterialExpressionScalarParameter, x, y,
                         parameter_name=name, default_value=float(value), group=group)

    def vector(self, name, rgb, x, y, group="Apex"):
        self._record(name, "vector")
        a = rgb[3] if len(rgb) > 3 else 1.0
        return self.expr(unreal.MaterialExpressionVectorParameter, x, y,
                         parameter_name=name, default_value=unreal.LinearColor(rgb[0], rgb[1], rgb[2], a),
                         group=group)

    def texture(self, name, tex, x, y, uv=None, group="Textures"):
        """TextureSampleParameter2D whose sampler type matches the default texture (else the material errors)."""
        self._record(name, "texture")
        node = self.expr(unreal.MaterialExpressionTextureSampleParameter2D, x, y, parameter_name=name, group=group)
        node.set_editor_property("texture", tex)
        node.set_editor_property("sampler_type", sampler_for(tex))
        if uv is not None:
            self.link_any(uv, "", node, ("UVs", "Coordinates"))  # UE-API-CHECK: TextureSample UV pin name
        return node

    def const(self, value, x, y):
        return self.expr(unreal.MaterialExpressionConstant, x, y, r=float(value))

    def texcoord(self, index, x, y):
        return self.expr(unreal.MaterialExpressionTextureCoordinate, x, y, coordinate_index=index)

    def instance_data(self, index, default, x, y):
        # Returns `default` on anything that is not an instanced mesh with custom data.
        return self.expr(unreal.MaterialExpressionPerInstanceCustomData, x, y,
                         data_index=index, const_default_value=float(default))

    def camera_vector(self, x, y):
        return self.expr(unreal.MaterialExpressionCameraVectorWS, x, y)

    def vertex_normal(self, x, y):
        return self.expr(unreal.MaterialExpressionVertexNormalWS, x, y)

    def time(self, x, y):
        return self.expr(unreal.MaterialExpressionTime, x, y)

    def link(self, src, src_out, dst, dst_in):
        if not MEL.connect_material_expressions(src, src_out, dst, dst_in):
            raise RuntimeError("connect {}[{}] -> {}[{}] failed".format(
                src.get_name(), src_out, dst.get_name(), dst_in))

    def link_any(self, src, src_out, dst, dst_inputs):
        """Single-input nodes name their pin differently between versions; try each name in turn."""
        for name in dst_inputs:
            if MEL.connect_material_expressions(src, src_out, dst, name):
                return
        raise RuntimeError("connect {}[{}] -> {}{} failed".format(
            src.get_name(), src_out, dst.get_name(), list(dst_inputs)))

    def out(self, src, prop, src_out=""):
        if not MEL.connect_material_property(src, src_out, prop):
            raise RuntimeError("connect {}[{}] -> material {} failed".format(src.get_name(), src_out, prop))

    def mul(self, a, b, x, y):
        node = self.expr(unreal.MaterialExpressionMultiply, x, y)
        self._bin_inputs(node, a, b)
        return node

    def sub(self, a, b, x, y):
        node = self.expr(unreal.MaterialExpressionSubtract, x, y)
        self._bin_inputs(node, a, b)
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

    def custom(self, desc, code, inputs, n_out, x, y):
        """HLSL Custom node. inputs: list of (pin_name, source_expr[, source_output_name]). n_out: 1..4 floats."""
        node = self.expr(unreal.MaterialExpressionCustom, x, y)
        node.set_editor_property("description", desc)
        node.set_editor_property("code", code)
        node.set_editor_property("output_type", out_type(n_out))
        pins = []
        for entry in inputs:
            ci = unreal.CustomInput()
            ci.set_editor_property("input_name", entry[0])
            pins.append(ci)
        node.set_editor_property("inputs", pins)
        for entry in inputs:
            pin, src = entry[0], entry[1]
            src_out = entry[2] if len(entry) > 2 else ""
            self.link(src, src_out, node, pin)
        return node

    def clear_coat_bottom_normal(self, src, x, y):
        """Under-coat normal (flakes / weave). Only used by the renderer when r.ClearCoatNormal=1."""
        try:
            node = self.expr(unreal.MaterialExpressionClearCoatNormalCustomOutput, x, y)
            self.link_any(src, "", node, ("Input", "", "ClearCoatBottomNormal"))  # UE-API-CHECK: pin name
            return True
        except Exception as exc:  # noqa: BLE001
            warn_once("ccnormal", "ClearCoatNormalCustomOutput unavailable ({}); flakes stay in base colour only"
                      .format(exc))
            return False


def out_type(n):
    return enum_value(unreal.CustomMaterialOutputType, "CMOT_FLOAT{}".format(n), "CMOT_FLOAT_{}".format(n))


def sampler_for(tex):
    """The sampler type UE derives from a texture's compression/sRGB (UMaterialExpressionTextureBase logic)."""
    st = unreal.MaterialSamplerType
    tcs = unreal.TextureCompressionSettings
    comp = get_prop(tex, "compression_settings")
    srgb = bool(get_prop(tex, "srgb", True))
    virtual = bool(get_prop(tex, "virtual_texture_streaming", False))
    pre = "SAMPLERTYPE_VIRTUAL_" if virtual else "SAMPLERTYPE_"

    def pick(*names):
        return enum_value(st, *[pre + n for n in names] + ["SAMPLERTYPE_" + n for n in names])

    if comp == enum_value(tcs, "TC_NORMALMAP"):
        return pick("NORMAL")
    if comp == enum_value(tcs, "TC_MASKS"):
        return pick("MASKS")
    if comp == enum_value(tcs, "TC_GRAYSCALE"):
        return pick("GRAYSCALE") if srgb else pick("LINEAR_GRAYSCALE")
    if comp == enum_value(tcs, "TC_ALPHA"):
        return pick("ALPHA")
    return pick("COLOR") if srgb else pick("LINEAR_COLOR")


# ----------------------------------------------------------------------------------------- asset helpers

def asset_path(name):
    return "{}/{}".format(CAR_DIR, name)


def load_texture(path):
    if not path:
        return None
    try:
        tex = unreal.load_asset(path)
    except Exception:  # noqa: BLE001
        tex = None
    return tex if isinstance(tex, unreal.Texture) else None


def get_or_create_material(name):
    path = asset_path(name)
    if EAL.does_asset_exist(path):
        mat = EAL.load_asset(path)
        if not isinstance(mat, unreal.Material):
            error("{} exists but is a {}, not a Material; delete it and re-run".format(path, type(mat).__name__))
            return None
        MEL.delete_all_material_expressions(mat)
        log("  rebuilding existing {}".format(path))
        return mat
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    mat = tools.create_asset(name, CAR_DIR, unreal.Material, unreal.MaterialFactoryNew())
    if mat is None:
        error("could not create {}".format(path))
        return None
    log("  created {}".format(path))
    return mat


def configure(mat, blend="opaque", shading="lit", two_sided=False, fx=False):
    """Reset every top-level option we care about so a rebuilt asset never keeps stale settings."""
    blends = {
        "opaque": ("BLEND_OPAQUE",),
        "translucent": ("BLEND_TRANSLUCENT",),
        "additive": ("BLEND_ADDITIVE",),
    }
    shadings = {
        "lit": ("MSM_DEFAULT_LIT",),
        "unlit": ("MSM_UNLIT",),
        "clearcoat": ("MSM_CLEAR_COAT",),
    }
    set_prop(mat, "material_domain", enum_value(unreal.MaterialDomain, "MD_SURFACE"))
    set_prop(mat, "blend_mode", enum_value(unreal.BlendMode, *blends[blend]))
    set_prop(mat, "shading_model", enum_value(unreal.MaterialShadingModel, *shadings[shading]))
    set_prop(mat, "two_sided", two_sided)
    # Imported cars may be static meshes (Nanite LOD0 on hero bodies), skeletal meshes (SK_<Car>) or, for
    # traffic and the FX particle pool, instanced static meshes.
    set_prop(mat, "used_with_skeletal_mesh", True, required=False)
    set_prop(mat, "used_with_instanced_static_meshes", True, required=False)
    set_prop(mat, "used_with_static_lighting", False, required=False)
    if blend == "opaque":
        set_prop(mat, "used_with_nanite", True, required=False)
    if fx:
        set_prop(mat, "used_with_niagara_sprites", True, required=False)
        set_prop(mat, "used_with_niagara_mesh_particles", True, required=False)
        set_prop(mat, "used_with_particle_sprites", True, required=False)
        set_prop(mat, "used_with_mesh_particles", True, required=False)


def finish(mat, graph_ok):
    path = asset_path(mat.get_name())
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


MASTER_PARAMS = {}  # master name -> {param name: kind}, filled as the graphs are built


def build_material(name, builder, refs):
    log("material {}".format(name))
    mat = get_or_create_material(name)
    if mat is None:
        return False
    ok = True
    g = Graph(mat)
    try:
        builder(mat, g, refs)
    except Exception as exc:  # noqa: BLE001
        ok = False
        error("{} graph: {}\n{}".format(name, exc, traceback.format_exc()))
    MASTER_PARAMS[name] = dict(g.params)
    return finish(mat, ok)



# Reflection of the lit city on car paint, glass and rims (night tracks only: NightEnv, set by the game, 0 in daylight
# and in the garage). Lumen's surface cache holds almost none of the neon, lamps and windows, so a moving car mirrored a
# black street. This looks the reflection vector up in a cheap procedural street: violet sky glow, a broken neon skyline
# whose hue drifts as the car moves through the city, and street lamps on a plane 7 m overhead that sweep over the
# panels. It is view- and position-dependent and goes through the coat's fresnel, so it reads as gloss, not as glow.
NIGHT_ENV_HLSL = r"""
struct FCity
{
    float H(float2 p) { p = frac(p * float2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return frac((p.x + p.y) * p.x * 7.13); }
    float3 Sharp(float3 R, float2 P)
    {
        float up = R.z;
        float az = atan2(R.y, R.x);
        float3 c = lerp(float3(0.20, 0.12, 0.32), float3(0.010, 0.014, 0.040), sqrt(saturate(up * 1.25))) * smoothstep(-0.12, 0.06, up);
        float hue = 0.5 + 0.5 * sin(az + dot(P, float2(0.00031, 0.00023)));
        float3 neon = lerp(float3(0.05, 0.75, 1.0), float3(1.0, 0.10, 0.62), smoothstep(0.35, 0.65, hue));
        float signs = smoothstep(0.35, 0.95, 0.5 + 0.5 * sin(az * 7.0 + dot(P, float2(0.0011, -0.0009)))) ;
        // Broad bands: on a panel made of flat triangles a thin line (or a grid of windows) breaks at every edge and prints the
        // mesh into the paint. A soft one bends over it.
        float strip = 0.62 * exp(-pow((up - 0.13) / 0.095, 2.0)) + 0.26 * exp(-pow((up - 0.36) / 0.085, 2.0));
        c += neon * strip * (0.18 + 1.4 * signs);
        c += float3(1.0, 0.72, 0.42) * (0.035 * smoothstep(0.62, 0.25, up) * smoothstep(0.02, 0.10, up));
        if (up > 0.16)
        {
            float2 hp = (P + R.xy * (700.0 / up)) / 1700.0;
            float2 cell = floor(hp);
            float2 f = (frac(hp) - 0.5) - (float2(H(cell + 3.1), H(cell + 7.7)) - 0.5) * 0.5;
            float lamp = 0.75 * pow(smoothstep(0.40, 0.0, length(f)), 2.0);
            c += lerp(float3(1.0, 0.80, 0.55), float3(0.65, 0.85, 1.0), H(cell)) * lamp * 1.9 * smoothstep(0.16, 0.35, up);
        }
        return c;
    }
    float3 Soft(float3 R, float2 P)
    {
        float hue = 0.5 + 0.5 * sin(atan2(R.y, R.x) + dot(P, float2(0.00031, 0.00023)));
        float3 neon = lerp(float3(0.10, 0.62, 1.0), float3(1.0, 0.22, 0.70), smoothstep(0.2, 0.8, hue));
        return neon * 0.16 * exp(-pow((R.z - 0.12) / 0.38, 2.0)) + float3(0.10, 0.10, 0.15) * smoothstep(-0.1, 0.9, R.z);
    }
} City;
float3 nV = normalize(CamV);
float3 nN = normalize(VN);
float3 nR = reflect(-nV, nN);
float nvN = saturate(dot(nN, nV));
float2 cP = float2(fmod(WP.x, 1.0e6), fmod(WP.y, 1.0e6));
"""


def night_env(g, name, code, inputs, cam, vn, x, y, default=0.0, amount=None):
    """Custom node with the city lookup in scope (City, nV, nN, nR, nvN, cP). Multiplies by the NightEnv parameter."""
    amount = amount or g.scalar("NightEnv", default, x - 350, y, "Night")
    g.night_amount = amount   # a second user in the same graph: one parameter node per name
    wp = g.expr(unreal.MaterialExpressionWorldPosition, x - 350, y + 100)
    return g.custom(name, "if (NightEnv <= 0.001) { return float3(0.0, 0.0, 0.0); }\n" + NIGHT_ENV_HLSL + code,
                    [("NightEnv", amount), ("WP", wp), ("CamV", cam), ("VN", vn)] + inputs, 3, x, y)


# ----------------------------------------------------------------------------------------- M_Apex_CarPaint

FLAKE_GLINT_HLSL = r"""
// Each flake is a tiny tilted mirror. It flashes when its normal lines up with the half vector of a key light
// (overhead street lighting by default) or with the camera, and the panel's own highlight lobe boosts it, so
// the glitter crowds into the highlights and thins out elsewhere. Returns (sparkle, highlight).
float3 V = normalize(CamV);
float3 N = normalize(VN);
float3 F = normalize(FlakeWS);
float3 L = normalize(KeyDir + float3(0.0, 0.0, 1e-4));
float3 H = normalize(V + L);
float sharp = max(Sharpness, 1.0);
float breadth = max(Breadth, 1.0);
float gk = pow(saturate(dot(F, H)), sharp);
float gc = pow(saturate(dot(F, V)), sharp);
float hk = pow(saturate(dot(N, H)), breadth);
float hc = pow(saturate(dot(N, V)), breadth);
float tilt = saturate((1.0 - dot(F, N)) * TiltGain);
float s = (gk * (0.3 + 1.7 * hk) + CamWeight * gc * (0.3 + 1.7 * hc)) * (0.25 + 0.75 * tilt);
return float2(saturate(s), saturate(max(hk, hc * CamWeight)));
"""

# The panels are modelled nearly flat, so from the chase camera the whole tail was one even colour, like sheet plastic. Real
# bodywork is crowned: this bends the shading normal gently outwards from the middle of the car, and every reflection, light
# and shadow on the panel follows.
CROWN_HLSL = r"""
float3 N = normalize(VN);
float3 D = Off - N * dot(Off, N);        // from the middle of the body, along the panel, cm
return normalize(N + D * (Crown / (45.0 + length(D))));
"""
# How much sky a panel sees: low on the body the road and the car's own overhangs take it away. Smooth and still, unlike the
# screen-space occlusion, which draws blocks on glossy paint.
PANEL_AO_HLSL = r"""
float low = lerp(LowAO, 1.0, smoothstep(18.0, 80.0, P.z));      // P: cm in the body mesh, the road is at 0
return lerp(low, 1.0, smoothstep(0.35, 0.85, BN.z)) * lerp(0.35, 1.0, smoothstep(-0.9, -0.1, BN.z));
"""
CROWN_TANGENT_HLSL = r"""
float3 t = mul(Parameters.TangentToWorld, BN);
// The flakes are millimetres: from the chase camera their tile showed as a grid of dots on the deck.
float2 px = fwidth(FlakeUV);
float seen = 1.0 - smoothstep(0.012, 0.05, max(px.x, px.y));
return normalize(float3(t.xy / max(t.z, 0.2) + FlakeN.xy * (saturate(Amount) * seen), 1.0));
"""

# Where a panel looks. The chase camera stands above the car, so by the true mirror angle every upright panel sees nothing but the
# road behind it: one flat colour from bumper to deck. A photograph is taken at the height of the panel, and there the horizon runs
# across the middle of it, dark road below and bright sky above, which is what draws the shape. For upright panels the eye is taken
# down to that height; a deck keeps the true angle.
BAND_HLSL = r"""
float upright = 1.0 - smoothstep(0.30, 0.85, N.z);
float3 Ve = normalize(float3(V.xy, V.z * lerp(1.0, 0.22, upright)));
float3 R = reflect(-Ve, N);
// A panel modelled flat mirrors one point of the horizon all over. The camera is close: the view turns by several degrees between
// the bumper and the deck edge, and with the eye brought down that turn is what puts the horizon across the panel.
R = normalize(R + float3(0.0, 0.0, 0.36 * upright * clamp((LP.z - 57.0) / 34.0, -1.0, 1.0)));
"""

DARK_PAINT_HLSL = r"""
if (DayEnv + NightEnv <= 0.001) { return float3(0.0, 0.0, 0.0); }
float3 V = normalize(CamV);
float3 N = normalize(BN);
""" + BAND_HLSL + r"""
float lum = dot(PaintCol, float3(0.3, 0.5, 0.2));
float lift = 1.0 - smoothstep(0.015, 0.10, lum);
float f = pow(1.0 - saturate(dot(N, V)), 4.0);
float3 c;
float shade;
if (DayEnv > 0.0)
{
    // Desert at sundown: dark road, sunlit rock with a broken skyline that slides by, pale horizon, blue overhead.
    float az = atan2(R.y, R.x);
    float2 q = frac(WP.xy / 62831.853) * 6.2831853;
    float ridge = 0.075 + 0.040 * sin(az * 3.0 + q.x * 6.0) + 0.022 * sin(az * 8.0 - q.y * 9.0);
    float3 ground = SkyHorizon * float3(0.17, 0.15, 0.15) * lerp(0.45, 1.0, smoothstep(-0.75, -0.05, R.z));
    float3 rock = SkyHorizon * float3(0.66, 0.36, 0.22);
    float3 sky = lerp(SkyHorizon * 1.35, SkyZenith, sqrt(saturate((R.z - ridge) * 1.25)));
    c = lerp(lerp(ground, rock, smoothstep(-0.045, 0.02, R.z)), sky, smoothstep(ridge - 0.03, ridge + 0.03, R.z));
    // The paint's own layer sees the same three bands, blurred: that is the dark-to-light range of a coloured panel.
    shade = lerp(0.08, 0.80, smoothstep(-0.36, 0.05, R.z)) + 0.90 * exp(-pow((R.z - 0.13) / 0.13, 2.0));
    return (c * ((CoatBase + 0.95 * f) * ClearCoat * Gain * max(lift * 0.7, CoatDay)) + PaintCol * (DayFill * shade)) * (DayEnv * AO * (1.0 - 0.8 * saturate(DirtMask)));
}
// Night: neon used to be the only light on the car, and a saturated paint under coloured light has no colour of its own (blue went
// mint, lime went orange). Neutral street light from above and a pale rim keep it one colour; the neon stays an accent.
float up = 0.5 + 0.5 * N.z;
float3 street = lerp(float3(0.42, 0.45, 0.60), float3(0.70, 0.52, 0.46), 0.5 + 0.5 * N.y) * (0.25 + 0.75 * smoothstep(-0.12, 0.45, R.z));
c = street * ((0.05 + 0.8 * f) * lift * Gain * ClearCoat);
shade = lerp(0.12, 0.72, smoothstep(-0.36, 0.05, R.z)) + 0.85 * exp(-pow((R.z - 0.13) / 0.12, 2.0));
c += PaintCol * (NightFill * shade) + float3(0.90, 0.90, 0.92) * (NightRim * pow(1.0 - saturate(dot(N, V)), 3.5) * (0.3 + 0.7 * up));
return c * (NightEnv * AO * (1.0 - 0.8 * saturate(DirtMask)));
"""

# Shut lines. The modelled grooves are 5 mm wide: at play distance a fifth of a pixel, so they came out as dashes that crawl. The
# paint draws the same lines itself from T_CarGaps (SourceArt/CarGaps: distance to the nearest groove, and its direction), never
# thinner than a pixel and paler instead. Returns 1 on open paint, darker on a line.
GAP_HLSL = r"""
if (Cell.z < 0.5) { return float3(1.0, 0.0, 0.0); }
float3 dx3 = ddx(P), dy3 = ddy(P);
float3 n = abs(LN);
float2 org, size, q;
bool top = LN.z > 0.0 && n.z >= 0.8 * max(n.x, n.y);
bool side = !top && n.y >= n.x;
float ay = abs(P.y);
if (top) { org = float2(0.0, 0.0); size = float2(480.0, 110.0); q = float2(P.x + 240.0, ay); }
else if (side) { org = float2(0.0, 110.0); size = float2(480.0, 144.0); q = float2(P.x + 240.0, P.z); }
else { org = float2(480.0, P.x < 0.0 ? 0.0 : 110.0); size = float2(110.0, 110.0); q = float2(ay, P.z - 35.0); }
if (any(q < 0.0) || any(q > size)) { return float3(1.0, 0.0, 0.0); }
float4 G = Tex.SampleLevel(TexSampler, (Cell.xy + org + clamp(q, 0.5, size - 0.5)) / float2(2048.0, 1024.0), 0.0);
// One bilinear lookup, including the signed coachline mask. Fade the fine artwork when
// a pixel spans several centimetres to keep distant and grazing panels from flickering.
float footprint2 = max(dot(dx3, dx3), dot(dy3, dy3));
float ink = Cell.z > 1.5 ? (G.a * 255.0 - 128.0) / 127.0 * (1.0 - smoothstep(4.0, 36.0, footprint2)) : 0.0;
float d = G.r * 6.0;
if (d > 5.5) { return float3(1.0, 0.0, ink); }
// How far one pixel reaches across the line, cm.
if (P.y < 0.0) { dx3.y = -dx3.y; dy3.y = -dy3.y; }            // one half is drawn, the other is its mirror image: so are the directions
float2 dx = top ? dx3.xy : (side ? dx3.xz : dx3.yz), dy = top ? dy3.xy : (side ? dy3.xz : dy3.yz);
float2 t = G.gb * 2.0 - 1.0;
float ax = 0.5 * (dot(dx, dx) + (dx.x * dx.x - dx.y * dx.y) * t.x + 2.0 * dx.x * dx.y * t.y);
float ay2 = 0.5 * (dot(dy, dy) + (dy.x * dy.x - dy.y * dy.y) * t.x + 2.0 * dy.x * dy.y * t.y);
float px = sqrt(max(ax, 0.0) + max(ay2, 0.0));
float h = max(0.55, 0.95 * px);
float a = saturate(1.15 * exp(-1.6 * d * d / (h * h))) * lerp(0.92, 0.30, saturate((px - 0.4) / 4.0));
// The modelled groove's own edges lie within half a centimetre of the line and turn towards every lamp: dashes of white in the
// dark line. They are painted as dark as the line and get no gloss.
return float3(1.0 - a, 1.0 - smoothstep(0.38, 0.70, d), ink);
"""

COACHWORK_HLSL = r"""
// On paints with nearly black accents, e.g. Hazard Orange, lift the backing to satin steel.
float darkAccent = saturate((0.08 - max(Accent.r, max(Accent.g, Accent.b))) * 16.0);
float3 backing = lerp(float3(0.008, 0.012, 0.020), float3(0.19, 0.21, 0.24), darkAccent);
float3 ground = lerp(Base, backing, saturate(-G.z));
return lerp(ground, Accent, saturate(G.z));
"""

DIRT_MASK_HLSL = r"""
// Road grime: heavier low on the body (DZ = cm above the car pivot, which sits on the tyre contact plane),
// broken up by a cheap layered-sine pattern in UV0 (1 UV = 1 m on paint) so it sticks to the car as it moves.
float d = saturate(Dirt);
float low = 1.0 - smoothstep(DirtHeight * 0.15, max(DirtHeight, 1.0), DZ.z);
float2 p = UV * DirtScale;
float n1 = sin(p.x * 1.7 + sin(p.y * 2.3) * 1.9) * sin(p.y * 1.3 + sin(p.x * 0.7) * 2.1);
float n2 = sin(p.x * 5.3 + p.y * 3.1) * sin(p.y * 4.7 - p.x * 2.3);
float n = saturate((n1 * 0.7 + n2 * 0.3) * 0.5 + 0.5);
float m = d * (0.35 + 0.65 * low) * smoothstep(0.55 - 0.5 * d, 1.0 - 0.45 * d, n + low * 0.35);
return saturate(m * 1.4);
"""

PAINT_COLOR_HLSL = r"""
float3 V = normalize(CamV);
float3 N = normalize(VN);
float nv = saturate(abs(dot(N, V)));
float rim = pow(1.0 - nv, max(RimPower, 0.5));
float pearl = saturate(Pearl);
// Candy depth: face-on reads saturated, glancing angles darken a touch under the coat.
float3 col = Base * lerp(1.0, CandyDepth, rim);
// Fresnel rim tint; Pearl > 0 swings the rim toward AccentColor (pearlescent / colour-flip paint).
float3 rimCol = lerp(Base * 1.15, Accent, pearl);
col = lerp(col, rimCol, saturate(rim * RimTint));
// Pearl also adds a soft mid-angle sheen of the accent colour.
col = lerp(col, Accent, pearl * 0.35 * sin(nv * 3.14159));
// Metallic flake glitter.
col += FlakeColor * (Glint.x * FlakeIntensity * SparkleGain);
col = saturate(col);
// The paint answers coloured light less and has its own neutral fill instead (DARK_PAINT_HLSL).
col *= lerp(lerp(1.0, DayAlbedo, saturate(DayEnv)), NightAlbedo, saturate(NightEnv));
// An upright panel faces the road below its middle and the sky above it. The sky light here is one value for both halves.
float upright = 1.0 - smoothstep(0.30, 0.85, N.z);
col *= lerp(1.0, lerp(0.42, 1.22, smoothstep(26.0, 78.0, LP.z)), upright * saturate(DayEnv + NightEnv));
return lerp(col, DirtColor, saturate(DirtMask));
"""


def flake_to_world(g, flake_ts, x, y):
    """Tangent-space flake normal -> world space (Transform node; HLSL fallback if its pin name differs)."""
    try:
        node = g.expr(unreal.MaterialExpressionTransform, x, y)  # defaults: TRANSFORMSOURCE_Tangent -> TRANSFORM_World
        g.link_any(flake_ts, "", node, ("Input", ""))  # UE-API-CHECK: Transform input pin name
        return node
    except Exception as exc:  # noqa: BLE001
        warn_once("transform", "Transform node failed ({}); using Parameters.TangentToWorld".format(exc))
        return g.custom("FlakeToWorld", "return normalize(mul(N, (MaterialFloat3x3)Parameters.TangentToWorld));",
                        [("N", flake_ts)], 3, x, y + 60)


def build_car_paint(mat, g, refs):
    configure(mat, shading="clearcoat")
    x0 = -1900
    base = g.vector("BaseColor", (0.14, 0.012, 0.88), x0, -900, "Paint")
    accent = g.vector("AccentColor", (0.01, 0.8, 1.0), x0, -750, "Paint")
    metallic = g.scalar("Metallic", 0.8, x0, -600, "Paint")
    roughness = g.scalar("Roughness", 0.27, x0, -500, "Paint")
    coat = g.scalar("ClearCoat", 1.0, x0, -400, "Paint")
    coat_rough = g.scalar("ClearCoatRoughness", 0.03, x0, -300, "Paint")
    glow = g.scalar("EmissiveStrength", 0.0, x0, -200, "Paint")

    rim_power = g.scalar("RimPower", 4.0, x0, -50, "Rim")
    rim_tint = g.scalar("RimTint", 0.35, x0, 50, "Rim")
    pearl = g.scalar("Pearl", 0.0, x0, 150, "Rim")
    candy = g.scalar("CandyDepth", 0.72, x0, 250, "Rim")

    flake_scale = g.scalar("FlakeScale", 15.625, x0, 400, "Flakes")
    flake_int = g.scalar("FlakeIntensity", 0.35, x0, 500, "Flakes")
    flake_color = g.vector("FlakeColor", (0.92, 0.92, 0.96), x0, 600, "Flakes")
    sharp = g.scalar("SparkleSharpness", 220.0, x0, 750, "Flakes")
    breadth = g.scalar("HighlightBreadth", 8.0, x0, 850, "Flakes")
    cam_weight = g.scalar("SparkleCameraWeight", 0.6, x0, 950, "Flakes")
    tilt_gain = g.scalar("FlakeTiltGain", 40.0, x0, 1050, "Flakes")
    key_dir = g.vector("SparkleLightDir", (0.25, 0.15, 1.0), x0, 1150, "Flakes")
    gain = g.scalar("SparkleGain", 0.6, x0, 1300, "Flakes")
    glint_emis = g.scalar("GlintEmissive", 0.0, x0, 1400, "Flakes")
    flake_normal_strength = g.scalar("FlakeNormalStrength", 2.0, x0, 1500, "Flakes")
    coat_bleed = g.scalar("CoatFlakeBleed", 0.08, x0, 1600, "Flakes")

    dirt = g.scalar("Dirt", 0.0, x0, 1750, "Dirt")
    dirt_color = g.vector("DirtColor", (0.09, 0.075, 0.06), x0, 1850, "Dirt")
    dirt_height = g.scalar("DirtHeight", 55.0, x0, 2000, "Dirt")
    dirt_scale = g.scalar("DirtScale", 3.0, x0, 2100, "Dirt")
    dirt_rough = g.scalar("DirtRoughness", 0.85, x0, 2200, "Dirt")

    uv = g.texcoord(0, -1600, 400)
    flake_uv = g.mul(uv, flake_scale, -1450, 400)
    flake_ts = g.texture("FlakeNormal", refs["flake"], -1250, 400, flake_uv, "Flakes")
    flake_ws = flake_to_world(g, flake_ts, -1000, 500)
    cam = g.camera_vector(-1000, 650)
    vn = g.vertex_normal(-1000, 750)

    glint = g.custom("FlakeGlint (sparkle, highlight)", FLAKE_GLINT_HLSL,
                     [("CamV", cam), ("VN", vn), ("FlakeWS", flake_ws), ("KeyDir", key_dir),
                      ("Sharpness", sharp), ("Breadth", breadth), ("CamWeight", cam_weight),
                      ("TiltGain", tilt_gain)], 2, -700, 700)

    wp = g.expr(unreal.MaterialExpressionWorldPosition, -1300, 1800)
    op = g.expr(unreal.MaterialExpressionObjectPositionWS, -1300, 1900)
    dz = g.sub(wp, op, -1100, 1850)  # LWC-safe subtraction before the float HLSL
    dirt_mask = g.custom("DirtMask", DIRT_MASK_HLSL,
                         [("UV", uv), ("DZ", dz), ("Dirt", dirt), ("DirtHeight", dirt_height),
                          ("DirtScale", dirt_scale)], 1, -700, 1850)

    night_amount = g.scalar("NightEnv", 0.0, -1050, 2300, "Night")
    g.night_amount = night_amount
    day_amount = g.scalar("DayEnv", 0.0, -1050, 2500, "Night")
    local = g.expr(unreal.MaterialExpressionLocalPosition, -1500, 2050)
    middle = g.custom("FromMiddle", "return P - float3(0.0, 0.0, 55.0);", [("P", local)], 3, -1300, 2050)
    offset = g.expr(unreal.MaterialExpressionTransform, -1100, 2050,
                    transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL,
                    transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD)
    g.link_any(middle, "", offset, ("Input", ""))
    crown = g.custom("PanelCrown", CROWN_HLSL,
                     [("VN", vn), ("Off", offset), ("Crown", g.scalar("PanelCrown", 0.32, -1300, 3100, "Shape"))], 3, -900, 2000)
    panel_ao = g.custom("PanelAO", PANEL_AO_HLSL,
                        [("BN", crown), ("P", local), ("LowAO", g.scalar("LowPanelAO", 0.35, -1300, 3200, "Shape"))], 1, -900, 2150)
    local_n = g.expr(unreal.MaterialExpressionTransform, -1100, 2250,
                     transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD,
                     transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_LOCAL)
    g.link_any(vn, "", local_n, ("Input", ""))
    gap_tex = g.expr(unreal.MaterialExpressionTextureObject, -1300, 3500, texture=refs["gaps"], sampler_type=sampler_for(refs["gaps"]))
    gap = g.custom("ShutLines", GAP_HLSL, [("Tex", gap_tex), ("P", local), ("LN", local_n), ("Cell", g.vector("GapCell", (0.0, 0.0, 0.0), -1300, 3600, "Shape"))],
                   3, -900, 2250)
    # Apply below the coat, so the original flake, grime, day/night response and gaps
    # are continuous across the paint break. AccentColor follows the selected variant.
    base = g.custom("Coachwork", COACHWORK_HLSL,
                     [("Base", base), ("Accent", accent), ("G", gap)], 3, -750, -750)
    matte = g.custom("ShutLineMatte", "return G.y;", [("G", gap)], 1, -800, 2350)
    gap = g.custom("ShutLineDark", "return G.x * (1.0 - 0.80 * G.y);", [("G", gap)], 1, -800, 2250)
    panel_ao = g.mul(panel_ao, gap, -700, 2150)
    g.out(panel_ao, MP.MP_AMBIENT_OCCLUSION)

    color = g.custom("PaintColor", PAINT_COLOR_HLSL,
                     [("Base", base), ("Accent", accent), ("FlakeColor", flake_color), ("CamV", cam), ("VN", vn), ("LP", local),
                      ("Glint", glint), ("DirtMask", dirt_mask), ("DirtColor", dirt_color),
                      ("RimPower", rim_power), ("RimTint", rim_tint), ("Pearl", pearl), ("CandyDepth", candy),
                      ("FlakeIntensity", flake_int), ("SparkleGain", gain), ("NightEnv", night_amount),
                      ("DayEnv", day_amount), ("DayAlbedo", g.scalar("DayAlbedo", 0.62, -1300, 3050, "Night")),
                      ("NightAlbedo", g.scalar("NightAlbedo", 0.34, -1300, 3000, "Night"))], 3, -300, -600)
    g.out(g.mul(color, gap, -150, -600), MP.MP_BASE_COLOR)

    metal_out = g.custom("PaintMetallic",
                         "float m = saturate(Metallic + Glint.x * FlakeIntensity * 0.35);\n"
                         "return lerp(m, 0.0, saturate(DirtMask)) ;",
                         [("Metallic", metallic), ("Glint", glint), ("FlakeIntensity", flake_int),
                          ("DirtMask", dirt_mask)], 1, -300, -250)
    rough_out = g.custom("PaintRoughness", "return lerp(Roughness, DirtRoughness, saturate(DirtMask));",
                         [("Roughness", roughness), ("DirtRoughness", dirt_rough), ("DirtMask", dirt_mask)],
                         1, -300, -100)
    coat_out = g.custom("PaintClearCoat", "return ClearCoat * (1.0 - 0.85 * saturate(DirtMask)) * Gap * (1.0 - Matte);",
                        [("Matte", matte), ("ClearCoat", coat), ("DirtMask", dirt_mask), ("Gap", gap)], 1, -300, 50)
    coat_rough_out = g.custom("PaintClearCoatRoughness", "return lerp(CoatRoughness, 0.55, saturate(DirtMask));",
                              [("CoatRoughness", coat_rough), ("DirtMask", dirt_mask)], 1, -300, 200)
    g.out(metal_out, MP.MP_METALLIC)
    g.out(rough_out, MP.MP_ROUGHNESS)
    # Clear Coat shading model reads ClearCoat from CustomData0 and ClearCoatRoughness from CustomData1.
    g.out(coat_out, enum_value(MP, "MP_CUSTOM_DATA0"))  # UE-API-CHECK: MP_CUSTOM_DATA0/1 enum names
    g.out(coat_rough_out, enum_value(MP, "MP_CUSTOM_DATA1"))

    # Normal pin = the clear coat (glass-flat, a hint of flake when r.ClearCoatNormal is off);
    # ClearCoatBottomNormal = the flake layer under the coat.
    coat_n = g.custom("ClearCoatNormal", CROWN_TANGENT_HLSL,
                      [("BN", crown), ("FlakeN", flake_ts), ("FlakeUV", flake_uv), ("Amount", coat_bleed)], 3, -300, 350)
    g.out(coat_n, MP.MP_NORMAL)
    bottom_n = g.custom("FlakeBottomNormal",
                        CROWN_TANGENT_HLSL,
                        [("BN", crown), ("FlakeN", flake_ts), ("FlakeUV", flake_uv), ("Amount", g.mul(flake_int, flake_normal_strength, -500, 550))],
                        3, -300, 500)
    g.clear_coat_bottom_normal(bottom_n, 0, 500)

    city = night_env(g, "PaintCityReflection", r"""
{ float3 V = nV, N = nN; """ + BAND_HLSL + r""" nR = R; }
float coatF = 0.085 + 0.915 * pow(1.0 - nvN, 4.0);   // a touch over a real coat: the panels have to read at speed
float3 coatR = City.Sharp(nR, cP) * (coatF * ClearCoat * CoatGain);
// A panel that leans to the road mirrors the wet street behind the car: the same lights again, dimmer and drawn out downwards.
if (nR.z < 0.06)
{
    coatR += City.Soft(float3(nR.xy, abs(nR.z) * 0.6), cP) * ((coatF + 0.10) * 1.5 * ClearCoat * CoatGain * smoothstep(0.06, -0.12, nR.z));
}
// Base layer: the metallic flakes pick the same city up as a broad, paint-coloured sheen.
// Falls off away from the lit side, so panels shade instead of glowing evenly.
float3 pc = lerp(PaintCol, float3(1.0, 1.0, 1.0) * dot(PaintCol, float3(0.3, 0.5, 0.2)), 0.12);
float3 baseR = City.Soft(nR, cP) * lerp(float3(0.04, 0.04, 0.04), pc, 0.35 + 0.65 * Metallic) * (SheenGain * lerp(0.35, 1.0, pow(1.0 - nvN, 1.5)));
return (coatR + baseR) * (NightEnv * AO * (1.0 - 0.8 * saturate(DirtMask)));
""", [("LP", local), ("ClearCoat", coat), ("Metallic", metallic), ("PaintCol", color), ("DirtMask", dirt_mask), ("AO", panel_ao),
      ("CoatGain", g.scalar("NightCoatGain", 1.5, -1300, 2300, "Night")),
      ("SheenGain", g.scalar("NightSheenGain", 1.0, -1300, 2400, "Night"))], cam, crown, -700, 2300, amount=night_amount)
    # What the fast lighting path cannot give the paint: the sky or street it mirrors from behind the camera. Strongest on near
    # black (which has nothing but reflections; gone by a luminance of 0.1), a clear-coat share on every colour, and the car's own
    # neutral light at night.
    dark = g.custom("PaintOwnLight", DARK_PAINT_HLSL,
                    [("LP", local), ("PaintCol", color), ("ClearCoat", coat), ("DirtMask", dirt_mask), ("CamV", cam), ("BN", crown),
                     ("AO", panel_ao), ("WP", wp), ("CoatBase", g.scalar("CoatBase", 0.19, -1300, 3450, "Night")),
                     ("DayEnv", day_amount), ("DayFill", g.scalar("DayFill", 0.62, -1300, 3350, "Night")),
                     ("NightEnv", night_amount),
                     ("SkyHorizon", g.vector("DarkSkyHorizon", (1.0, 0.70, 0.52), -1300, 2600, "Night")),
                     ("SkyZenith", g.vector("DarkSkyZenith", (0.34, 0.42, 0.72), -1300, 2750, "Night")),
                     ("CoatDay", g.scalar("CoatDay", 0.75, -1300, 2950, "Night")),
                     ("NightFill", g.scalar("NightFill", 0.66, -1300, 3300, "Night")),
                     ("NightRim", g.scalar("NightRim", 0.10, -1300, 3400, "Night")),
                     ("Gain", g.scalar("DarkPaintGain", 1.0, -1300, 2900, "Night"))], 3, -700, 2600)
    emis = g.custom("PaintEmissive", "return Base * Glow + FlakeColor * (Glint.x * GlintEmissive) + City + Dark;",
                    [("Base", base), ("Glow", glow), ("FlakeColor", flake_color), ("Glint", glint),
                     ("GlintEmissive", glint_emis), ("City", city), ("Dark", dark)], 3, -300, 650)
    g.out(emis, MP.MP_EMISSIVE_COLOR)


# ----------------------------------------------------------------------------------------- glass / mirror / metals

def build_car_glass(mat, g, refs):
    configure(mat, blend="translucent", shading="lit")
    # Surface ForwardShading gives the glass real per-pixel specular (sun, neon, Lumen front-layer reflections).
    set_prop(mat, "translucency_lighting_mode",
             enum_value(unreal.TranslucencyLightingMode, "TLM_SURFACE_PER_PIXEL_LIGHTING", "TLM_SURFACE"),
             required=False)
    set_prop(mat, "screen_space_reflections", True, required=False)  # bScreenSpaceReflections
    set_prop(mat, "output_translucent_velocity", True, required=False)  # no TSR smearing on a moving car
    color = g.vector("Color", (0.0018, 0.0024, 0.0044), -900, -300)
    opacity = g.scalar("Opacity", 0.42, -900, -150)
    edge_opacity = g.scalar("EdgeOpacity", 0.94, -900, -50)
    fres_pow = g.scalar("FresnelPower", 4.0, -900, 50)
    roughness = g.scalar("Roughness", 0.03, -900, 150)
    metallic = g.scalar("Metallic", 0.0, -900, 250)
    specular = g.scalar("Specular", 0.5, -900, 350)
    reflect = g.scalar("ReflectionBoost", 1.6, -900, 450)
    cam = g.camera_vector(-900, 600)
    vn = g.vertex_normal(-900, 700)
    # Glancing angles go nearly opaque and mirror-like, like a real windscreen; face-on you see the cabin.
    op = g.custom("GlassOpacity",
                  "float nv = saturate(abs(dot(normalize(VN), normalize(CamV))));\n"
                  "float f = pow(1.0 - nv, max(FresnelPower, 0.5));\n"
                  "return lerp(Opacity, EdgeOpacity, f);",
                  [("VN", vn), ("CamV", cam), ("Opacity", opacity), ("EdgeOpacity", edge_opacity),
                   ("FresnelPower", fres_pow)], 1, -500, -100)
    spec = g.custom("GlassSpecular", "return saturate(Specular * ReflectionBoost);",
                    [("Specular", specular), ("ReflectionBoost", reflect)], 1, -500, 300)
    g.out(color, MP.MP_BASE_COLOR)
    g.out(op, MP.MP_OPACITY)
    g.out(roughness, MP.MP_ROUGHNESS)
    g.out(metallic, MP.MP_METALLIC)
    g.out(spec, MP.MP_SPECULAR)
    glass_env = night_env(g, "GlassCityReflection", r"""
float f = 0.05 + 0.95 * pow(1.0 - abs(dot(nN, nV)), 5.0);
return City.Sharp(nR, cP) * (f * GlassGain * NightEnv);
""", [("GlassGain", g.scalar("NightGlassGain", 1.3, -900, 1000, "Night"))], cam, vn, -500, 900)
    g.out(glass_env, MP.MP_EMISSIVE_COLOR)


MIRROR_UV_HLSL = r"""
float2 uv = UV * CaptureUVScale.xy + CaptureUVOffset.xy;
uv.x = lerp(uv.x, 1.0 - uv.x, saturate(FlipU));
return uv;
"""


def build_mirror(mat, g, refs):
    configure(mat, shading="lit")
    color = g.vector("Color", (0.72, 0.76, 0.82), -1000, -400)
    metallic = g.scalar("Metallic", 1.0, -1000, -250)
    roughness = g.scalar("Roughness", 0.02, -1000, -150)
    # Optional rear-view: the game can feed a USceneCaptureComponent2D render target into CaptureTexture and
    # raise CaptureAmount; otherwise the mirror is pure chrome reflecting Lumen / SSR.
    amount = g.scalar("CaptureAmount", 0.0, -1000, 0, "Capture")
    brightness = g.scalar("CaptureBrightness", 1.0, -1000, 100, "Capture")
    # Vector parameters feed HLSL as RGB, so scale and offset are separate (x, y in R, G).
    cap_scale = g.vector("CaptureUVScale", (1.0, 1.0, 0.0), -1000, 200, "Capture")
    cap_offset = g.vector("CaptureUVOffset", (0.0, 0.0, 0.0), -1000, 275, "Capture")
    flip = g.scalar("CaptureFlipU", 1.0, -1000, 350, "Capture")
    uv = g.texcoord(0, -1000, 450)
    uv2 = g.custom("CaptureUVs", MIRROR_UV_HLSL,
                   [("UV", uv), ("CaptureUVScale", cap_scale), ("CaptureUVOffset", cap_offset), ("FlipU", flip)],
                   2, -750, 350)
    cap = g.texture("CaptureTexture", refs["black"], -500, 350, uv2, "Capture")
    base = g.custom("MirrorBase", "return Color * (1.0 - 0.95 * saturate(Amount));",
                    [("Color", color), ("Amount", amount)], 3, -300, -400)
    metal = g.custom("MirrorMetal", "return Metallic * (1.0 - saturate(Amount));",
                     [("Metallic", metallic), ("Amount", amount)], 1, -300, -250)
    emis = g.custom("MirrorCapture", "return Cap * (saturate(Amount) * Brightness);",
                    [("Cap", cap), ("Amount", amount), ("Brightness", brightness)], 3, -200, 300)
    g.out(base, MP.MP_BASE_COLOR)
    g.out(metal, MP.MP_METALLIC)
    g.out(roughness, MP.MP_ROUGHNESS)
    g.out(emis, MP.MP_EMISSIVE_COLOR)


def build_chrome(mat, g, refs):
    configure(mat, shading="lit")
    # Turned metal: hairlines and hand marks break the mirror up, or a lip reads as white plastic.
    d = DETAIL.on_part(g, "T_Surf_Metal", 14.0, 0.004)
    g.out(g.vector("Color", (0.79, 0.81, 0.86), -500, -200), MP.MP_BASE_COLOR)
    g.out(g.scalar("Metallic", 1.0, -500, -50), MP.MP_METALLIC)
    g.out(g.custom("RubbedRoughness", "return clamp(R + (D.z - 0.5) * 0.22 + D.w * 0.15, 0.04, 1.0);",
                   [("R", g.scalar("Roughness", 0.07, -900, 50)), ("D", d)], 1, -500, 50), MP.MP_ROUGHNESS)
    g.out(g.custom("RubbedNormal", DETAIL.FLAT_NORMAL, [("D", d)], 3, -500, 200), MP.MP_NORMAL)


PAINTED_METAL_HLSL = r"""
float d = saturate(BrakeDust);
return lerp(Color, DustColor, d * 0.85);
"""


def painted_metal(mat, g, color, metallic, roughness, coat, coat_rough, glow=False):
    configure(mat, shading="clearcoat")
    c = g.vector("Color", color, -900, -400)
    m = g.scalar("Metallic", metallic, -900, -250)
    r = g.scalar("Roughness", roughness, -900, -150)
    cc = g.scalar("ClearCoat", coat, -900, -50)
    ccr = g.scalar("ClearCoatRoughness", coat_rough, -900, 50)
    dust = g.scalar("BrakeDust", 0.0, -900, 200, "Wear")
    dust_color = g.vector("DustColor", (0.16, 0.13, 0.1), -900, 300, "Wear")
    base = g.custom("DustedColor", PAINTED_METAL_HLSL,
                    [("Color", c), ("BrakeDust", dust), ("DustColor", dust_color)], 3, -500, -400)
    # Machined and anodised metal under a thin lacquer: brake dust and wiping leave it uneven, stones nick it down to bright metal.
    d = DETAIL.on_part(g, "T_Surf_Metal", 18.0, 0.006)
    base = g.custom("NickedColor", "return Base + (0.10 + Base) * (D.w * 0.7);", [("Base", base), ("D", d)], 3, -350, -400)
    rough = g.custom("DustedRoughness", "return lerp(clamp(Roughness + (D.z - 0.5) * 0.30 + D.w * 0.18, 0.05, 1.0), 0.8, saturate(BrakeDust));",
                     [("Roughness", r), ("BrakeDust", dust), ("D", d)], 1, -500, -150)
    ccr = g.custom("WipedCoat", "return clamp(R + saturate(D.z - 0.35) * 0.20, 0.02, 1.0);", [("R", ccr), ("D", d)], 1, -500, 80)
    g.out(g.custom("NickedNormal", DETAIL.FLAT_NORMAL, [("D", d)], 3, -500, 200), MP.MP_NORMAL)
    coat_out = g.custom("DustedCoat", "return ClearCoat * (1.0 - saturate(BrakeDust));",
                        [("ClearCoat", cc), ("BrakeDust", dust)], 1, -500, 0)
    g.out(base, MP.MP_BASE_COLOR)
    g.out(m, MP.MP_METALLIC)
    g.out(rough, MP.MP_ROUGHNESS)
    g.out(coat_out, enum_value(MP, "MP_CUSTOM_DATA0"))
    g.out(ccr, enum_value(MP, "MP_CUSTOM_DATA1"))
    cam = g.camera_vector(-900, 600)
    vn = g.vertex_normal(-900, 700)
    # Dark rims vanish into dark tyres at night: a satin sheen off the spokes separates them.
    city = night_env(g, "MetalCityReflection", r"""
float f = 0.06 + 0.94 * pow(1.0 - nvN, 4.0);
// Lamps overhead and wet road below, neutral: spokes have edges in the dark, whatever colour they are painted.
float3 lamps = float3(0.52, 0.48, 0.44) * (0.10 + 0.75 * smoothstep(0.05, 0.75, nR.z) + 0.35 * exp(-pow((nR.z + 0.25) / 0.18, 2.0)));
return (City.Sharp(nR, cP) * f * saturate(ClearCoat + 0.35) + City.Soft(nR, cP) * (Color * 0.9 + 0.09) + lamps * (Color * 0.8 + 0.055 + 0.5 * f)) * (RimGain * NightEnv);
""", [("ClearCoat", cc), ("Color", c), ("RimGain", g.scalar("NightRimGain", 1.0, -900, 1000, "Night"))],
                     cam, vn, -500, 900)
    if glow:
        strength = g.scalar("EmissiveStrength", 0.0, -900, 450)
        city = g.custom("GlowPlusCity", "return Color * Strength + City;",
                        [("Color", c), ("Strength", strength), ("City", city)], 3, -200, 450)
    g.out(city, MP.MP_EMISSIVE_COLOR)


def build_rim(mat, g, refs):
    painted_metal(mat, g, (0.018, 0.02, 0.025), 0.9, 0.3, 0.5, 0.08)


def build_caliper(mat, g, refs):
    painted_metal(mat, g, (0.01, 0.8, 1.0), 0.25, 0.35, 1.0, 0.05, glow=True)


BRAKE_GLOW_HLSL = r"""
// Heat ramp: dull red at low Glow, orange, then yellow-white when the disc is really cooking.
float g = saturate(Glow);
float3 c = lerp(GlowCool, GlowMid, saturate(g * 2.0));
c = lerp(c, GlowHot, saturate(g * 2.0 - 1.0));
return c * (GlowIntensity * g * g);
"""


def build_brake_disc(mat, g, refs):
    configure(mat, shading="lit")
    color = g.vector("Color", (0.11, 0.115, 0.13), -900, -400)
    metallic = g.scalar("Metallic", 1.0, -900, -250)
    roughness = g.scalar("Roughness", 0.42, -900, -150)
    glow = g.scalar("Glow", 0.0, -900, 0, "Heat")
    intensity = g.scalar("GlowIntensity", 25.0, -900, 100, "Heat")
    cool = g.vector("GlowCool", (0.35, 0.015, 0.0), -900, 200, "Heat")
    mid = g.vector("GlowMid", (1.0, 0.18, 0.0), -900, 350, "Heat")
    hot = g.vector("GlowHot", (1.0, 0.55, 0.12), -900, 500, "Heat")
    base = g.custom("HeatedColor", "return Color * lerp(1.0, 0.55, saturate(Glow));",
                    [("Color", color), ("Glow", glow)], 3, -500, -400)
    # Swept by the pads: fine rings about the axle, bright where they rub.
    ring_p = g.expr(unreal.MaterialExpressionLocalPosition, -1300, -150)
    rough = g.custom("HeatedRoughness",
                     "float r = length(P.xz);\n"
                     "float w = max(fwidth(r), 1e-4);\n"
                     "float rings = (sin(r * 21.0) * 0.5 + sin(r * 47.0 + 1.3) * 0.3 + sin(r * 9.7) * 0.4) * saturate(1.3 - w * 9.0);\n"
                     "return clamp(lerp(Roughness, 0.6, saturate(Glow) * 0.5) + rings * 0.13, 0.08, 1.0);",
                     [("Roughness", roughness), ("Glow", glow), ("P", ring_p)], 1, -500, -150)
    emis = g.custom("BrakeGlow", BRAKE_GLOW_HLSL,
                    [("Glow", glow), ("GlowIntensity", intensity), ("GlowCool", cool), ("GlowMid", mid),
                     ("GlowHot", hot)], 3, -500, 250)
    g.out(base, MP.MP_BASE_COLOR)
    g.out(metallic, MP.MP_METALLIC)
    g.out(rough, MP.MP_ROUGHNESS)
    g.out(emis, MP.MP_EMISSIVE_COLOR)


# ------------------------------------------------------------------------------- textured: trim, tire, carbon

TEXTURED_BASE_HLSL = r"""
float3 col = lerp(Color, BC * BCTint, saturate(UseBC));
// Bake a little of the AO into the colour (the AO pin only darkens indirect light).
col *= lerp(1.0, ORM.r, saturate(UseORM) * AOInColor);
// Carbon/fabric style sheen at glancing angles.
float nv = saturate(abs(dot(normalize(VN), normalize(CamV))));
col += SheenColor * (SheenAmount * pow(1.0 - nv, 3.0));
return lerp(saturate(col), DustColor, saturate(Dust) * 0.8);
"""

TEXTURED_NORMAL_HLSL = r"""
float s = saturate(UseN) * NormalStrength;
return normalize(float3(N.xy * s, lerp(1.0, N.z, saturate(UseN))));
"""


def textured(mat, g, refs, color, metallic, roughness, carbon=False, specular=0.5, grain=None):
    configure(mat, shading="clearcoat" if carbon else "lit")
    x0 = -1500
    c = g.vector("Color", color, x0, -700)
    bc_tint = g.vector("BaseColorTint", (1.0, 1.0, 1.0), x0, -550)
    m = g.scalar("Metallic", metallic, x0, -400)
    r = g.scalar("Roughness", roughness, x0, -300)
    r_scale = g.scalar("RoughnessScale", 1.0, x0, -200)
    spec = g.scalar("Specular", specular, x0, -100)
    ao_strength = g.scalar("AOStrength", 1.0, x0, 0)
    ao_color = g.scalar("AOInColor", 0.5, x0, 100)
    n_strength = g.scalar("NormalStrength", 1.0, x0, 200)
    use_bc = g.scalar("UseBaseColorTexture", 1.0 if refs["bc_found"] else 0.0, x0, 300, "Textures")
    use_n = g.scalar("UseNormalTexture", 1.0 if refs["n_found"] else 0.0, x0, 400, "Textures")
    use_orm = g.scalar("UseORMTexture", 1.0 if refs["orm_found"] else 0.0, x0, 500, "Textures")
    uv_scale = g.scalar("UVScale", 1.0, x0, 600, "Textures")
    sheen_color = g.vector("SheenColor", (0.35, 0.38, 0.45), x0, 750, "Sheen")
    sheen = g.scalar("SheenAmount", 0.12 if carbon else 0.0, x0, 900, "Sheen")
    dust = g.scalar("Dust", 0.0, x0, 1000, "Wear")
    dust_color = g.vector("DustColor", (0.16, 0.14, 0.12), x0, 1100, "Wear")

    uv = g.mul(g.texcoord(0, -1250, 400), uv_scale, -1100, 400)
    bc = g.texture("BaseColorTexture", refs["bc"], -900, 100, uv)
    nrm = g.texture("NormalTexture", refs["n"], -900, 400, uv)
    orm = g.texture("ORMTexture", refs["orm"], -900, 700, uv)
    cam = g.camera_vector(-900, 950)
    vn = g.vertex_normal(-900, 1050)

    base = g.custom("SurfaceColor", TEXTURED_BASE_HLSL,
                    [("Color", c), ("BC", bc), ("BCTint", bc_tint), ("UseBC", use_bc), ("ORM", orm),
                     ("UseORM", use_orm), ("AOInColor", ao_color), ("VN", vn), ("CamV", cam),
                     ("SheenColor", sheen_color), ("SheenAmount", sheen), ("Dust", dust),
                     ("DustColor", dust_color)], 3, -450, -500)
    metal = g.custom("SurfaceMetallic", "return lerp(Metallic, ORM.b, saturate(UseORM));",
                     [("Metallic", m), ("ORM", orm), ("UseORM", use_orm)], 1, -450, -250)
    rough = g.custom("SurfaceRoughness",
                     "float r = lerp(Roughness, ORM.g, saturate(UseORM)) * RoughnessScale;\n"
                     "return saturate(lerp(r, 0.9, saturate(Dust)));",
                     [("Roughness", r), ("ORM", orm), ("UseORM", use_orm), ("RoughnessScale", r_scale),
                      ("Dust", dust)], 1, -450, -100)
    ao = g.custom("SurfaceAO", "return lerp(1.0, ORM.r, saturate(UseORM) * saturate(AOStrength));",
                  [("ORM", orm), ("UseORM", use_orm), ("AOStrength", ao_strength)], 1, -450, 50)
    normal = g.custom("SurfaceNormal", TEXTURED_NORMAL_HLSL,
                      [("N", nrm), ("UseN", use_n), ("NormalStrength", n_strength)], 3, -450, 200)
    if grain:
        # Moulded trim and rubber have a grain; smooth, they were the shiniest-looking black on the car.
        d = DETAIL.on_part(g, grain[0], grain[1], grain[2], 1.0, x0, 1700)
        rough = g.custom("GrainRoughness", "return saturate(R + (0.5 - D.z) * 0.18 + D.w * 0.10);", [("R", rough), ("D", d)], 1, -250, -100)
        normal = g.custom("GrainNormal", DETAIL.NORMAL, [("Base", normal), ("D", d)], 3, -250, 200)
    g.out(base, MP.MP_BASE_COLOR)
    g.out(metal, MP.MP_METALLIC)
    g.out(rough, MP.MP_ROUGHNESS)
    g.out(ao, MP.MP_AMBIENT_OCCLUSION)
    g.out(spec, MP.MP_SPECULAR)
    if carbon:
        # Glossy resin coat stays flat; the twill weave lives under it.
        coat = g.scalar("ClearCoat", 0.15, x0, 1250, "Coat")
        coat_rough = g.scalar("ClearCoatRoughness", 0.06, x0, 1350, "Coat")
        bleed = g.scalar("CoatBumpBleed", 0.15, x0, 1450, "Coat")
        g.out(coat, enum_value(MP, "MP_CUSTOM_DATA0"))
        g.out(coat_rough, enum_value(MP, "MP_CUSTOM_DATA1"))
        top = g.custom("CoatNormal", "return normalize(lerp(float3(0.0, 0.0, 1.0), Weave, saturate(Bleed)));",
                       [("Weave", normal), ("Bleed", bleed)], 3, -200, 350)
        g.out(top, MP.MP_NORMAL)
        g.clear_coat_bottom_normal(normal, -200, 500)
    else:
        g.out(normal, MP.MP_NORMAL)


def build_car_trim(mat, g, refs):
    # (Specular: with 4% the low sun behind the camera turned every black panel into flat brown card.)
    textured(mat, g, refs, (0.0022, 0.0024, 0.003), 0.0, 0.55, specular=0.2, grain=("T_Surf_Leather", 5.0, 0.006))


def build_tire(mat, g, refs):
    # Rubber is the darkest thing on a car. With the usual 4% mirror the low sun turned it into brown card.
    textured(mat, g, refs, (0.004, 0.004, 0.005), 0.0, 0.86, specular=0.16, grain=("T_Surf_Stone", 22.0, 0.012))


def build_carbon(mat, g, refs):
    textured(mat, g, refs, (0.0015, 0.0015, 0.002), 0.0, 0.42, carbon=True)


def build_car_interior(mat, g, refs):
    configure(mat, shading="lit")
    color = g.vector("Color", (0.0086, 0.0086, 0.012), -900, -400)
    roughness = g.scalar("Roughness", 0.72, -900, -250)
    metallic = g.scalar("Metallic", 0.0, -900, -150)
    specular = g.scalar("Specular", 0.35, -900, -50)
    sheen_color = g.vector("SheenColor", (0.2, 0.2, 0.24), -900, 100)
    sheen = g.scalar("SheenAmount", 0.15, -900, 250)
    cam = g.camera_vector(-900, 400)
    vn = g.vertex_normal(-900, 500)
    # Leather: rounded grain between dark creases, polished on the tops where people sit and hold.
    d = DETAIL.on_part(g, "T_Surf_Leather", 15.0, 0.038, fade=80.0)
    base = g.custom("LeatherColor",
                    "float nv = saturate(abs(dot(normalize(VN), normalize(CamV))));\n"
                    "float3 c = Color * (1.0 - 0.26 * D.w) * (1.0 + 0.16 * (D.z - 0.5));\n"
                    "return saturate(c + SheenColor * (SheenAmount * pow(1.0 - nv, 2.5)));",
                    [("Color", color), ("SheenColor", sheen_color), ("SheenAmount", sheen), ("VN", vn),
                     ("CamV", cam), ("D", d)], 3, -500, -300)
    g.out(base, MP.MP_BASE_COLOR)
    g.out(g.custom("LeatherRoughness", "return clamp(R * 0.80 - (D.z - 0.5) * 0.34 + D.w * 0.22, 0.24, 1.0);",
                   [("R", roughness), ("D", d)], 1, -500, -150), MP.MP_ROUGHNESS)
    g.out(g.custom("LeatherNormal", DETAIL.FLAT_NORMAL, [("D", d)], 3, -500, 200), MP.MP_NORMAL)
    g.out(metallic, MP.MP_METALLIC)
    g.out(specular, MP.MP_SPECULAR)


# ----------------------------------------------------------------------------------------- lights

LIGHT_HLSL = r"""
float i = lerp(Intensity, BrakeIntensity, saturate(Braking)) * EmissiveScale;
// Optional LED segmentation along UV0.x (1 UV = 1 m): SegmentAmount 0 = continuous strip.
float seg = 0.5 + 0.5 * cos(UV.x * SegmentDensity * 6.28318);
float led = lerp(1.0, smoothstep(0.15, 0.85, seg) * 1.5 + 0.25, saturate(SegmentAmount));
// LEDs read a touch brighter head-on.
float3 V = normalize(CamV);
float nv = saturate(abs(dot(normalize(VN), V)));
// car.json strengths of 1-4 drew flat red tape: lift the dim lamps and let the emitter burn a little whiter than its rim.
i = i * 2.4 / (1.0 + i / 22.0);
float hot = pow(nv, 3.0);
float3 plain = (Color + float3(0.05, 0.045, 0.05) * hot) * (i * led * lerp(0.55, 1.15, hot));
if (S0.x <= 0.0) { return plain; }

// Rear lamps: find the bar this pixel belongs to and draw what is behind its lens.
float3 B[4] = { B0, B1, B2, B3 };
float3 S[4] = { S0, S1, S2, S3 };
float best = 1.0e6;
float2 at = 0.0, size = 1.0;
for (int k = 0; k < 4; ++k)
{
    if (S[k].x <= 0.0) { continue; }
    float2 d = float2(abs(P.y), P.z) - B[k].xy;
    // A bar across the middle of the car is its own mirror image.
    d = float2(d.x * S[k].y + d.y * S[k].z, d.y * S[k].y - d.x * S[k].z);
    float2 h = float2(B[k].z, S[k].x);
    float far = max(abs(d.x) - h.x, abs(d.y) - h.y);
    if (far < best) { best = far; at = d; size = h; }
}
if (best > 1.5) { return plain * 0.5; }
bool upright = size.y > size.x;
float2 q = upright ? at.yx : at, h = upright ? size.yx : size;      // q.x along the bar, q.y across it
float disky = smoothstep(0.55, 0.8, h.y / h.x);                      // a disc, not a bar
// The bulbs sit deeper than the lens: they slide against its frame as the view moves.
q.y -= clamp((upright ? 0.0 : V.z), -0.6, 0.6) * min(h.y, 1.6) * 0.9;
float t = q.y / h.y;
float cells = 2.6;                                                   // cm between bulbs
float seen = saturate(1.6 - fwidth(q.x) * 1.5);                      // too small to tell apart: an even line
float bulb = lerp(0.72, 0.42 + 0.58 * pow(0.5 + 0.5 * cos(q.x * 6.28318 / cells), 2.0), seen);
float line_ = exp(-t * t * 5.5) * bulb;
float disc = length(q / h);
float ring = exp(-pow((disc - 0.70) * 7.0, 2.0)) + 0.9 * exp(-disc * disc * 14.0);
float core = lerp(line_, ring, disky);
float edge = lerp(max(saturate((abs(q.x) - h.x + 1.2) / 1.2), abs(t)), disc, disky);
float frame = 1.0 - smoothstep(0.62, 1.0, edge);                     // the lens darkens into its housing
float body = lerp(0.10, 0.42, frame) * (0.82 + 0.18 * cos(q.x * 6.28318 / 0.65) * seen);
float3 glow = Color * body + (Color + float3(0.10, 0.16, 0.10)) * (core * 2.6);
return glow * (i * lerp(0.75, 1.1, hot));
"""


def build_car_light(mat, g, refs):
    configure(mat, shading="lit")
    color = g.vector("Color", (0.8, 0.92, 1.0), -900, -500, "Light")
    intensity = g.scalar("Intensity", 30.0, -900, -350, "Light")
    brake_int = g.scalar("BrakeIntensity", 30.0, -900, -250, "Light")
    braking = g.scalar("Braking", 0.0, -900, -150, "Light")
    scale = g.scalar("EmissiveScale", 1.0, -900, -50, "Light")
    seg_amount = g.scalar("SegmentAmount", 0.0, -900, 50, "Light")
    seg_density = g.scalar("SegmentDensity", 80.0, -900, 150, "Light")
    lens = g.vector("LensColor", (1.0, 1.0, 1.0), -900, 300, "Lens")
    roughness = g.scalar("Roughness", 0.2, -900, 450, "Lens")
    metallic = g.scalar("Metallic", 0.0, -900, 550, "Lens")
    uv = g.texcoord(0, -900, 700)
    cam = g.camera_vector(-900, 800)
    vn = g.vertex_normal(-900, 900)
    local = g.expr(unreal.MaterialExpressionLocalPosition, -900, 1000)   # cm in the body mesh: x forward, z up
    bars = []
    for i in range(MAX_LAMP_BARS):
        bars.append(("B{}".format(i), g.vector("LampBar{}".format(i), (0.0, 0.0, 0.0), -1300, 1100 + 300 * i, "Lamp bars")))
        bars.append(("S{}".format(i), g.vector("LampShape{}".format(i), (0.0, 1.0, 0.0), -1300, 1250 + 300 * i, "Lamp bars")))
    emis = g.custom("LEDEmissive", LIGHT_HLSL,
                    [("Color", color), ("Intensity", intensity), ("BrakeIntensity", brake_int),
                     ("Braking", braking), ("EmissiveScale", scale), ("SegmentAmount", seg_amount),
                     ("SegmentDensity", seg_density), ("UV", uv), ("VN", vn), ("CamV", cam), ("P", local)] + bars,
                    3, -500, 0)
    g.out(lens, MP.MP_BASE_COLOR)
    g.out(roughness, MP.MP_ROUGHNESS)
    g.out(metallic, MP.MP_METALLIC)
    g.out(emis, MP.MP_EMISSIVE_COLOR)


# ----------------------------------------------------------------------------------------- exhaust

def exhaust_ramp_hlsl():
    lines = ["// Titanium heat tint along UV0.v (0 = polished lip, 1 = deep end of the pipe).",
             "float v = saturate(UV.y);",
             "float3 c = C0;"]
    for i in range(1, MAX_TINT_STOPS):
        lines.append("c = lerp(c, C{i}, saturate((v - P{p}) / max(P{i} - P{p}, 1e-4)));".format(i=i, p=i - 1))
    lines.append("return lerp(Color, c, saturate(HeatTintAmount));")
    return "\n".join(lines)


EXHAUST_GLOW_HLSL = r"""
// Inner pipe glow for nitro / hot lift-off pops, strongest deep in the pipe.
float v = saturate(UV.y);
return HeatGlowColor * (HeatGlow * HeatGlow * HeatGlowIntensity * smoothstep(0.30, 1.0, v));
"""


def build_exhaust(mat, g, refs):
    configure(mat, shading="lit", two_sided=True)  # deep pipes are seen from inside
    color = g.vector("Color", (0.19, 0.14, 0.24), -1300, -900)
    metallic = g.scalar("Metallic", 1.0, -1300, -750)
    roughness = g.scalar("Roughness", 0.24, -1300, -650)
    lip_rough = g.scalar("LipRoughness", 0.12, -1300, -550)
    amount = g.scalar("HeatTintAmount", 1.0, -1300, -450, "HeatTint")
    uv = g.texcoord(0, -1300, -300)
    inputs = [("UV", uv), ("Color", color), ("HeatTintAmount", amount)]
    for i in range(MAX_TINT_STOPS):
        pos, hx = DEFAULT_TINT_RAMP[i] if i < len(DEFAULT_TINT_RAMP) else (1.0, DEFAULT_TINT_RAMP[-1][1])
        inputs.append(("C{}".format(i), g.vector("TintColor{}".format(i), hex_rgb(hx), -1600, -200 + i * 220,
                                                  "HeatTint")))
        inputs.append(("P{}".format(i), g.scalar("TintPos{}".format(i), pos, -1600, -100 + i * 220, "HeatTint")))
    base = g.custom("HeatTintRamp", exhaust_ramp_hlsl(), inputs, 3, -900, -600)
    rough = g.custom("LipRoughness", "return lerp(LipRoughness, Roughness, smoothstep(0.0, 0.1, saturate(UV.y)));",
                     [("UV", uv), ("LipRoughness", lip_rough), ("Roughness", roughness)], 1, -900, -300)
    glow = g.scalar("HeatGlow", 0.0, -1300, 1700, "Glow")
    glow_int = g.scalar("HeatGlowIntensity", 0.75, -1300, 1800, "Glow")
    glow_color = g.vector("HeatGlowColor", (1.0, 0.11, 0.015), -1300, 1900, "Glow")
    emis = g.custom("PipeGlow", EXHAUST_GLOW_HLSL,
                    [("UV", uv), ("HeatGlow", glow), ("HeatGlowIntensity", glow_int),
                     ("HeatGlowColor", glow_color)], 3, -900, 1700)
    g.out(base, MP.MP_BASE_COLOR)
    g.out(metallic, MP.MP_METALLIC)
    g.out(rough, MP.MP_ROUGHNESS)
    g.out(emis, MP.MP_EMISSIVE_COLOR)


FLAME_HLSL = r"""
// Nitro flame shell (cone / plume mesh, two-sided additive). Bright view-facing core, soft fading edges,
// a scrolling layered-sine breakup along UV0.v and a global flicker.
float3 V = normalize(CamV);
float3 N = normalize(VN);
float facing = saturate(abs(dot(N, V)));
float core = pow(facing, max(CoreSharpness, 0.1));
float edge = pow(facing, max(EdgeSoftness, 0.1));
float t = T;
float2 p = float2(UV.x * NoiseScale * 6.28318, UV.y * NoiseScale - t * ScrollSpeed);
float n1 = sin(p.x + sin(p.y * 1.7 + t * 3.1) * 1.3) * sin(p.y * 2.3 + sin(p.x * 0.5 + t * 1.7) * 2.0);
float n2 = sin(p.x * 2.0 + p.y * 3.7 - t * 5.3) * sin(p.y * 5.1 + t * 2.9);
float n = saturate((n1 * 0.65 + n2 * 0.35) * 0.5 + 0.5);
float flicker = 1.0 - FlickerAmount * (0.5 + 0.5 * sin(t * FlickerSpeed + Seed * 17.0)) * (0.55 + 0.45 * n);
float breakup = saturate(lerp(1.0, n * 1.6, NoiseAmount) + core * 0.5);
// Optional fade toward the flame tip along UV0.v (TipFadeV: 0 off, 1 tip at v = 1, -1 tip at v = 0).
float v = (TipFadeV < 0.0) ? (1.0 - UV.y) : UV.y;
float tip = lerp(1.0, 1.0 - smoothstep(0.35, 1.0, v), saturate(abs(TipFadeV)));
float3 col = lerp(OuterColor, CoreColor, core);
return col * (Intensity * edge * breakup * flicker * tip) * Inst.rgb * InstA;
"""


def build_exhaust_flame(mat, g, refs):
    configure(mat, blend="additive", shading="unlit", two_sided=True, fx=True)
    set_prop(mat, "enable_responsive_aa", True, required=False)  # keeps thin fast flames from smearing under TAA
    core_color = g.vector("Color", (0.8, 0.92, 1.0), -1200, -700)
    outer = g.vector("OuterColor", (0.05, 0.4, 1.0), -1200, -550)
    intensity = g.scalar("Intensity", 25.0, -1200, -400)
    core_sharp = g.scalar("CoreSharpness", 3.0, -1200, -300)
    edge_soft = g.scalar("EdgeSoftness", 1.5, -1200, -200)
    flicker_speed = g.scalar("FlickerSpeed", 23.0, -1200, -100, "Flicker")
    flicker_amount = g.scalar("FlickerAmount", 0.35, -1200, 0, "Flicker")
    noise_scale = g.scalar("NoiseScale", 3.0, -1200, 100, "Flicker")
    noise_amount = g.scalar("NoiseAmount", 0.6, -1200, 200, "Flicker")
    scroll = g.scalar("ScrollSpeed", 6.0, -1200, 300, "Flicker")
    seed = g.scalar("Seed", 0.0, -1200, 400, "Flicker")
    tip_fade = g.scalar("TipFadeV", 0.0, -1200, 500)
    i0 = g.instance_data(0, 1.0, -1200, 750)
    i1 = g.instance_data(1, 1.0, -1200, 850)
    i2 = g.instance_data(2, 1.0, -1200, 950)
    i3 = g.instance_data(3, 1.0, -1200, 1050)
    inst = g.custom("InstanceTint", "return float3(I0, I1, I2);", [("I0", i0), ("I1", i1), ("I2", i2)],
                    3, -900, 850)
    uv = g.texcoord(0, -900, 1000)
    cam = g.camera_vector(-900, 1100)
    vn = g.vertex_normal(-900, 1200)
    time = g.time(-900, 1300)
    flame = g.custom("NitroFlame", FLAME_HLSL,
                     [("CamV", cam), ("VN", vn), ("UV", uv), ("T", time), ("CoreColor", core_color),
                      ("OuterColor", outer), ("Intensity", intensity), ("CoreSharpness", core_sharp),
                      ("EdgeSoftness", edge_soft), ("FlickerSpeed", flicker_speed),
                      ("FlickerAmount", flicker_amount), ("NoiseScale", noise_scale),
                      ("NoiseAmount", noise_amount), ("ScrollSpeed", scroll), ("Seed", seed),
                      ("TipFadeV", tip_fade), ("Inst", inst), ("InstA", i3)], 3, -500, 0)
    depth_fade = g.expr(unreal.MaterialExpressionDepthFade, -500, 400)
    set_prop(depth_fade, "opacity_default", 1.0, required=False)
    set_prop(depth_fade, "fade_distance_default", 15.0, required=False)  # soft where the cone meets the car
    g.out(g.mul(flame, depth_fade, -200, 200), MP.MP_EMISSIVE_COLOR)


SHIMMER_HLSL = r"""
// Heat haze: two drifting layered-sine fields (rising along UV0.v) give a 2D screen offset, faded to zero
// at the quad's edges so it never shows a border. Returns (offset.x, offset.y, mask).
float2 p = UV * Scale;
float t = T * Speed;
float nx = sin(p.x * 6.1 + t * 1.3 + sin(p.y * 4.3 + t * 2.1) * 1.7) * sin(p.y * 7.9 + t * 2.7);
float ny = sin(p.y * 5.3 + t * 1.9 + sin(p.x * 3.7 - t * 1.1) * 2.3) * sin(p.x * 8.3 - t * 2.3);
float r = length(UV - 0.5) * 2.0;
float mask = (1.0 - smoothstep(0.3, 1.0, r)) * saturate(Amount);
return float3(nx, ny, mask);
"""


def build_heat_shimmer(mat, g, refs):
    configure(mat, blend="translucent", shading="lit", two_sided=True, fx=True)
    set_prop(mat, "translucency_lighting_mode",
             enum_value(unreal.TranslucencyLightingMode, "TLM_VOLUMETRIC_NON_DIRECTIONAL"), required=False)
    mode = "normal"
    try:
        two_d = enum_value(unreal.RefractionMode, "RM_2D_OFFSET", "RM_2DOFFSET", "RM_2_D_OFFSET")  # UE-API-CHECK
        if set_prop(mat, "refraction_method", two_d, required=False):  # UE-API-CHECK: UMaterial::RefractionMethod
            mode = "2d"
    except AttributeError as exc:
        warn("RefractionMode 2D offset unavailable ({})".format(exc))
    if mode != "2d":
        warn("M_Apex_HeatShimmer: using Pixel Normal Offset refraction")
        try:
            set_prop(mat, "refraction_method", enum_value(unreal.RefractionMode, "RM_PIXEL_NORMAL_OFFSET"),
                     required=False)
        except AttributeError:
            pass
    amount = g.scalar("Amount", 1.0, -900, -400)
    strength = g.scalar("Strength", 0.006, -900, -300)
    speed = g.scalar("Speed", 2.5, -900, -200)
    scale = g.scalar("Scale", 2.0, -900, -100)
    opacity = g.scalar("Opacity", 0.0, -900, 0)
    uv = g.texcoord(0, -900, 150)
    time = g.time(-900, 250)
    field = g.custom("HeatField", SHIMMER_HLSL,
                     [("UV", uv), ("T", time), ("Speed", speed), ("Scale", scale), ("Amount", amount)],
                     3, -550, 0)
    if mode == "2d":
        # 2D Offset: explicit screen offset, independent of resolution; Strength is in screen fractions.
        refr = g.custom("HeatOffset", "return F.xy * (F.z * Strength);", [("F", field), ("Strength", strength)],
                        2, -250, 0)
    else:
        # Pixel Normal Offset: 1.0 = none, 2.0 = full normal offset.
        refr = g.custom("HeatRefraction", "return 1.0 + F.z * Strength * 100.0;",
                        [("F", field), ("Strength", strength)], 1, -250, 0)
        normal = g.custom("HeatNormal", "return normalize(float3(F.xy * F.z * 0.5, 1.0));", [("F", field)],
                          3, -250, 150)
        g.out(normal, MP.MP_NORMAL)
    g.out(refr, MP.MP_REFRACTION)
    g.out(opacity, MP.MP_OPACITY)
    g.out(g.const(0.0, -250, 300), MP.MP_BASE_COLOR)
    g.out(g.const(0.0, -250, 400), MP.MP_SPECULAR)


HEADLIGHT_POOL_HLSL = r"""
// What the dipped beams leave on the road ahead of the player, metres: u ahead of the nose, y to the right.
float u = UV.x * 36.0;
float y = (UV.y * 2.0 - 1.0) * 9.0;
float w = 0.70 + 0.155 * u;
float2 c = (y - float2(-0.75 - 0.075 * u, 0.75 + 0.095 * u)) / w;     // toed out: from the chase camera the car hides what lies dead ahead
// The beam climbs to the right, so the right lamp carries further.
float2 far = float2(15.0, 21.0);
float2 lamps = exp(-c * c) / (1.0 + pow(u / far, 2.4));
float hot = dot(lamps, float2(1.0, 1.0)) * smoothstep(0.0, 6.5, u);
float wide = exp(-pow(abs(y) / (2.0 + 0.50 * u), 2.6)) * smoothstep(0.0, 3.0, u) / (1.0 + pow(u / 13.0, 2.2));
float a = y / (u + 2.2);
float facets = 1.0 + 0.15 * sin(a * 27.0 + 0.6) + 0.10 * sin(a * 59.0 + 2.1);      // reflector ribs: a beam is never even
// Worn lanes and patches; the fine grain fades out before it gets thinner than a pixel.
float2 q = WP.xy / 130.0;
float worn = 0.5 + 0.5 * sin(q.x * 1.7 + sin(q.y * 2.3) * 1.6) * sin(q.y * 1.9 - q.x * 0.8);
float2 gp = WP.xy * 0.45;
float2 gi = floor(gp), gf = frac(gp);
gf = gf * gf * (3.0 - 2.0 * gf);
#define APEX_BH(o) frac(sin(dot(fmod(gi + (o), 289.0), float2(12.9898, 78.233))) * 43758.5453)
float grain = lerp(lerp(APEX_BH(float2(0, 0)), APEX_BH(float2(1, 0)), gf.x), lerp(APEX_BH(float2(0, 1)), APEX_BH(float2(1, 1)), gf.x), gf.y);
#undef APEX_BH
float k = (0.82 + 0.30 * worn) * lerp(1.0, 0.70 + 0.60 * grain, saturate(1.0 - u / 14.0));
// Road only: the light thins out above it (kerbs, barrier feet), at the box's ends and under the bumper of the car ahead.
float h = abs(dot(WP - OP, OD));
float r = Reach * 0.01;
float keep = (1.0 - smoothstep(35.0, 120.0, h)) * (1.0 - smoothstep(0.80, 1.0, abs(UV.y * 2.0 - 1.0))) * (1.0 - smoothstep(max(r - 5.0, 0.0), r, u));
return Color * ((hot * 0.70 + wide * 0.45) * facets * k * keep * Beam * Gain / max(Alpha, 0.01));     // the pass multiplies by opacity
"""


def build_headlight_pool(mat, g, refs):
    """Road decal drawn by ApexCarGround ahead of the player at night: the lit road without a light pass."""
    configure(mat, blend="translucent", shading="lit")
    set_prop(mat, "material_domain", enum_value(unreal.MaterialDomain, "MD_DEFERRED_DECAL"))
    op = g.const(0.03, -900, 800)
    pool = g.custom("HeadlightPool", HEADLIGHT_POOL_HLSL,
                    [("UV", g.texcoord(0, -900, 0)), ("WP", g.expr(unreal.MaterialExpressionWorldPosition, -900, 100)),
                     ("OP", g.vector("RoadPoint", (0.0, 0.0, 0.0), -900, 200)), ("OD", g.vector("RoadUp", (0.0, 0.0, 1.0), -900, 300)),
                     ("Color", g.vector("Color", (0.86, 0.93, 1.0), -900, 400)), ("Beam", g.scalar("Beam", 0.0, -900, 500)),
                     ("Reach", g.scalar("Reach", 3400.0, -900, 600)), ("Gain", g.scalar("Gain", 0.80, -900, 700)), ("Alpha", op)], 3, -500, 0)
    g.out(pool, MP.MP_EMISSIVE_COLOR)
    g.out(op, MP.MP_OPACITY)
    # The light comes from the emissive pass; 3% of a dark asphalt is all it does to the road's own surface.
    g.out(g.expr(unreal.MaterialExpressionConstant3Vector, -500, 400, constant=unreal.LinearColor(0.04, 0.04, 0.045, 1.0)), MP.MP_BASE_COLOR)


MASTERS = (
    ("M_Apex_CarPaint", build_car_paint),
    ("M_Apex_CarGlass", build_car_glass),
    ("M_Apex_Mirror", build_mirror),
    ("M_Apex_Chrome", build_chrome),
    ("M_Apex_CarTrim", build_car_trim),
    ("M_Apex_Carbon", build_carbon),
    ("M_Apex_Tire", build_tire),
    ("M_Apex_Rim", build_rim),
    ("M_Apex_Caliper", build_caliper),
    ("M_Apex_BrakeDisc", build_brake_disc),
    ("M_Apex_CarLight", build_car_light),
    ("M_Apex_CarInterior", build_car_interior),
    ("M_Apex_Exhaust", build_exhaust),
    ("M_Apex_ExhaustFlame", build_exhaust_flame),
    ("M_Apex_HeatShimmer", build_heat_shimmer),
    ("M_Apex_HeadlightPool", build_headlight_pool),
)

TEXTURED_MASTERS = ("M_Apex_CarTrim", "M_Apex_Tire", "M_Apex_Carbon")


# ----------------------------------------------------------------------------------------- slot planning

def plan_slots(cars):
    """slot -> (master, reference car). The reference car is the first car (ready first) that has the slot."""
    all_slots = set(STANDARD_SLOTS)
    for car in cars:
        all_slots.update(car.slots())
    plan = {}
    for slot in sorted(all_slots):
        ref = next((c for c in cars if slot in c.slots()), None)
        mat = ref.materials.get(slot) if ref else None
        tex = ref.slot_textures(slot) if ref else {}
        plan[slot] = (master_for_slot(slot, mat, tex), ref)
    return plan


def master_texture_refs(cars, plan):
    """Default textures for each master's texture parameters, taken from the car data where possible."""
    refs = {}
    flake = next((c.flake_texture() for c in cars if c.flake_texture()), None)
    flake_tex = load_texture(flake) if unreal is not None else flake
    base = {"flake": flake_tex, "flake_path": flake}
    for name, _ in MASTERS:
        r = dict(base)
        if name in TEXTURED_MASTERS:
            for role, key in (("BC", "bc"), ("N", "n"), ("ORM", "orm")):
                found = None
                for slot, (master, _ref) in sorted(plan.items()):
                    if master != name:
                        continue
                    for car in cars:
                        found = car.slot_textures(slot).get(role)
                        if found and (unreal is None or load_texture(found)):
                            break
                        found = None
                    if found:
                        break
                r[key + "_path"] = found
                r[key + "_found"] = bool(found)
                r[key] = load_texture(found) if (unreal is not None and found) else found
        refs[name] = r
    return refs


def resolve_engine_fallbacks(refs):
    """Fill missing default textures with engine textures (UE only)."""
    engine = {k: load_texture(p) for k, p in ENGINE_TEXTURES.items()}
    gaps = import_gap_texture() or engine["masks"]
    for key, missing in (("color", "engine colour"), ("normal", "engine normal"), ("masks", "engine white"),
                         ("black", "engine black")):
        if engine[key] is None:
            error("could not load {} texture {}".format(missing, ENGINE_TEXTURES[key]))
    for name, r in refs.items():
        r["black"] = engine["black"]
        r["gaps"] = gaps
        if r.get("flake") is None:
            if name == "M_Apex_CarPaint":
                warn("no car ships a flake normal (T_*Flake*_N used_by M_Paint); flakes use a flat normal")
            r["flake"] = engine["normal"]
        for key, fb in (("bc", "color"), ("n", "normal"), ("orm", "masks")):
            if key + "_found" in r and r.get(key) is None:
                r[key] = engine[fb]
                r[key + "_found"] = False


# ----------------------------------------------------------------------------------------- instances

def get_or_create_mi(name, parent):
    path = asset_path(name)
    if EAL.does_asset_exist(path):
        mi = EAL.load_asset(path)
        if not isinstance(mi, unreal.MaterialInstanceConstant):
            error("{} exists but is a {}, not a MaterialInstanceConstant; delete it and re-run".format(
                path, type(mi).__name__))
            return None
    else:
        tools = unreal.AssetToolsHelpers.get_asset_tools()
        mi = tools.create_asset(name, CAR_DIR, unreal.MaterialInstanceConstant,
                                unreal.MaterialInstanceConstantFactoryNew())
        if mi is None:
            error("could not create {}".format(path))
            return None
    MEL.set_material_instance_parent(mi, parent)
    MEL.clear_all_material_instance_parameters(mi)  # every run starts from the master defaults
    return mi


def build_instance(name, master, ps, masters):
    parent = masters.get(master)
    if parent is None:
        error("{}: master {} missing".format(name, master))
        return False
    mi = get_or_create_mi(name, parent)
    if mi is None:
        return False
    known = MASTER_PARAMS.get(master, {})
    ok = True
    for pname, value in sorted(ps.scalars.items()):
        if known.get(pname) != "scalar":
            error("{}: {} has no scalar parameter {}".format(name, master, pname))
            ok = False
        elif not MEL.set_material_instance_scalar_parameter_value(mi, pname, value):
            error("{}: set scalar {} failed".format(name, pname))
            ok = False
    for pname, rgb in sorted(ps.vectors.items()):
        if known.get(pname) != "vector":
            error("{}: {} has no vector parameter {}".format(name, master, pname))
            ok = False
        elif not MEL.set_material_instance_vector_parameter_value(
                mi, pname, unreal.LinearColor(rgb[0], rgb[1], rgb[2], rgb[3] if len(rgb) > 3 else 1.0)):
            error("{}: set vector {} failed".format(name, pname))
            ok = False
    for pname, tpath in sorted(ps.textures.items()):
        if known.get(pname) != "texture":
            error("{}: {} has no texture parameter {}".format(name, master, pname))
            ok = False
            continue
        tex = load_texture(tpath)
        if tex is None:
            warn("{}: texture {} not found; {} keeps the master default".format(name, tpath, pname))
            continue
        if not MEL.set_material_instance_texture_parameter_value(mi, pname, tex):
            error("{}: set texture {} failed".format(name, pname))
            ok = False
    MEL.update_material_instance(mi)
    path = asset_path(name)
    if not EAL.save_asset(path, only_if_is_dirty=False):
        error("save failed for {}".format(path))
        return False
    return ok


def guard_textures(ps, master, refs):
    """Drop texture overrides whose sampler type differs from the master's default (would break the MI)."""
    r = refs.get(master, {})
    keys = {"BaseColorTexture": "bc", "NormalTexture": "n", "ORMTexture": "orm", "FlakeNormal": "flake"}
    for pname in list(ps.textures.keys()):
        default = r.get(keys.get(pname, ""))
        tex = load_texture(ps.textures[pname])
        if default is None or tex is None:
            continue
        if sampler_for(tex) != sampler_for(default):
            warn("{} for {} has a different sampler type than the master default; not applied".format(
                ps.textures[pname], pname))
            del ps.textures[pname]
            flag = {"BaseColorTexture": "UseBaseColorTexture", "NormalTexture": "UseNormalTexture",
                    "ORMTexture": "UseORMTexture"}.get(pname)
            if flag:
                ps.s(flag, 0.0)


def instance_plan(cars, plan):
    """[(mi name, master, ParamSet)] for every instance this run creates."""
    out = []
    for slot, (master, ref) in sorted(plan.items()):
        ps = slot_params(ref, slot, master) if ref else ParamSet()
        out.append((slot_mi_name(slot), master, ps))
    ref_accent = next((c for c in cars if "M_PaintAccent" in c.materials), None)
    if ref_accent is not None:
        ps = ParamSet()
        acc = slot_params(ref_accent, "M_PaintAccent", "M_Apex_CarPaint")
        for key in ("Metallic", "Roughness", "ClearCoat", "ClearCoatRoughness"):
            if key in acc.scalars:
                ps.s(key, acc.scalars[key])
        if "BaseColor" in acc.vectors:
            ps.v("Color", acc.vectors["BaseColor"])
        out.append(("MI_Car_Caliper", "M_Apex_Caliper", ps))
    else:
        out.append(("MI_Car_Caliper", "M_Apex_Caliper", ParamSet()))
    for car in cars:
        for slot in sorted(car.slots()):
            master = plan[slot][0]
            out.append((car_slot_mi_name(car.name, slot), master, slot_params(car, slot, master)))
        for variant in car.cj.get("paint_variants") or []:
            if not isinstance(variant, dict) or not variant.get("name"):
                continue
            vname = pascal(variant["name"])
            out.append(("MI_CarPaint_{}_{}".format(car.name, vname), "M_Apex_CarPaint",
                        paint_params(car, "M_Paint", car.materials.get("M_Paint") or {}, variant)))
            out.append(("MI_CarPaintAccent_{}_{}".format(car.name, vname), "M_Apex_CarPaint",
                        paint_params(car, "M_PaintAccent", car.materials.get("M_PaintAccent") or {}, variant)))
    seen = set()
    for name, _m, _p in out:
        if name in seen:
            error("instance name collision: {}".format(name))
        seen.add(name)
    return out


# ----------------------------------------------------------------------------------------- meshes / coverage

def mesh_slot_names(mesh):
    names = []
    if isinstance(mesh, unreal.StaticMesh):
        for m in get_prop(mesh, "static_materials", []) or []:
            n = get_prop(m, "material_slot_name") or get_prop(m, "imported_material_slot_name")
            if n is not None and str(n) not in ("", "None"):
                names.append(str(n))
    elif isinstance(mesh, unreal.SkeletalMesh):
        for m in get_prop(mesh, "materials", []) or []:
            n = get_prop(m, "material_slot_name") or get_prop(m, "imported_material_slot_name")
            if n is not None and str(n) not in ("", "None"):
                names.append(str(n))
    return names


def scan_car_meshes(car):
    """Fill car.mesh_slots from every mesh of the car that is actually imported."""
    paths = list(car.mesh_paths())
    folder = car.folder()
    try:
        if EAL.does_directory_exist(folder):
            for p in EAL.list_assets(folder, recursive=True, include_folder=False):
                obj = p if "." in p.rsplit("/", 1)[-1] else "{0}.{1}".format(p, p.rsplit("/", 1)[-1])
                if obj not in paths:
                    paths.append(obj)
    except Exception as exc:  # noqa: BLE001
        warn("could not list {}: {}".format(folder, exc))
    found = 0
    for p in paths:
        try:
            asset = unreal.load_asset(p)
        except Exception:  # noqa: BLE001
            asset = None
        if not isinstance(asset, (unreal.StaticMesh, unreal.SkeletalMesh)):
            continue
        found += 1
        for slot in mesh_slot_names(asset):
            car.mesh_slots.setdefault(slot, []).append(asset.get_name())
    if found == 0:
        warn("car {}: no imported meshes found under {} (coverage uses car.json slots only)".format(car.id, folder))
    return found


def coverage_report(cars, plan):
    log("")
    log("coverage report (material slots on the imported car meshes -> instances in {})".format(CAR_DIR))
    missing = 0
    for car in cars:
        log("car {} ({}): {} mesh slot(s)".format(car.id, car.name, len(car.mesh_slots)))
        for slot in sorted(car.mesh_slots):
            mi = slot_mi_name(slot)
            car_mi = car_slot_mi_name(car.name, slot)
            has_mi = EAL.does_asset_exist(asset_path(mi))
            has_car_mi = EAL.does_asset_exist(asset_path(car_mi))
            meshes = sorted(set(car.mesh_slots[slot]))
            log("  {:<18} {:<20} {:<24} {:<4} {:<28} {:<4} on {}".format(
                slot, plan.get(slot, ("?",))[0], mi, "OK" if has_mi else "MISS", car_mi,
                "OK" if has_car_mi else "MISS", ", ".join(meshes)))
            if not has_mi:
                missing += 1
                error("car {}: slot {} has no {}".format(car.id, slot, asset_path(mi)))
        extra = sorted(set(car.slots()) - set(car.mesh_slots))
        if extra:
            log("  car.json slots not on any imported mesh: {}".format(", ".join(extra)))
    log("coverage: {} slot(s) without an instance".format(missing))


# ----------------------------------------------------------------------------------------- main

def bind_mesh_slots():
    """Point every imported car mesh slot at its MI (per-car first, then generic), so the meshes load cleanly and look
    right even before C++ applies its runtime MIDs. Re-run after every re-import."""
    reg = unreal.AssetRegistryHelpers.get_asset_registry()
    for a in reg.get_assets_by_path("/Game/NeonApex/Imported/cars", recursive=True):
        if str(a.asset_class_path.asset_name) != "StaticMesh":
            continue
        mesh = a.get_asset()
        car = str(a.package_path).rstrip("/").split("/")[-1]
        car_cap = "".join(w.capitalize() for w in re.split(r"[^A-Za-z0-9]+", car) if w)
        mats = mesh.get_editor_property("static_materials")
        changed = 0
        for sm in mats:
            slot = str(sm.material_slot_name)
            base = slot[2:] if slot.startswith("M_") else slot
            for path in ("{}/MI_Car_{}_{}".format(CAR_DIR, car_cap, base), "{}/MI_Car_{}".format(CAR_DIR, base)):
                if unreal.EditorAssetLibrary.does_asset_exist(path):
                    mi = unreal.load_asset(path)
                    if sm.material_interface != mi:
                        sm.material_interface = mi
                        changed += 1
                    break
        if changed:
            mesh.set_editor_property("static_materials", mats)
            unreal.EditorAssetLibrary.save_loaded_asset(mesh)
            log("bound {} slot(s) on {}".format(changed, mesh.get_name()))


def main():
    del ERRORS[:]
    del WARNINGS[:]
    _WARNED_ONCE.clear()
    MASTER_PARAMS.clear()
    log("NITRO RIFT car materials starting (engine {})".format(unreal.SystemLibrary.get_engine_version()))
    if not EAL.does_directory_exist(CAR_DIR):
        EAL.make_directory(CAR_DIR)

    import apex_headlight_profile   # the beam texture of ApexVehicleFXComponent's headlights
    if apex_headlight_profile.main():
        error("headlight beam profile was not imported")

    cars, _doc = load_cars()
    for car in cars:
        try:
            n = scan_car_meshes(car)
            log("car {}: {} mesh(es), slots: {}".format(car.id, n, ", ".join(sorted(car.mesh_slots)) or "-"))
        except Exception as exc:  # noqa: BLE001
            error("scanning meshes of {}: {}\n{}".format(car.id, exc, traceback.format_exc()))

    plan = plan_slots(cars)
    refs = master_texture_refs(cars, plan)
    resolve_engine_fallbacks(refs)

    masters = {}
    built = 0
    for name, builder in MASTERS:
        if build_material(name, builder, refs[name]):
            built += 1
        path = asset_path(name)
        if EAL.does_asset_exist(path):
            masters[name] = EAL.load_asset(path)
    log("masters: {}/{} built cleanly".format(built, len(MASTERS)))

    instances = instance_plan(cars, plan)
    made = 0
    for name, master, ps in instances:
        try:
            guard_textures(ps, master, refs)
            if build_instance(name, master, ps, masters):
                made += 1
        except Exception as exc:  # noqa: BLE001
            error("instance {}: {}\n{}".format(name, exc, traceback.format_exc()))
    log("instances: {}/{} built cleanly".format(made, len(instances)))

    log("slot -> instance names (game code: /Game/NeonApex/Materials/Car/MI_Car_<Car>_<Slot>, then MI_Car_<Slot>):")
    for slot, (master, ref) in sorted(plan.items()):
        log("  {:<18} -> {:<24} ({}; values from {})".format(slot, slot_mi_name(slot), master,
                                                              ref.id if ref else "master defaults"))

    bind_mesh_slots()
    coverage_report(cars, plan)

    for w in WARNINGS:
        unreal.log_warning("{} warning: {}".format(PREFIX, w))
    if ERRORS:
        for e in ERRORS:
            unreal.log_error("{} error: {}".format(PREFIX, e.splitlines()[0]))
        unreal.log_error("APEX_CAR_MATERIALS: FAILED ({} errors)".format(len(ERRORS)))
    else:
        unreal.log("APEX_CAR_MATERIALS: OK ({} warnings)".format(len(WARNINGS)))
    return len(ERRORS)


def plan_main():
    """Plain python3: print what main() would create, from the same car data."""
    cars, _doc = load_cars()
    for car in cars:
        for slot in car.cj.get("material_slots") or []:
            car.mesh_slots.setdefault(slot, []).append("(car.json)")
    plan = plan_slots(cars)
    refs = master_texture_refs(cars, plan)
    print("masters ({}): {}".format(CAR_DIR, ", ".join(n for n, _ in MASTERS)))
    for name in TEXTURED_MASTERS:
        r = refs[name]
        print("  {} default textures: BC={} N={} ORM={}".format(name, r.get("bc_path"), r.get("n_path"),
                                                               r.get("orm_path")))
    print("  M_Apex_CarPaint flake: {}".format(refs["M_Apex_CarPaint"].get("flake_path")))
    print("slots:")
    for slot, (master, ref) in sorted(plan.items()):
        print("  {:<18} -> {:<24} {:<20} values from {}".format(slot, slot_mi_name(slot), master,
                                                                ref.id if ref else "master defaults"))
    instances = instance_plan(cars, plan)
    print("instances ({}):".format(len(instances)))
    for name, master, ps in instances:
        print("  {} ({})".format(name, master))
        for k, v in sorted(ps.scalars.items()):
            print("      {} = {:.4g}".format(k, v))
        for k, v in sorted(ps.vectors.items()):
            print("      {} = ({})".format(k, ", ".join("{:.4f}".format(c) for c in v)))
        for k, v in sorted(ps.textures.items()):
            print("      {} = {}".format(k, v))
    print("APEX_CAR_MATERIALS plan: {} errors, {} warnings".format(len(ERRORS), len(WARNINGS)))
    return len(ERRORS)


# Unreal's -script runner executes the file as __main__; never run on a plain "import apex_car_materials".
if __name__ != "apex_car_materials":
    if unreal is None:
        raise SystemExit(1 if plan_main() else 0)
    if main():
        raise RuntimeError("apex_car_materials failed with {} errors".format(len(ERRORS)))
