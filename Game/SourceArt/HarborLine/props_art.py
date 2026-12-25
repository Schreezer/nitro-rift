"""T_City_PropArt.png (2048 x 2048) and props_art.json: every print on the props of Neon Harbor. Invented names only.

  /opt/homebrew/opt/python@3.14/bin/python3.14 Game/SourceArt/HarborLine/props_art.py        (Pillow, numpy; OFL fonts of assets-src/third_party)

rgb = print, alpha = how much the mesh's own paint tints it (1 = takes the paint, 0 = printed colour as it is).
"""
import json, math, os, random
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter
HERE = os.path.dirname(os.path.abspath(__file__))
F = os.path.join(HERE, "..", "..", "..", "assets-src", "third_party", "fonts")
S = 2048
img = Image.new("RGBA", (S, S), (255, 255, 255, 255))
REG = {"_size": S}
rng = random.Random(5)
nrng = np.random.default_rng(5)


def font(name, size):
    p = {"kanit": "kanit/Kanit-BlackItalic.ttf", "kanitb": "kanit/Kanit-BoldItalic.ttf", "chakra": "chakrapetch/ChakraPetch-Bold.ttf", "chakrai": "chakrapetch/ChakraPetch-BoldItalic.ttf",
         "chakram": "chakrapetch/ChakraPetch-SemiBold.ttf", "bungee": "bungee/Bungee-Regular.ttf", "righteous": "righteous/Righteous-Regular.ttf", "pacifico": "pacifico/Pacifico-Regular.ttf"}[name]
    return ImageFont.truetype(os.path.join(F, p), size)


def fit(d, box, text, fnt, fill, frac=0.8, anchor="mm"):
    """Lettering as large as the box allows."""
    x, y, w, h = box
    s = 8
    while True:
        f = font(fnt, s + 2)
        b = d.textbbox((0, 0), text, font=f, anchor="mm")
        if b[2] - b[0] > w * .96 or b[3] - b[1] > h * frac:
            break
        s += 2
    f = font(fnt, s)
    b = d.textbbox((0, 0), text, font=f, anchor="mm")
    d.text((x + w / 2 - (b[0] + b[2]) / 2, y + h / 2 - (b[1] + b[3]) / 2), text, font=f, fill=fill, anchor="mm")
    return s


def region(name, x, y, w, h, im):
    im = im.convert("RGBA")
    if im.size != (w, h):                      # colour and alpha on their own: Pillow blacks out what alpha hides
        r, g, b, a = im.split()
        im = Image.merge("RGBA", [q.resize((w, h), Image.LANCZOS) for q in (r, g, b, a)])
    img.paste(im, (x, y))
    REG[name] = [x, y, w, h]


