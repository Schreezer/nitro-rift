"""Offline checks for car art, material assignments and the serialized UE graph."""
import hashlib
import json
from pathlib import Path
import sys
import unittest

from PIL import Image

HERE = Path(__file__).resolve().parent
CONTENT = HERE.parents[1] / "Content"
CAR = CONTENT / "NeonApex" / "Materials" / "Car"
sys.path.insert(0, str(CONTENT / "Python"))
import apex_car_materials as materials
from coachwork import DESIGNS, coverage


class CoachworkTests(unittest.TestCase):
    def test_packed_art(self):
        cells = json.loads((HERE / "cells.json").read_text())
        self.assertEqual(set(cells), set(DESIGNS))
        self.assertEqual(sorted(cells.values()), list(range(len(cells))))
        with Image.open(HERE / "T_CarGaps.png") as atlas:
            self.assertEqual(atlas.mode, "RGBA")
            self.assertEqual(atlas.size, (2048, 1024))
            alpha = atlas.getchannel("A")
            self.assertEqual(alpha.tobytes(), coverage(atlas.size, cells).tobytes())
            for name, index in cells.items():
                x, y = index % 3 * 592, index // 3 * 256
                self.assertLessEqual(y + 256, atlas.height)
                tile = alpha.crop((x, y, x + 592, y + 256))
                self.assertGreater(tile.getextrema()[1], 128, name)
                self.assertEqual(tile.crop((0, 254, 592, 256)).getextrema(), (128, 128), name)

    def test_material_routing(self):
        cars, _ = materials.load_cars()
        self.assertEqual({c.id for c in cars}, set(DESIGNS))
        for car in cars:
            self.assertEqual(car.cj, materials.load_staged_car_json(car.id))
            for variant in car.cj["paint_variants"]:
                for slot in car.slots():
                    if materials.SLOT_MASTERS.get(slot) != "M_Apex_CarPaint":
                        continue
                    ps = materials.paint_params(car, slot, car.materials[slot], variant)
                    index = materials.gap_cells()[car.id]
                    x, y, mode = ps.vectors["GapCell"]
                    self.assertEqual((x, y), (index % 3 * 592, index // 3 * 256))
                    self.assertEqual(mode, 2 if slot == "M_Paint" else 1)
                    if slot == "M_Paint":
                        self.assertEqual(ps.vectors["AccentColor"], materials.hex_rgb(variant["accent_hex"]))

    def test_saved_art_matches_generator(self):
        # UE 5.9 saves the custom expression as an FString and the import MD5 as a registry tag.
        paint = (CAR / "M_Apex_CarPaint.uasset").read_bytes()
        self.assertIn(materials.GAP_HLSL.encode("ascii"), paint)
        self.assertIn(materials.COACHWORK_HLSL.encode("ascii"), paint)
        self.assertEqual(materials.GAP_HLSL.count("Tex.SampleLevel("), 1)
        texture = (CAR / "T_CarGaps.uasset").read_bytes()
        checksum = hashlib.md5((HERE / "T_CarGaps.png").read_bytes()).hexdigest()
        self.assertIn(checksum.encode("ascii"), texture.lower())
        self.assertIn(b"TC_VectorDisplacementmap", texture)
        self.assertIn(b"TMGS_NoMipmaps", texture)


if __name__ == "__main__":
    unittest.main()
