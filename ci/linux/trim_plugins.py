#!/usr/bin/env python3
"""Leave out the engine plugins this game does not use (build machine only; the committed .uproject is not changed).

Unreal builds about 190 plugins by default, far more than a 4-core machine can compile in a 6-hour job. The game's assets and
C++ use only the ones below; Unreal adds whatever those depend on by itself. Gamepads are built into Unreal on Linux (SDL).
"""
import json, sys

KEEP = [
    "EnhancedInput", "ProceduralMeshComponent", "Niagara",   # used by the game
    "LinuxDeviceProfileSelector",
    "Cascade",   # not used, but the engine's renderer settings name two of its console variables and the cook fails without them
    "TextureFormatOodle", "PlatformCrypto", "ACLPlugin",     # cooking: textures, pak files, default animation codec
]
path = sys.argv[1]
with open(path, encoding="utf-8-sig") as f:
    project = json.load(f)
project["DisableEnginePluginsByDefault"] = True
project["Plugins"] = [{"Name": n, "Enabled": True} for n in KEEP]
with open(path, "w", encoding="utf-8") as f:
    json.dump(project, f, indent="\t")
print("plugins kept:", ", ".join(KEEP))
