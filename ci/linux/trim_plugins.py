#!/usr/bin/env python3
"""Leave out the engine plugins this game does not use (build machine only; the committed .uproject is not changed).

Unreal builds about 190 plugins by default, far more than a 4-core machine can compile in a 6-hour job. The game's assets and
C++ use only the ones below; Unreal adds whatever those depend on by itself. Gamepads are built into Unreal on Linux (SDL).
"""
import json, sys

KEEP = [
    "EnhancedInput", "ProceduralMeshComponent", "Niagara",   # used by the game
    "LinuxDeviceProfileSelector",
    "PlatformCrypto", "ACLPlugin",                           # pak files, default animation codec
]
# Only for the editor that cooks. They come with code from the engine's Developer folders, which must not be in the game
# (Unreal's licence, section 7). Cascade: the renderer settings name two of its console variables, and a cook fails without them.
EDITOR_ONLY = ["TextureFormatOodle", "Cascade"]
path = sys.argv[1]
with open(path, encoding="utf-8-sig") as f:
    project = json.load(f)
project["DisableEnginePluginsByDefault"] = True
project["Plugins"] = [{"Name": n, "Enabled": True} for n in KEEP]
project["Plugins"] += [{"Name": n, "Enabled": True, "TargetAllowList": ["Editor"]} for n in EDITOR_ONLY]
with open(path, "w", encoding="utf-8") as f:
    json.dump(project, f, indent="\t")
print("plugins kept:", ", ".join(KEEP), "| editor only:", ", ".join(EDITOR_ONLY))
