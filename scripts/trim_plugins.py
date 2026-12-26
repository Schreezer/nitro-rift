#!/usr/bin/env python3
"""Leave out the engine plugins the game does not use. For a release build, in a throwaway clone: it rewrites the .uproject.

    python3 scripts/trim_plugins.py Game/NeonApex.uproject

Unreal builds about 190 plugins by default, and this project also switches on editor tools (PerfToolset and friends). One of those
links a module from the engine's Developer folder into the game. Epic's license (UE 5.9 EULA, sections 7 and 20) asks for a release
form before such a build is shared, so public downloads are built without them.
"""
import json, sys

KEEP = [
    "EnhancedInput", "ProceduralMeshComponent", "Niagara",   # used by the game
    "TextureFormatOodle", "PlatformCrypto", "ACLPlugin",     # cooking: textures, pak files, default animation codec
]
# The editor that cooks needs Cascade (it holds two settings the renderer looks up: the cook fails without them). The game does not,
# and through Takes it would link NamingTokens, from the engine's Plugins/Developer folder.
EDITOR_ONLY = ["Cascade"]
path = sys.argv[1]
with open(path, encoding="utf-8-sig") as f:
    project = json.load(f)
project["DisableEnginePluginsByDefault"] = True
project["Plugins"] = [{"Name": n, "Enabled": True} for n in KEEP]
project["Plugins"] += [{"Name": n, "Enabled": True, "TargetAllowList": ["Editor"]} for n in EDITOR_ONLY]
with open(path, "w", encoding="utf-8") as f:
    json.dump(project, f, indent="\t")
print("plugins kept:", ", ".join(KEEP), "| editor only:", ", ".join(EDITOR_ONLY))
