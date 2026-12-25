"""Number plates of the civilian cars: textures/T_Traffic_Plates.png (4 x 8 plates, 46 x 10.4 cm each) and plates.json, where on each
vehicle's sheet its two plates are. M_Apex_Traffic lays one of the 32 over the painted one, so two cars of a kind never share a number.

  python3.14 paint_plates.py
"""
import json, os, random
import numpy as np
from PIL import Image, ImageDraw
import paint_cars as PC
import traffic_spec as TS
COLS, ROWS, W, H, Q = 4, 8, 256, 64, 4
rnd = random.Random(90)
LET = "ABCDEFGHJKLMNPRSTVWXYZ"
seen = set()


def number():
    while True:
        a, b = rnd.choice(LET) + rnd.choice(LET) + rnd.choice(LET), "%03d" % rnd.randint(100, 989)
        s = rnd.choice(("%d %s %s" % (rnd.randint(1, 9), a, b), "%s %04d %s" % (a[0], rnd.randint(1000, 9899), a[1:]), "%s %s %s" % (a[:2], rnd.randint(10, 98), b)))
        if s not in seen:
            seen.add(s)
            return s


def to8(c):
    return tuple(int(round(255 * (1.055 * x ** (1 / 2.4) - 0.055 if x > 0.0031308 else 12.92 * x))) for x in c)


img = Image.new("RGB", (COLS * W * Q, ROWS * H * Q), to8((0.60, 0.61, 0.60)))
d = ImageDraw.Draw(img)
f = PC.font(H * Q * 0.62)
for i in range(COLS * ROWS):
    x0, y0 = (i % COLS) * W * Q, (i // COLS) * H * Q
    d.rounded_rectangle((x0 + 3 * Q, y0 + 4 * Q, x0 + (W - 3) * Q, y0 + (H - 4) * Q), 5 * Q, outline=to8((0.02, 0.05, 0.12)), width=int(1.6 * Q))
    s = number()
    b = d.textbbox((0, 0), s, font=f, anchor="mm")
    k = min(1.0, 0.86 * W * Q / (b[2] - b[0]))
    t = Image.new("L", (b[2] - b[0] + 8, b[3] - b[1] + 8), 0)
    ImageDraw.Draw(t).text((4 - b[0], 4 - b[1]), s, font=f, fill=255, anchor="mm")
    t = t.resize((int(t.width * k), t.height), Image.LANCZOS)
    img.paste(to8((0.015, 0.03, 0.07)), (int(x0 + W * Q / 2 - t.width / 2), int(y0 + H * Q / 2 - t.height / 2)), t)
img.resize((COLS * W, ROWS * H), Image.BOX).save(os.path.join(PC.OUT, "T_Traffic_Plates.png"))

# (view, middle across, middle up) as in the plate() calls of paint_cars.py
AT = {"Sedan": (("front", 0, 36), ("rear", 0, 52)), "Hatchback": (("front", 0, 36), ("rear", 0, 62)), "Taxi": (("front", 0, 36), ("rear", 0, 52)),
      "Police": (("front", 0, 36), ("rear", 0, 52)), "Van": (("front", 0, 46), ("rear", -44, 74)), "BoxTruck": (("front", 0, 58), (None, 0, 60)),
      "Bus": (("front", 0, 78), ("rear", 0, 136))}
out = {}
for name, at in AT.items():
    V = TS.VEH[name]
    out[name] = []
    for view, h, v in at:
        if view is None:
            view = next(k for k, q in V.views.items() if q.haxis == 1 and q.hsign < 0)
        q = V.views[view]
        x, y = q.px(h, v)
        out[name].append([round(x / TS.ATLAS, 6), round(y / TS.ATLAS, 6), round(q.scale / TS.ATLAS, 8)])
        print(name, view, out[name][-1])
json.dump(out, open(os.path.join(PC.HERE, "plates.json"), "w"), indent=1)
