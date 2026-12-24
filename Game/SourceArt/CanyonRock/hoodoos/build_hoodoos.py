"""Rebuilds the six hoodoos with the shapes of this folder (kit generator: assets-src/environment/canyon/formations/src, read only).

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/CanyonRock/hoodoos/build_hoodoos.py [-- Name...]

Output: $CANYON_ROCK_OUT/hoodoos (default /Volumes/Codex Storage/Build Scratch/nitro-canyonrock/hoodoos); copy the FBX files (not
_LODGroup) to ../meshes, where apex_import_assets.py finds them.
"""
import sys
sys.dont_write_bytecode = True
import os
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
SRC = os.path.join(ROOT, "assets-src", "environment", "canyon", "formations", "src")
OUT = os.path.join(os.environ.get("CANYON_ROCK_OUT", "/Volumes/Codex Storage/Build Scratch/nitro-canyonrock"), "hoodoos")
sys.path[:0] = [HERE, SRC, os.path.join(ROOT, "assets-src", "environment", "canyon", "materials", "src")]
import shapes_hoodoo as SH      # this folder's, before build_formations puts the kit's folder first
import geo as G
G.MESH_DIR = OUT
G.WORK = os.path.join(OUT, "work")
os.makedirs(G.WORK, exist_ok=True)
ARGV, sys.argv = sys.argv, ["blender", "--", "nothing"]      # build_formations builds on import; give it nothing to do
import build_formations as B
sys.argv = ARGV
B.SH = SH
B.REPORT = os.path.join(G.WORK, "build_report.json")
assert SH.__file__.startswith(HERE)
args = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
for name, spec in SH.HOODOOS.items():
    if not args or any(a in name for a in args):
        rep = {}
        B.build_hoodoo(name, spec, rep)
print("HOODOOS DONE", OUT)
