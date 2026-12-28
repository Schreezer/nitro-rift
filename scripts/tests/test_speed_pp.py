"""Check both SpeedFX shader paths and the saved UE material without loading Unreal."""
import ast
from pathlib import Path
import subprocess
import unittest


CONTENT = Path(__file__).resolve().parents[2] / "Game/Content"


def speed_hlsl():
    # Importing apex_setup requires the editor and may rebuild project content.
    tree = ast.parse((CONTENT / "Python/apex_setup.py").read_text(encoding="utf-8"))
    return next(ast.literal_eval(node.value) for node in tree.body
                if isinstance(node, ast.Assign) and any(
                    isinstance(t, ast.Name) and t.id == "SPEED_HLSL" for t in node.targets))


def shader(mobile):
    # Only preprocess the custom expression. The Metal cook checks actual UE overloads.
    result = subprocess.run(
        ["c++", "-E", "-x", "c++", "-P", f"-DSHADING_PATH_MOBILE={int(mobile)}", "-"],
        input=speed_hlsl(), text=True, capture_output=True, check=True)
    return "".join(result.stdout.split())


class SpeedPassTests(unittest.TestCase):
    def test_mobile_passes_pixel_parameters(self):
        self.assertIn("SceneTextureLookup(Parameters,ViewportUVToSceneTextureUV(UV-pull*k,14),14,true)", shader(True))

    def test_desktop_lookup_and_effect_are_preserved(self):
        desktop = shader(False)
        self.assertIn("SceneTextureLookup(ViewportUVToSceneTextureUV(UV-pull*k,14),14,true)", desktop)
        self.assertEqual(desktop.count("SceneTextureLookup("), 1)
        self.assertEqual(shader(True).replace("SceneTextureLookup(Parameters,", "SceneTextureLookup("), desktop)

    def test_saved_material_contains_current_expression(self):
        asset = CONTENT / "NeonApex/Materials/M_Apex_SpeedPP.uasset"
        # The UE 5.9 editor asset serializes this ASCII Custom node as an FString.
        self.assertEqual(asset.read_bytes().count(speed_hlsl().encode("ascii")), 1,
                         "Regenerate M_Apex_SpeedPP with the current generator in Unreal Editor")


if __name__ == "__main__":
    unittest.main()
