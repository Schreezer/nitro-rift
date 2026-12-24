"""Blade-sign words for the shopfronts: 32 vertical neon words, 8 x 4 cells of 128 x 512 (T_City_BladeWords_E.png, 1024 x 2048).

  python3 Game/SourceArt/HarborShops/build_words.py        (needs ImageMagick; fonts are the OFL ones in assets-src/third_party)
Also packs the rooms of build_rooms.py into T_City_ShopRooms_E.png.
"""
import os, subprocess, tempfile, glob
HERE = os.path.dirname(os.path.abspath(__file__))
FONTS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "assets-src", "third_party", "fonts"))
F = {"b": "bungee/Bungee-Regular.ttf", "r": "righteous/Righteous-Regular.ttf", "c": "chakrapetch/ChakraPetch-Bold.ttf",
     "k": "kanit/Kanit-BlackItalic.ttf", "m": "monoton/Monoton-Regular.ttf"}
PINK, CYAN, VIOLET, AMBER, BLUE, WHITE, WARM, RED, GREEN = "#FF4FDB", "#4FEAFF", "#9A6BFF", "#FFB52E", "#5CB0FF", "#EAF4FF", "#FFD39A", "#FF4A55", "#4DFFA0"
WORDS = [("HOTEL", "b", PINK, CYAN), ("DELI", "r", GREEN, WARM), ("RECORDS", "c", VIOLET, PINK), ("OPEN24", "c", WHITE, PINK),
         ("LAUNDRY", "r", CYAN, WHITE), ("BOOKS", "b", WARM, VIOLET), ("RAMEN", "k", RED, AMBER), ("TOOLS", "c", AMBER, RED),
         ("DENTAL", "r", WHITE, CYAN), ("KARAOKE", "k", PINK, VIOLET), ("BAKERY", "r", WARM, AMBER), ("FLOWERS", "r", PINK, GREEN),
         ("TEA", "m", GREEN, WARM), ("PAWN", "b", AMBER, RED), ("GARAGE", "c", BLUE, AMBER), ("BAR", "m", VIOLET, AMBER),
         ("OPTICS", "c", CYAN, BLUE), ("SUSHI", "b", RED, WHITE), ("TAILOR", "r", WARM, BLUE), ("PIZZA", "k", AMBER, GREEN),
         ("BATHS", "r", BLUE, WHITE), ("VINYL", "m", PINK, CYAN), ("CAFE", "b", WARM, PINK), ("REPAIR", "c", AMBER, CYAN),
         ("CLINIC", "c", GREEN, WHITE), ("GRILL", "k", RED, AMBER), ("CINEMA", "b", VIOLET, RED), ("NOODLE", "c", AMBER, PINK),
         ("ARCADE", "b", CYAN, VIOLET), ("DINER", "r", AMBER, CYAN), ("KITES", "r", BLUE, PINK), ("CURRY", "k", AMBER, RED)]
CW, CH, SS = 128, 512, 2


def cell(word, font, col, frame, out):
    w, h = CW * SS, CH * SS
    n = len(word)
    top, bot = 26 * SS, 26 * SS
    step = (h - top - bot) / n
    pt = min(step * 1.02, w * 0.62) if font != "m" else min(step * 0.92, w * 0.56)
    draw = []
    for i, ch in enumerate(word):
        y = top + step * (i + 0.5) - h / 2
        draw += ["-annotate", "+0%+d" % round(y), ch]
    base = ["magick", "-size", "%dx%d" % (w, h), "xc:black", "-gravity", "center", "-font", os.path.join(FONTS, F[font]), "-pointsize", "%d" % round(pt)]
    box = ["-fill", "none", "-stroke", frame, "-strokewidth", str(3 * SS), "-draw", "roundrectangle %d,%d %d,%d 8,8" % (6 * SS, 6 * SS, w - 6 * SS, h - 6 * SS)]
    text = ["-stroke", "none", "-fill", col] + draw
    subprocess.run(base + box + text + ["(", "+clone", "-blur", "0x%d" % (9 * SS), "-evaluate", "multiply", "0.75", ")", "-compose", "screen", "-composite",
                                        "-resize", "%dx%d!" % (CW, CH), "-depth", "8", out], check=True)


with tempfile.TemporaryDirectory() as t:
    cells = []
    for i, spec in enumerate(WORDS):
        cells.append(os.path.join(t, "w%02d.png" % i))
        cell(*spec, cells[-1])
    subprocess.run(["magick", "montage", *cells, "-tile", "8x4", "-geometry", "+0+0", "-background", "black", "-depth", "8", "-define", "png:color-type=2",
                    os.path.join(HERE, "T_City_BladeWords_E.png")], check=True)
rooms = sorted(glob.glob(os.path.join(os.environ.get("SHOP_ROOMS_TMP", "/Volumes/Codex Storage/Build Scratch/nitro-shoprooms"), "room_*.png")))
if len(rooms) == 16:
    subprocess.run(["magick", "montage", *rooms, "-tile", "4x4", "-geometry", "+0+0", "-depth", "8", "-define", "png:color-type=2",
                    os.path.join(HERE, "T_City_ShopRooms_E.png")], check=True)
print("words done; rooms", len(rooms))