def dirt(im, k=0.12, streak=0.10, seed=0):
    """Multiplies a little wear into the print: vertical runs and blotches."""
    r = np.random.default_rng(seed)
    a = np.asarray(im).astype(np.float32)
    h, w = a.shape[:2]
    n = Image.fromarray((r.random((max(2, h // 24), max(2, w // 24))) * 255).astype(np.uint8)).resize((w, h), Image.BICUBIC)
    n = np.asarray(n) / 255.0
    s = Image.fromarray((r.random((3, max(2, w // 9))) * 255).astype(np.uint8)).resize((w, h), Image.BICUBIC)
    s = np.clip(np.asarray(s) / 255.0 - 0.55, 0, 1) * 2
    m = 1 - k * n - streak * s
    a[..., :3] *= m[..., None]
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8), "RGBA")


# ---------------------------------------------------------------- container sides: 12.19 x 2.59 m, 1024 x 224
def corrugated(w, h, pitch):
    x = np.arange(w)
    p = (x % pitch) / pitch
    v = np.where(p < .34, 1.0, np.where(p < .50, .62, np.where(p < .84, .80, .98)))      # flat, slope in shade, valley, slope in light
    v = np.convolve(np.pad(v, 2, mode="wrap"), np.ones(3) / 3, "same")[2:-2]
    a = np.ones((h, w, 4), np.float32) * 255
    a[..., :3] *= v[None, :, None]
    a[:int(h * .055), :, :3] = 215
    a[-int(h * .075):, :, :3] = 170
    a[int(h * .055), :, :3] = 90
    a[-int(h * .075), :, :3] = 80
    for x0 in (0, w - int(w * .012)):
        a[:, x0:x0 + int(w * .012), :3] = 200
    return Image.fromarray(a.astype(np.uint8), "RGBA")


def side(name, sub, fnt, mark, light, seed):
    W, H = 2048, 448
    im = corrugated(W, H, 38)
    shade = np.asarray(im)[..., 0].astype(np.float32) / 255
    d = ImageDraw.Draw(im)
    ink = (242, 242, 236, 0) if light else (24, 26, 34, 0)
    layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    l = ImageDraw.Draw(layer)
    solid = ink[:3] + (255,)
    mark(l, 150, H // 2, 118, solid)
    s = fit(l, (330, 60, 1180, 250 if sub else 330), name, fnt, solid, .92)
    if sub:
        fit(l, (340, 316, 1100, 60), sub, "chakram", solid, .8)
    for i, t in enumerate(("%s %06d %d" % (name[:3].upper() + "U", rng.randrange(10 ** 6), rng.randrange(10)), "45G1", "MAX 30480 KG", "TARE 3870 KG")):
        l.text((1660, 60 + i * 36), t, font=font("chakra", 40 if i == 0 else 28), fill=solid)
    a = np.asarray(im).astype(np.float32).copy()
    q = np.asarray(layer).astype(np.float32)
    k = q[..., 3:] / 255
    wear = np.asarray(Image.fromarray((np.random.default_rng(seed).random((22, 100)) * 255).astype(np.uint8)).resize((W, H), Image.BICUBIC)) / 255.0
    k *= np.clip((wear - .02) * 9, 0, 1)[..., None]
    a[..., :3] = a[..., :3] * (1 - k) + q[..., :3] * shade[..., None] * k
    a[..., 3:] = 255 * (1 - k)
    out = dirt(Image.fromarray(a.astype(np.uint8), "RGBA"), .16, .10, seed)
    # rust runs from the top rail and dents
    b = np.asarray(out).astype(np.float32)
    r = np.random.default_rng(seed + 9)
    for _ in range(16):
        x, w, ln = int(r.integers(0, W - 24)), int(r.integers(4, 18)), int(r.integers(60, 340))
        y0 = int(H * .06) if r.random() < .7 else int(r.integers(40, 200))
        g = np.linspace(.55, 0, ln)[:, None] * np.hanning(w)[None, :]
        z = b[y0:y0 + ln, x:x + w]
        gg = g[:z.shape[0], :, None]
        z[..., :3] = z[..., :3] * (1 - gg) + np.array([92, 48, 26], np.float32) * gg
        z[..., 3:] *= 1 - gg
    return Image.fromarray(b.astype(np.uint8), "RGBA")


def m_wave(d, x, y, r, c):
    d.ellipse((x - r, y - r, x + r, y + r), outline=c, width=16)
    for k in (-34, 6, 46):
        pts = [(x + t, y + k + 16 * math.sin(t / 26)) for t in range(-84, 85, 6)]
        d.line(pts, fill=c, width=16, joint="curve")


def m_tri(d, x, y, r, c):
    for k in range(3):
        o = k * 44 - 44
        d.polygon([(x - r * .7 + o, y + r * .8), (x + o, y - r * .8), (x + r * .28 + o, y - r * .8), (x - r * .42 + o, y + r * .8)], fill=c)


def m_star(d, x, y, r, c):
    pts = []
    for k in range(16):
        q = r if k % 4 == 0 else (r * .62 if k % 4 == 2 else r * .34)
        pts.append((x + q * math.sin(k * math.pi / 8), y - q * math.cos(k * math.pi / 8)))
    d.polygon(pts, fill=c)


def m_block(d, x, y, r, c):
    for i, (u, v) in enumerate(((-1, -1), (0, -1), (-1, 0), (0, 0))):
        if i != 1:
            d.rectangle((x + u * r + 8, y + v * r + 8, x + (u + 1) * r - 8, y + (v + 1) * r - 8), fill=c)
    d.ellipse((x + 12, y - r + 8, x + r - 8, y - 12), fill=c)


SIDES = [("GRENTHAVIK", "OCEAN LINES", "kanit", m_wave, True), ("ULVMORRA", None, "bungee", m_tri, True),
         ("OKUMO", "SEA FREIGHT", "chakrai", m_star, False), ("XELVANTO", "LOGISTICS", "righteous", m_block, True)]
for i, (n, sub, f, m, lt) in enumerate(SIDES):
    region("side%d" % i, 0, i * 224, 1024, 224, side(n, sub, f, m, lt, 20 + i))

# door end 2.44 x 2.59 m, roof 12 x 2.44, plain side
im = Image.new("RGBA", (448, 448), (255, 255, 255, 255))
d = ImageDraw.Draw(im)
for k in range(2):
    x = 16 + k * 208
    d.rectangle((x, 26, x + 204, 424), fill=(225, 225, 225, 255), outline=(70, 70, 70, 255), width=5)
    for y in (90, 190, 290):
        d.rectangle((x + 8, y, x + 196, y + 46), fill=(190, 190, 190, 255))
        d.line((x + 8, y, x + 196, y), fill=(110, 110, 110, 255), width=4)
    for bx in (x + 52, x + 148):
        d.rectangle((bx - 5, 18, bx + 5, 430), fill=(205, 205, 205, 0))
        d.line((bx + 7, 18, bx + 7, 430), fill=(60, 60, 60, 255), width=4)
        for by in (60, 224, 396):
            d.rectangle((bx - 14, by - 7, bx + 14, by + 7), fill=(150, 150, 150, 0))
        d.rectangle((bx - 6, 236, bx + 44, 250), fill=(170, 170, 170, 0))
d.rectangle((250, 100, 408, 178), fill=(238, 238, 232, 0))
d.text((256, 104), "OKU 471902", font=font("chakra", 28), fill=(30, 30, 30, 0))
d.text((256, 138), "30480 KG", font=font("chakra", 26), fill=(30, 30, 30, 0))
region("door", 1024, 0, 224, 224, dirt(im, .15, .2, 3))
region("side_plain", 1024, 224, 512, 224, dirt(corrugated(1024, 448, 38), .2, .12, 4))
r = corrugated(1024, 256, 26)
region("roof", 1024, 448, 512, 128, dirt(r, .3, .1, 5))

# ---------------------------------------------------------------- printed strips (banners 8:1)
def strip(text, fnt, bg, fg, mark=None, w=1024, h=128):
    im = Image.new("RGBA", (w, h), (*bg, 0))
    d = ImageDraw.Draw(im)
    x0 = 0
    if mark:
        lay = Image.new("RGBA", (280, 280), (0, 0, 0, 0))
        mark(ImageDraw.Draw(lay), 140, 140, 112, (*fg, 255))
        lay = lay.resize((h - 20, h - 20), Image.LANCZOS)
        t = Image.new("RGBA", lay.size, (*fg, 0))
        im.paste(t, (24, 10), lay.split()[3])
        x0 = h
    d = ImageDraw.Draw(im)
    fit(d, (x0 + 16, 0, w - x0 - 32, h), text, fnt, (*fg, 0), .70)
    return dirt(im, .06, .04, len(text))


region("ban0", 0, 896, 1024, 128, strip("VOLTARA TYRES", "kanit", (214, 66, 30), (250, 246, 236), m_tri))
region("ban1", 0, 1024, 1024, 128, strip("QUORVANE CUP", "chakrai", (236, 234, 226), (22, 30, 74), m_star))
region("ban2", 0, 1152, 1024, 128, strip("NITRO RIFT  GRAND PRIX", "kanit", (18, 22, 32), (56, 214, 230)))
region("ban3", 0, 1280, 1024, 128, strip("CARGO CAT", "bungee", (240, 184, 30), (26, 24, 24), m_wave))

# ---------------------------------------------------------------- vending machines and kiosk fronts (glow), 1 : 2
def vending(body, accent, seed):
    r = random.Random(seed)
    im = Image.new("RGBA", (256, 512), (*body, 0))
    d = ImageDraw.Draw(im)
    d.rectangle((14, 16, 200, 70), fill=(*accent, 0))
    fit(d, (14, 16, 186, 54), ["KOLD", "VEND 24", "MIZU"][seed % 3], "bungee", (255, 255, 255, 0), .7)
    d.rectangle((14, 78, 200, 408), fill=(236, 242, 246, 0))
    for row in range(5):
        y = 84 + row * 65
        for c in range(6):
            x = 22 + c * 29
            col = r.choice([(214, 40, 40), (36, 92, 190), (240, 170, 30), (40, 150, 80), (240, 240, 240), (120, 60, 150), (30, 30, 34)])
            d.rounded_rectangle((x, y + 8, x + 21, y + 46), 5, fill=(*col, 0))
            d.rectangle((x + 3, y + 20, x + 18, y + 32), fill=(250, 250, 246, 0))
            d.rectangle((x, y + 8, x + 4, y + 46), fill=tuple(int(q * .75) for q in col) + (0,))
        d.rectangle((14, y + 48, 200, y + 58), fill=(60, 66, 74, 0))
        for c in range(6):
            d.rectangle((24 + c * 29, y + 50, 40 + c * 29, y + 56), fill=(255, 190, 80, 0))
    d.rectangle((210, 120, 246, 180), fill=(20, 24, 30, 0))
    d.rectangle((214, 126, 242, 146), fill=(80, 255, 170, 0))
    d.rectangle((216, 200, 240, 214), fill=(30, 30, 34, 0))
    d.rectangle((24, 430, 196, 486), fill=(16, 17, 20, 0))
    return im


for i, (b, a) in enumerate((((196, 30, 34), (240, 90, 40)), ((26, 86, 168), (40, 160, 220)), ((232, 234, 232), (30, 150, 110)))):
    region("vend%d" % i, 1024 + i * 128, 576, 128, 256, vending(b, a, i))

# ---------------------------------------------------------------- monitors
def timing():
    im = Image.new("RGBA", (512, 256), (6, 8, 12, 0))
    d = ImageDraw.Draw(im)
    d.rectangle((0, 0, 512, 30), fill=(190, 30, 34, 0))
    d.text((10, 1), "LIVE TIMING   LAP 1/3", font=font("chakra", 22), fill=(255, 255, 255, 0))
    names = ["KES", "VAN", "HEX", "AUR", "IRO", "NOV", "UMB", "PHX"]
    t = 0.0
    for i, n in enumerate(names):
        y = 36 + i * 27
        d.rectangle((6, y, 506, y + 24), fill=((20, 24, 32, 0) if i % 2 else (28, 33, 43, 0)))
        d.text((14, y), str(i + 1), font=font("chakra", 20), fill=(255, 210, 60, 0))
        d.rectangle((40, y + 3, 45, y + 21), fill=rng.choice([(56, 214, 230, 0), (240, 90, 40, 0), (120, 220, 90, 0), (230, 60, 160, 0)]))
        d.text((56, y), n, font=font("chakra", 20), fill=(240, 244, 250, 0))
        d.text((150, y), "LEADER" if i == 0 else "+%.3f" % t, font=font("chakram", 20), fill=(200, 210, 222, 0))
        d.text((300, y), "1:%06.3f" % (31 + t * .3), font=font("chakram", 20), fill=((200, 90, 240, 0) if i == 0 else (120, 230, 140, 0)))
        d.text((430, y), "%d" % rng.randrange(268, 312), font=font("chakram", 20), fill=(200, 210, 222, 0))
        t += rng.random() * 1.4 + .2
    return im


def trace():
    im = Image.new("RGBA", (256, 256), (8, 12, 18, 0))
    d = ImageDraw.Draw(im)
    for k in range(0, 256, 32):
        d.line((0, k, 256, k), fill=(24, 34, 46, 0)); d.line((k, 0, k, 256), fill=(24, 34, 46, 0))
    for c, o in (((60, 230, 220, 0), 60), ((250, 170, 50, 0), 130), ((240, 70, 70, 0), 196)):
        y, pts = o, []
        for x in range(0, 257, 8):
            y += rng.uniform(-13, 13) + (o - y) * .2
            pts.append((x, y))
        d.line(pts, fill=c, width=4, joint="curve")
    return im


region("timing", 1024, 832, 512, 256, timing())
region("trace", 1408, 576, 128, 128, trace())

# ---------------------------------------------------------------- patterns
def stripes(w, h, a, b, step, slant=True):
    im = Image.new("RGBA", (w, h), (*a, 0))
    d = ImageDraw.Draw(im)
    o = h if slant else 0
    for x in range(-o, w + o, step * 2):
        d.polygon([(x, h), (x + step, h), (x + step + o, 0), (x + o, 0)], fill=(*b, 0))
    return dirt(im, .25, .15, w + step)


region("hazard", 1408, 704, 128, 64, stripes(512, 256, (226, 168, 24), (26, 26, 28), 64))
region("redwhite", 1408, 768, 128, 64, stripes(512, 256, (232, 230, 224), (190, 28, 26), 64, False))
c = Image.new("RGBA", (256, 128), (240, 240, 238, 0))
d = ImageDraw.Draw(c)
for i in range(8):
    for j in range(4):
        if (i + j) & 1:
            d.rectangle((i * 32, j * 32, i * 32 + 31, j * 32 + 31), fill=(20, 20, 22, 0))
region("check", 1024, 1088, 256, 128, c)
for i, (a, b) in enumerate((((214, 60, 44), (240, 236, 224)), ((30, 104, 110), (238, 234, 220)), ((236, 178, 50), (60, 44, 36)))):
    region("awn%d" % i, 1280 + i * 85, 1088, 84, 128, stripes(504, 128, a, b, 63, False))
w = Image.new("RGBA", (256, 256), (176, 136, 92, 0))
d = ImageDraw.Draw(w)
for i in range(4):
    d.rectangle((0, i * 64, 256, i * 64 + 3), fill=(70, 48, 30, 0))
    for _ in range(26):
        y = i * 64 + rng.randrange(6, 62); x = rng.randrange(-60, 220)
        d.line((x, y, x + rng.randrange(40, 200), y + rng.randrange(-2, 3)), fill=(140 + rng.randrange(-16, 16), 102, 64, 0), width=2)
region("wood", 1024, 1216, 128, 128, dirt(w, .2, 0, 8))
# lit cabin windows: 4 x 1 panes with a figure and lamps behind
c = Image.new("RGBA", (512, 256), (30, 32, 36, 0))
d = ImageDraw.Draw(c)
for i in range(4):
    x = i * 128
    for y in range(256):
        g = 1 - y / 330
        d.line((x + 7, y, x + 121, y), fill=(int(255 * g), int(214 * g), int(150 * g), 0))
    d.rectangle((x + 7, 0, x + 121, 9), fill=(30, 32, 36, 0)); d.rectangle((x + 7, 246, x + 121, 256), fill=(30, 32, 36, 0))
    d.rectangle((x + 30, 22, x + 98, 30), fill=(255, 250, 232, 0))
    if i in (1, 2):
        d.ellipse((x + 44, 96, x + 84, 140), fill=(52, 40, 34, 0)); d.rounded_rectangle((x + 26, 142, x + 102, 256), 20, fill=(44, 40, 46, 0))
    else:
        d.rectangle((x + 20, 160, x + 108, 246), fill=(110, 86, 60, 0)); d.rectangle((x + 34, 120, x + 70, 160), fill=(70, 120, 140, 0))
region("cabin", 1152, 1216, 256, 128, c)

# signs: circuit boards, no entry, exit, height limit, lane
def board(lines, bg, fg, w=256, h=256, frame=True):
    im = Image.new("RGBA", (w, h), (*bg, 0))
    d = ImageDraw.Draw(im)
    if frame:
        d.rounded_rectangle((6, 6, w - 7, h - 7), 14, outline=(*fg, 0), width=6)
    n = len(lines)
    for i, t in enumerate(lines):
        fit(d, (18, 14 + i * (h - 28) / n, w - 36, (h - 28) / n), t, "chakra", (*fg, 0), .78)
    return dirt(im, .1, .08, w + n)


region("s_paddock", 1408, 1216, 128, 64, board(["PADDOCK", "PASS HOLDERS ONLY"], (22, 70, 150), (244, 244, 240), 256, 128))
region("s_exit", 1408, 1280, 128, 64, board(["EXIT  >"], (20, 122, 70), (244, 250, 244), 256, 128))
region("s_height", 0, 1408, 128, 128, board(["MAX", "4.8 m"], (240, 238, 230), (24, 24, 26)))
region("s_speed", 128, 1408, 128, 128, board(["BAY", "TUNNEL", "675 m"], (22, 70, 150), (244, 244, 240)))
region("s_warn", 256, 1408, 128, 128, board(["DANGER", "KEEP CLEAR"], (232, 180, 28), (26, 24, 24)))
region("s_sector", 384, 1408, 128, 128, board(["POST", "%d" % 1], (244, 150, 30), (22, 22, 24)))
region("s_dock", 512, 1408, 256, 128, board(["RIFTPORT", "TERMINAL 4"], (18, 40, 80), (240, 244, 248), 512, 256))
region("s_menu", 768, 1408, 128, 128, board(["RAMEN", "GYOZA", "TEA", "BEER"], (34, 26, 24), (250, 200, 110)))
region("s_info", 896, 1408, 128, 128, board(["TAXI", "BUS 14"], (24, 60, 130), (250, 250, 244)))
# van livery 4:1
def livery(bg, a, name, f):
    im = Image.new("RGBA", (1024, 256), (*bg, 0))
    d = ImageDraw.Draw(im)
    d.polygon([(0, 256), (300, 0), (420, 0), (120, 256)], fill=(*a, 0)); d.polygon([(160, 256), (460, 0), (490, 0), (190, 256)], fill=(*a, 0))
    fit(d, (460, 20, 540, 216), name, f, (*a, 0), .6)
    return dirt(im, .08, .08, len(name))


region("liv0", 0, 1536, 512, 128, livery((232, 232, 228), (200, 44, 30), "VOLTARA", "kanit"))
region("liv1", 512, 1536, 512, 128, livery((26, 30, 44), (56, 214, 230), "HALCYON", "chakrai"))
region("liv2", 0, 1664, 512, 128, livery((240, 184, 30), (26, 24, 24), "CARGO CAT", "bungee"))
region("liv3", 512, 1664, 512, 128, livery((222, 226, 230), (30, 74, 160), "QUORVANE", "chakrai"))
# leaderboard of the pit wall / hospitality balcony glass: people silhouettes behind glass, 4:1
c = Image.new("RGBA", (1024, 256), (0, 0, 0, 0))
d = ImageDraw.Draw(c)
for y in range(256):
    g = 1 - .55 * y / 256
    d.line((0, y, 1024, y), fill=(int(250 * g), int(222 * g), int(178 * g), 0))
for x in range(60, 1024, 128):
    d.rectangle((x, 14, x + 70, 22), fill=(255, 252, 240, 0))
for x in range(0, 1024, 171):
    d.rectangle((x + 30, 60, x + 130, 130), fill=(rng.choice([(150, 70, 40), (50, 90, 120), (90, 60, 110)]) + (0,)))
for _ in range(17):
    x = rng.randrange(10, 1000); hh = rng.randrange(86, 128); s_ = hh / 120
    cc = rng.choice([(38, 34, 40), (62, 44, 38), (30, 40, 52), (84, 80, 76)]) + (0,)
    d.ellipse((x - 13 * s_, hh - 4, x + 13 * s_, hh + 26 * s_), fill=cc); d.rounded_rectangle((x - 27 * s_, hh + 28 * s_, x + 27 * s_, 300), int(14 * s_), fill=cc)
for x in range(0, 1025, 128):
    d.rectangle((x - 4, 0, x + 4, 256), fill=(26, 28, 32, 0))
d.rectangle((0, 206, 1024, 212), fill=(170, 176, 180, 0))
region("lounge_s", 1024, 1344, 512, 128, c)


def lounge(W=3072, HH=768):
    """The back of the hospitality deck, 11 x 2.85 m: panelled wall under a cove light, a bar with bottles, race screens, a doorway, guests."""
    q = random.Random(12)
    u = W / 11.0                                                # pixels a metre
    y, x = np.mgrid[0:HH, 0:W].astype(np.float32) / u
    a = np.ones((HH, W, 3), np.float32) * np.array([150, 112, 80], np.float32)
    a *= (.34 + .95 * np.exp(-(y / .55) ** 1.1))[..., None]                                       # cove light runs down the wall
    a *= (1 - .45 * np.exp(-(np.minimum(x % 1.1, 1.1 - x % 1.1) / .012) ** 2))[..., None]      # panel joints
    for cx in (1.0, 3.3, 5.5, 7.7, 10.1):                                                       # wall washers
        a += np.array([120, 88, 54], np.float32) * (np.exp(-((x - cx) / (.16 + .30 * y)) ** 2) * np.exp(-y * .75))[..., None]
    a[: int(.10 * u)] = (255, 240, 212)
    im = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)); d = ImageDraw.Draw(im)
    R = lambda x0, y0, x1, y1, c: d.rectangle((x0 * u, y0 * u, x1 * u, y1 * u), fill=c)
    # screens: the circuit with cars on it, a timing tower, an onboard horizon
    for i, x0 in enumerate((.45, 4.55, 8.95)):
        R(x0 - .04, .42, x0 + 1.54, 1.36, (14, 15, 18)); R(x0, .46, x0 + 1.5, 1.32, (16, 30, 44))
        if i == 0:
            pts = [(.2, .7), (.7, .62), (1.05, .72), (1.3, .95), (1.1, 1.18), (.75, 1.05), (.45, 1.2), (.18, 1.05), (.2, .7)]
            d.line([((x0 + px) * u, py * u) for px, py in pts], fill=(120, 226, 240), width=int(.03 * u), joint="curve")
            for px, py in ((.45, .66), (1.18, .83), (.6, 1.12)):
                d.ellipse(((x0 + px - .03) * u, (py - .03) * u, (x0 + px + .03) * u, (py + .03) * u), fill=(250, 90, 50))
        elif i == 1:
            for k in range(7):
                yy = .52 + k * .108
                R(x0 + .06, yy, x0 + .14, yy + .07, (240, 200, 60) if k == 0 else (210, 216, 224)); R(x0 + .2, yy + .012, x0 + .2 + q.uniform(.45, .8), yy + .058, (150, 170, 190))
                R(x0 + 1.15, yy + .012, x0 + 1.42, yy + .058, (96, 210, 140) if k % 3 else (190, 100, 230))
        else:
            R(x0, .46, x0 + 1.5, .84, (38, 34, 66)); R(x0, .84, x0 + 1.5, 1.32, (30, 31, 36))
            d.polygon([((x0 + .72) * u, .84 * u), ((x0 + .80) * u, .84 * u), ((x0 + 1.35) * u, 1.32 * u), ((x0 + .15) * u, 1.32 * u)], fill=(58, 60, 68))
            for k in range(9):
                R(x0 + .1 + k * .15, .62 + q.random() * .1, x0 + .19 + k * .15, .84, (24, 22, 40)); R(x0 + .12 + k * .15, .74, x0 + .16 + k * .15, .77, (250, 190, 90))
    # bar: lit shelf of bottles, counter
    R(2.35, .50, 4.15, 1.42, (44, 30, 24)); R(2.40, .54, 4.10, 1.38, (196, 132, 66))
    for yy in (.94, 1.36):
        R(2.40, yy, 4.10, yy + .03, (30, 22, 18))
        xx = 2.46
        while xx < 4.0:
            hh = q.uniform(.18, .30); w = q.uniform(.05, .08); c = q.choice([(40, 70, 44), (90, 34, 22), (28, 40, 66), (150, 96, 30), (210, 206, 190), (60, 30, 24)])
            R(xx, yy - hh * .7, xx + w, yy, c); R(xx + w * .33, yy - hh, xx + w * .67, yy - hh * .7, c)
            xx += w + q.uniform(.02, .06)
    R(2.2, 1.95, 4.3, 2.85, (38, 28, 24)); R(2.15, 1.88, 4.35, 1.95, (120, 116, 110))
    # doorway to the stairs, pictures
    R(6.9, .62, 7.85, 2.85, (22, 20, 22)); R(6.96, .68, 7.79, 2.85, (74, 60, 48)); R(7.0, .70, 7.75, .84, (30, 150, 86))
    for x0, c in ((6.2, (128, 44, 30)), (8.1, (34, 74, 110)), (10.65, (150, 110, 30))):
        R(x0, .58, x0 + .5, 1.24, (20, 18, 18)); R(x0 + .03, .61, x0 + .47, 1.21, (206, 200, 188))
        d.polygon([((x0 + .07) * u, 1.02 * u), ((x0 + .16) * u, .92 * u), ((x0 + .24) * u, .86 * u), ((x0 + .35) * u, .87 * u), ((x0 + .44) * u, .98 * u), ((x0 + .44) * u, 1.05 * u), ((x0 + .07) * u, 1.05 * u)], fill=c)
        for wx in (.15, .35):
            d.ellipse(((x0 + wx - .04) * u, 1.0 * u, (x0 + wx + .04) * u, 1.08 * u), fill=(24, 22, 22))
    # guests, lit from above: hair, face, shoulders, jacket; heads 1.55 to 1.8 m over the floor (the floor is 2.85 m down)
    for i in range(15):
        px = .35 + i * .73 + q.uniform(-.2, .2); top = 2.85 - q.uniform(1.58, 1.84); s_ = q.uniform(.94, 1.04)
        skin = q.choice([(196, 148, 116), (150, 104, 76), (96, 64, 48), (214, 170, 140)]); hair = q.choice([(34, 26, 22), (70, 48, 30), (120, 96, 66), (22, 20, 22), (150, 146, 140)])
        coat = q.choice([(48, 52, 64), (120, 40, 36), (176, 170, 158), (40, 70, 66), (64, 50, 44), (30, 32, 38), (150, 116, 60)])
        E = lambda x0, y0, x1, y1, c: d.ellipse(((px + x0 * s_) * u, (top + y0 * s_) * u, (px + x1 * s_) * u, (top + y1 * s_) * u), fill=c)
        E(-.095, 0, .095, .24, hair); turn = q.choice((-.03, .03, 9))
        if turn < 1:
            E(-.075 + turn, .05, .075 + turn, .245, skin)
        d.rounded_rectangle(((px - .045 * s_) * u, (top + .2 * s_) * u, (px + .045 * s_) * u, (top + .32 * s_) * u), 4, fill=tuple(int(v * .7) for v in skin))
        d.rounded_rectangle(((px - .235 * s_) * u, (top + .29 * s_) * u, (px + .235 * s_) * u, HH + 60), int(.13 * u), fill=coat)
        d.line(((px - .15) * u, (top + .62) * u, (px - .16) * u, HH), fill=tuple(int(v * .6) for v in coat), width=int(.02 * u))
        d.line(((px + .15) * u, (top + .62) * u, (px + .16) * u, HH), fill=tuple(int(v * .6) for v in coat), width=int(.02 * u))
    b = np.asarray(im).astype(np.float32)
    b *= (1.04 - .42 * np.clip(y / 2.85, 0, 1) ** 1.3)[..., None]                               # light falls off toward the floor
    im = Image.fromarray(np.clip(b, 0, 255).astype(np.uint8)).convert("RGBA"); im.putalpha(0)
    return im


region("lounge", 0, 1792, 1024, 256, lounge())
# ---------------------------------------------------------------- cast concrete, 5 x 5 m: boards, tie holes, joints, water runs, soot low down
def concrete(n=1024, seed=31):
    r = np.random.default_rng(seed)
    def nz(a, b, o=4):
        t = np.zeros((n, n), np.float32); k = 1.0
        for i in range(o):
            g = Image.fromarray((r.random((a << i, b << i)) * 255).astype(np.uint8)).resize((n, n), Image.BICUBIC)
            t += k * (np.asarray(g, np.float32) / 255 - .5); k *= .55
        return t
    y, x = np.mgrid[0:n, 0:n].astype(np.float32) / n * 5.0
    v = 158 * (1 + .20 * nz(4, 4) + .13 * nz(24, 24) + .05 * nz(200, 200, 2))
    c = np.stack([v, v * .985, v * .95], -1)
    px, py = np.minimum(x % 2.5, 2.5 - x % 2.5), np.minimum(y % 1.25, 1.25 - y % 1.25)
    seam = np.minimum(px, py)
    c *= (1 - .55 * np.clip(1 - seam / .010, 0, 1) + .08 * np.exp(-((seam - .022) / .008) ** 2))[..., None]
    hx, hy = np.abs((x % 1.25) - .625), np.abs((y % 1.25) - .625)
    hole = np.clip((.030 - np.hypot(hx, hy)) / .008 + .5, 0, 1)
    c *= (1 - .75 * hole)[..., None]
    run = np.zeros((n, n), np.float32)
    for _ in range(34):
        x0, w, y0, ln = r.uniform(0, 5), r.uniform(.03, .20), r.choice([0, 1.25, 2.5, .6]), r.uniform(.6, 4.2)
        d = np.abs((x - x0 + 2.5) % 5 - 2.5)
        run = np.maximum(run, np.exp(-(d / w) ** 2) * np.clip((y - y0) / .05, 0, 1) * np.clip(1 - (y - y0) / ln, 0, 1) * r.uniform(.25, .75))
    run *= np.clip(.8 + 1.3 * nz(60, 24, 3), 0, 1)
    c *= (1 - .62 * run)[..., None]
    white = np.zeros((n, n), np.float32)                      # lime bleeding from the joints
    for _ in range(9):
        x0, y0, ln = r.uniform(0, 5), r.choice([1.25, 2.5, 3.75]), r.uniform(.2, .9)
        d = np.abs((x - x0 + 2.5) % 5 - 2.5)
        white = np.maximum(white, np.exp(-(d / r.uniform(.04, .14)) ** 2) * np.clip((y - y0) / .02, 0, 1) * np.clip(1 - (y - y0) / ln, 0, 1))
    c += (white * np.clip(.4 + nz(80, 80, 2) * 2, 0, 1) * 60)[..., None]
    c *= np.array([1.0, .99, .97], np.float32)
    return Image.fromarray(np.concatenate([np.clip(c, 0, 255), np.full((n, n, 1), 255, np.float32)], -1).astype(np.uint8), "RGBA")


region("conc", 1536, 0, 512, 512, concrete())


def led(kind):
    im = Image.new("RGBA", (256, 256), (8, 9, 10, 0))
    m = Image.new("L", (32, 32), 0)
    d = ImageDraw.Draw(m)
    if kind == "ok":
        d.line((15, 4, 15, 26), fill=255, width=4); d.line((6, 16, 15, 27), fill=255, width=4); d.line((25, 16, 16, 27), fill=255, width=4)
        c = (70, 255, 110)
    elif kind == "x":
        d.line((5, 5, 26, 26), fill=255, width=4); d.line((26, 5, 5, 26), fill=255, width=4); c = (255, 50, 34)
    else:
        d.ellipse((2, 2, 29, 29), outline=255, width=3)
        d.text((16, 16), "80", font=font("chakra", 15), fill=255, anchor="mm"); c = (255, 176, 60)
    a = np.asarray(m)
    q = ImageDraw.Draw(im)
    for j in range(32):
        for i in range(32):
            if a[j, i] > 90:
                q.ellipse((i * 8 + 1, j * 8 + 1, i * 8 + 6, j * 8 + 6), fill=(*c, 0))
    return im


for i, k in enumerate(("ok", "x", "80")):
    region("led_" + k, 1536 + i * 128, 512, 128, 128, led(k))
region("s_tunnel", 1536, 640, 512, 128, board(["BAY TUNNEL   675 m"], (22, 70, 150), (244, 244, 240), 1024, 256))
region("s_lights", 1536, 768, 256, 128, board(["HEADLIGHTS ON"], (232, 180, 28), (26, 24, 24), 512, 256))
region("s_phone", 1792, 768, 128, 128, board(["SOS"], (214, 60, 24), (250, 246, 236)))
region("white", 1960, 1960, 64, 64, Image.new("RGBA", (64, 64), (255, 255, 255, 255)))
img.save(os.path.join(HERE, "T_City_PropArt.png"))
json.dump(REG, open(os.path.join(HERE, "props_art.json"), "w"), indent=0)
print("ART", len(REG) - 1, "regions")
