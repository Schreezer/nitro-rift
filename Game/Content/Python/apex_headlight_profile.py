"""NITRO RIFT headlight beam: writes an IES light profile and imports it as /Game/NeonApex/Materials/Car/T_HeadlightBeam.

Used by the one spot light of every car (ApexVehicleFXComponent.cpp). A plain cone lands on a wall as a clean white disc; this
is a dipped beam: two hot spots just under a cut-off line, a wide uneven spread, soft foreground light and a little spill above.
Plain python3 writes only Game/SourceArt/Light/headlight_beam.ies; inside Unreal it is imported too.
"""

import math
import os

try:
    import unreal
except ImportError:
    unreal = None

HERE = os.path.dirname(os.path.abspath(__file__))
IES = os.path.normpath(os.path.join(HERE, "..", "..", "SourceArt", "Light", "headlight_beam.ies"))
FOLDER, NAME = "/Game/NeonApex/Materials/Car", "T_HeadlightBeam"


def smooth(a, b, x):
    t = min(max((x - a) / (b - a), 0.0), 1.0)
    return t * t * (3.0 - 2.0 * t)


def beam(x, y):
    """Relative candela at x degrees to the right and y degrees up from the lamp's axis."""
    # The cut-off is level on the left and climbs to the right, as on a car for right-hand traffic.
    cut = -0.3 + 0.22 * min(max(x, 0.0), 9.0) * (1.0 - smooth(16.0, 30.0, x))
    under = 1.0 - smooth(cut - 1.1, cut + 0.7, y)
    hot = sum(math.exp(-((x - c) / 6.5) ** 2 - ((y + 1.9) / 2.3) ** 2) for c in (-4.0, 4.5))
    wide = 0.42 * math.exp(-(abs(x) / 25.0) ** 2.4 - ((y + 3.5) / 5.5) ** 2)
    wide *= 1.0 + 0.16 * math.sin(x * 0.52 + 0.6) + 0.10 * math.sin(x * 1.13 + 2.1)     # reflector facets
    near = 0.13 * math.exp(-(abs(x) / 34.0) ** 2 - ((y + 12.0) / 12.0) ** 2) * (1.0 + 0.12 * math.sin(x * 0.31))
    spill = 0.03 * math.exp(-(x / 26.0) ** 2 - (y / 16.0) ** 2)
    return (hot + wide + near) * under + spill


def write_ies():
    vertical = [i * 0.5 for i in range(0, 41)] + [20.0 + 2.0 * i for i in range(1, 31)] + [90.0]
    horizontal = [i * 5.0 for i in range(0, 73)]
    rows = []
    for h in horizontal:
        a = math.radians(h % 360.0)
        # IESLightProfiles.ush, for a spot light: 0 = right, 90 = down, 180 = left, 270 = up.
        rows.append([0.0 if v >= 85.0 else beam(v * math.cos(a), -v * math.sin(a)) for v in vertical])
    peak = max(max(r) for r in rows)
    lines = ["IESNA:LM-63-2002", "[TEST] NITRO RIFT dipped beam", "[MANUFAC] original", "TILT=NONE",
             "1 1000 1 {} {} 1 2 0.1 0.1 0".format(len(vertical), len(horizontal)), "1 1 30"]

    def wrap(values, fmt):
        for i in range(0, len(values), 10):
            lines.append(" ".join(fmt.format(v) for v in values[i:i + 10]))

    wrap(vertical, "{:.1f}")
    wrap(horizontal, "{:.1f}")
    for r in rows:
        wrap([1000.0 * v / peak for v in r], "{:.2f}")
    if not os.path.isdir(os.path.dirname(IES)):
        os.makedirs(os.path.dirname(IES))
    with open(IES, "w") as f:
        f.write("\n".join(lines) + "\n")
    return peak


def main():
    write_ies()
    if unreal is None:
        print("wrote", IES)
        return 0
    task = unreal.AssetImportTask()
    task.filename = IES
    task.destination_path = FOLDER
    task.destination_name = NAME
    task.automated = task.replace_existing = task.save = True
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    asset = unreal.EditorAssetLibrary.load_asset("{0}/{1}".format(FOLDER, NAME))
    if not isinstance(asset, unreal.TextureLightProfile):
        unreal.log_error("[apex_headlight_profile] import failed: {}".format(asset))
        return 1
    unreal.EditorAssetLibrary.save_loaded_asset(asset)
    unreal.log("[apex_headlight_profile] OK {}".format(asset.get_path_name()))
    return 0


if __name__ != "apex_headlight_profile":
    if main():
        raise RuntimeError("apex_headlight_profile failed")
