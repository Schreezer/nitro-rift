"""The two tall light boxes of the signage kit carried invented letters nobody could read. Same atlas, same boxes, real words.

  python3 Game/SourceArt/HarborSigns/build_lightbox.py      (needs ImageMagick; OFL fonts from assets-src/third_party)
Writes T_City_SignLightbox_BC.png / _E.png next to this file.
"""
import os, subprocess
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
FONTS = os.path.join(ROOT, "assets-src", "third_party", "fonts")
KIT = os.path.join(ROOT, "assets-src", "environment", "signage", "textures")
CELLS = ((0, "SAUNA", "bungee/Bungee-Regular.ttf", "#C81464", "#5A0A5A"), (256, "PIZZA", "righteous/Righteous-Regular.ttf", "#00808A", "#003C64"))


def cell(word, font, top, bot, dim):
    w, h, n = 256, 1024, len(word)
    step = (h - 120.0) / n
    a = ["magick", "-size", "%dx%d" % (w, h), "gradient:%s-%s" % (top, bot), "-fill", "none", "-stroke", "#F4F8FF", "-strokewidth", "9",
         "-draw", "roundrectangle 14,14 %d,%d 22,22" % (w - 15, h - 15), "-stroke", "none", "-fill", "#FFFFFF", "-gravity", "center",
         "-font", os.path.join(FONTS, font), "-pointsize", "%d" % (step * 0.98)]
    for i, ch in enumerate(word):
        a += ["-annotate", "+0%+d" % round(60 + step * (i + 0.5) - h / 2), ch]
    return a + ["-evaluate", "multiply", str(dim)]


for kind, dim in (("BC", 0.55), ("E", 1.0)):
    out = os.path.join(HERE, "T_City_SignLightbox_%s.png" % kind)
    cmd = ["magick", os.path.join(KIT, "T_SignLightbox_%s.png" % kind)]
    for i, (x, word, font, top, bot) in enumerate(CELLS):
        tmp = os.path.join(HERE, ".cell%d.png" % i)
        subprocess.run(cell(word, font, top, bot, dim) + [tmp], check=True)
        cmd += [tmp, "-geometry", "+%d+1024" % x, "-composite"]
    subprocess.run(cmd + ["-depth", "8", out], check=True)
for i in range(len(CELLS)):
    os.remove(os.path.join(HERE, ".cell%d.png" % i))
