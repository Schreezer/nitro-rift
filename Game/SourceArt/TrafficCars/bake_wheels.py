"""Spinning art of the traffic wheels: scripts/bake_wheel_spin.py on the wheels of build_cars.py, into SourceArt/WheelSpin.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python bake_wheels.py
"""
import glob, json, os, sys
sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
tool = os.path.abspath(os.path.join(HERE, "..", "..", "..", "scripts", "bake_wheel_spin.py"))
src = open(tool).read()
assert src.rstrip().endswith("main()")
g = {"__file__": tool, "__name__": "bake_wheel_spin"}
exec(compile(src.rstrip()[:-len("main()")], tool, "exec"), g)
path = os.path.join(g["OUT"], "wheel_spin.json")
doc = json.load(open(path))
for f in sorted(glob.glob(os.path.join(HERE, "meshes", "SM_Traffic_*_Wheel.fbx"))):
    name = os.path.basename(f)[3:-4]
    doc["wheels"][name] = g["bake"](name, f, None, 14)
with open(path, "w") as fh:
    json.dump(doc, fh, indent=1, sort_keys=True)
