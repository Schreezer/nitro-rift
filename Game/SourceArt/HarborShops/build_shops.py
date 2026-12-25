"""Eight more 10 m shopfront modules for the harbor (SM_Env_Shopfront_E..L), so a block no longer repeats four shops.

  /Applications/Blender.app/Contents/MacOS/Blender -b --factory-startup --python Game/SourceArt/HarborShops/build_shops.py

Same contract as assets-src/environment/city/src/build_ground.py: facade faces Blender -Y, pivot bottom-left-front, X 0..10,
the blade box in the same place (M_Apex_CityNeon writes a word on it), the back wall in one quarter of the interior atlas
(M_Apex_ShopRooms picks the rooms). Names are invented; letters are OFL fonts from assets-src/third_party/fonts.
"""
import sys
sys.dont_write_bytecode = True
import bpy, math, os
from mathutils import Vector
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "assets-src", "environment", "city", "src"))
import lib_city as L
import common as C
from lib_city import MeshBuilder

OUT = os.path.join(ROOT, "Game", "SourceArt", "HarborShops", "meshes")
FONTS = os.path.join(ROOT, "assets-src", "third_party", "fonts")
L.FLAT.update({
    "M_ShopWall": ("23202C", 0.1, 0.7, None, 0), "M_ShopGlass": ("0B1220", 0.0, 0.05, None, 0),
    "M_Awning_Magenta": ("9C1A86", 0.0, 0.65, None, 0), "M_Awning_Cyan": ("0F7F92", 0.0, 0.65, None, 0),
    "M_Awning_Amber": ("A86A00", 0.0, 0.65, None, 0)})

# name, sign, font, letter height, neon, awning colour, awning kind, front layout, interior quarter
SHOPS = [
    ("E", "Velvet Moth", "pacifico/Pacifico-Regular.ttf", 1.05, "Magenta", "Magenta", "scallop", "door_l", 3),
    ("F", "TORQUE & DAUGHTERS", "chakrapetch/ChakraPetch-Bold.ttf", 0.85, "Amber", None, "canopy", "shutter", 0),
    ("G", "BLUE FERN DELI", "righteous/Righteous-Regular.ttf", 0.9, "Cyan", "Cyan", "scallop", "bays3", 2),
    ("H", "HALCYON RECORDS", "bungee/Bungee-Regular.ttf", 0.8, "Violet", None, "canopy", "recess", 1),
    ("I", "MINT LAUNDRY", "kanit/Kanit-ExtraBoldItalic.ttf", 1.0, "Cyan", None, "none", "bays3", 0),
    ("J", "Nine Lanterns", "pacifico/Pacifico-Regular.ttf", 1.0, "Amber", "Amber", "scallop", "recess", 2),
    ("K", "ORBIT DENTAL", "chakrapetch/ChakraPetch-BoldItalic.ttf", 1.0, "White", None, "canopy", "door_l", 3),
    ("L", "PAPER KITE BOOKS", "righteous/Righteous-Regular.ttf", 0.85, "Magenta", None, "none", "shutter", 1),
]
W, P, H, SB, D = 10.0, 0.6, 6.0, 1.6, 2.5


def quad(mb, a, b, z0, z1, m, uv=2.0):
    q = [Vector((a[0], a[1], z0)), Vector((b[0], b[1], z0)), Vector((b[0], b[1], z1)), Vector((a[0], a[1], z1))]
    mb.face(q, L.box_uv(q, uv), m)


def pane(mb, x0, x1, y, z0, z1):
    q = [Vector((x0, y, z0)), Vector((x1, y, z0)), Vector((x1, y, z1)), Vector((x0, y, z1))]
    mb.face(q, [(0, 0), (1, 0), (1, 1), (0, 1)], "M_ShopGlass")


def frame(mb, x0, x1, y, z0, z1, t=0.09, rail=None):
    """Window frame with an optional transom rail."""
    f = "M_Bld_Frame"
    for x in (x0 + t / 2, x1 - t / 2):
        mb.box((x, y, (z0 + z1) / 2), (t, 0.12, z1 - z0), f)
    for z in (z0 + t / 2, z1 - t / 2) + ((rail,) if rail else ()):
        mb.box(((x0 + x1) / 2, y, z), (x1 - x0 - 2 * t, 0.12, t), f, skip_bottom=False)


def door(mb, xc, y, w=1.3, h=2.6):
    frame(mb, xc - w / 2, xc + w / 2, y, 0.02, h, 0.08, 1.05)
    pane(mb, xc - w / 2, xc + w / 2, y + 0.02, 0.05, h)
    mb.box((xc + w / 2 - 0.2, y - 0.12, 1.15), (0.05, 0.06, 0.7), "M_Bld_Metal", skip_bottom=False)


def shop(key, text, font, size, neon, awn, kind, layout, room, lod):
    name = "SM_Env_Shopfront_" + key + ("" if lod == 0 else "_LOD%d" % lod)
    ne = "M_Neon_" + neon
    mb = MeshBuilder(name)
    gx0, gx1 = P, W - P
    # pilasters with a plinth and a shadow gap, fascia with a frame, cornice in two steps
    for x0 in (0.0, W - P):
        mb.box((x0 + P / 2, 0.3, (H + SB) / 2), (P, 0.6, H + SB), "M_ShopWall")
        mb.box((x0 + P / 2, -0.02, 0.35), (P, 0.08, 0.7), "M_Bld_Frame")
    mb.box((W / 2, 0.25, H + SB / 2), (W - 2 * P, 0.5, SB), "M_ShopWall")
    mb.box((W / 2, 0.15, H + SB + 0.12), (W, 0.8, 0.24), "M_Bld_Frame")
    mb.box((W / 2, 0.1, H + SB + 0.32), (W, 1.0, 0.16), "M_Bld_Frame", skip_bottom=False)
    # Whatever glows is on both levels: a sign that gains its tubes and lamps as you drive up is what the eye catches.
    if True:
        for z in (H + 0.1, H + SB - 0.1):
            mb.box((W / 2, -0.03, z), (W - 2 * P, 0.06, 0.05), ne, skip_bottom=False)
    # ---- front layouts: glass plane at y 0.6, floor to H
    riser = 0.55
    top = H - 0.3
    transom = 3.6
    mb.box((W / 2, 0.55, H - 0.15), (gx1 - gx0, 0.3, 0.3), "M_Bld_Frame", skip_bottom=False)
    if layout == "door_l":
        door(mb, gx0 + 1.1, 0.62)
        mb.box((gx0 + 0.22, 0.6, 1.3), (0.44, 0.2, 2.6), "M_ShopWall")
        mb.box(((gx0 + 1.75 + gx1) / 2, 0.5, riser / 2), (gx1 - gx0 - 1.75, 0.35, riser), "M_ShopWall")
        frame(mb, gx0 + 1.75, 5.7, 0.6, riser, top, rail=transom)
        frame(mb, 5.7, gx1, 0.6, riser, top, rail=transom)
        frame(mb, gx0, gx0 + 1.75, 0.6, 2.7, top)
        pane(mb, gx0 + 1.75, gx1, 0.62, riser, top)
        pane(mb, gx0, gx0 + 1.75, 0.62, 2.7, top)
    elif layout == "shutter":
        # left half behind a roller shutter that stops at knee height, a work door and a window on the right
        sx1 = 5.6
        mb.box(((gx0 + sx1) / 2, 0.42, H - 0.55), (sx1 - gx0, 0.5, 0.5), "M_Bld_Metal", skip_bottom=False)
        zb = 2.9 if key == "F" else 1.1
        n = 14
        for i in range(n):     # slats, each tilted: they catch the light as lines
            z0 = zb + (H - 0.8 - zb) * i / n
            z1 = zb + (H - 0.8 - zb) * (i + 1) / n
            q = [Vector((gx0, 0.50, z0)), Vector((sx1, 0.50, z0)), Vector((sx1, 0.55, z1)), Vector((gx0, 0.55, z1))]
            mb.face(q, L.box_uv(q, 2.0), "M_Bld_Frame")
        mb.box(((gx0 + sx1) / 2, 0.5, zb), (sx1 - gx0, 0.12, 0.12), "M_Bld_Frame", skip_bottom=False)
        mb.box((sx1 + 0.12, 0.5, H / 2), (0.24, 0.4, H), "M_ShopWall")
        door(mb, sx1 + 1.05, 0.62)
        mb.box(((sx1 + 1.75 + gx1) / 2, 0.5, 0.45), (gx1 - sx1 - 1.75, 0.35, 0.9), "M_ShopWall")
        frame(mb, sx1 + 1.75, gx1, 0.6, 0.9, 2.7)
        frame(mb, sx1 + 0.24, gx1, 0.6, 2.75, top)
        pane(mb, sx1 + 1.75, gx1, 0.62, 0.9, 2.7)
        pane(mb, sx1 + 0.24, gx1, 0.62, 2.75, top)
        pane(mb, gx0, sx1, 0.66, 0.05, max(zb, 0.2))
    elif layout == "bays3":
        w3 = (gx1 - gx0) / 3
        for i in range(3):
            a = gx0 + i * w3
            if i == 1:
                door(mb, a + w3 / 2 - 0.68, 0.62)
                door(mb, a + w3 / 2 + 0.68, 0.62)
                frame(mb, a, a + w3, 0.6, 2.65, top, rail=transom)
                pane(mb, a, a + w3, 0.62, 2.65, top)
                for sx in (a + 0.06, a + w3 - 0.06):
                    mb.box((sx, 0.6, 1.3), (0.14, 0.2, 2.6), "M_Bld_Frame")
            else:
                mb.box((a + w3 / 2, 0.45, 0.4), (w3, 0.4, 0.8), "M_ShopWall")
                frame(mb, a, a + w3, 0.6, 0.8, top, rail=transom)
                pane(mb, a, a + w3, 0.62, 0.8, top)
    else:   # recess: the middle steps back 1.2 m to the door, splayed side windows
        a, b = 3.7, 6.3
        for (x0, x1) in ((gx0, a), (b, gx1)):
            mb.box(((x0 + x1) / 2, 0.45, riser / 2), (x1 - x0, 0.4, riser), "M_ShopWall")
            frame(mb, x0, x1, 0.6, riser, top, rail=transom)
            pane(mb, x0, x1, 0.62, riser, top)
        for (p, q) in (((a, 0.62), (a + 0.55, 1.8)), ((b - 0.55, 1.8), (b, 0.62))):
            quad(mb, p, q, 0.0, riser, "M_ShopWall")
            z = [Vector((p[0], p[1], riser)), Vector((q[0], q[1], riser)), Vector((q[0], q[1], top)), Vector((p[0], p[1], top))]
            mb.face(z, [(0, 0), (1, 0), (1, 1), (0, 1)], "M_ShopGlass")
        door(mb, 5.0, 1.8, 1.4)
        frame(mb, a + 0.5, b - 0.5, 1.8, 2.65, top)
        pane(mb, a + 0.5, b - 0.5, 1.82, 2.65, top)
        mb.box((5.0, 1.2, H - 0.45), (1.0, 0.3, 0.06), "M_Neon_White", skip_bottom=False)
    # ---- the room: back card + shell
    ua, ub = room * 0.25 + 0.003, (room + 1) * 0.25 - 0.003
    back = [Vector((gx0, 0.6 + D, 0)), Vector((gx1, 0.6 + D, 0)), Vector((gx1, 0.6 + D, H)), Vector((gx0, 0.6 + D, H))]
    mb.face(back, [(ua, 0), (ub, 0), (ub, 1), (ua, 1)], "M_ShopInterior")
    quad(mb, (gx0, 0.62), (gx0, 0.6 + D), 0, H, "M_ShopWall")
    quad(mb, (gx1, 0.6 + D), (gx1, 0.62), 0, H, "M_ShopWall")
    fl = [Vector((gx0, 0.62, 0.01)), Vector((gx1, 0.62, 0.01)), Vector((gx1, 0.6 + D, 0.01)), Vector((gx0, 0.6 + D, 0.01))]
    mb.face(fl, L.box_uv(fl, 2.0), "M_Bld_Roof")
    ce = [Vector((gx0, 0.62, H)), Vector((gx0, 0.6 + D, H)), Vector((gx1, 0.6 + D, H)), Vector((gx1, 0.62, H))]
    mb.face(ce, L.box_uv(ce, 2.0), "M_ShopWall")
    if lod == 0:
        # window display: things that stand between the glass and the back card, so the room has parallax
        for i, x in enumerate((1.6, 2.7, 3.6) if layout != "door_l" else (3.4, 4.6, 6.6)):
            hh = (0.95, 1.25, 0.75)[(i + ord(key)) % 3]
            mb.box((x, 1.25, hh / 2), (0.7, 0.5, hh), "M_Bld_Frame")
            mb.box((x, 1.25, hh + 0.2), (0.34, 0.3, 0.4), ("M_Bld_Metal", "M_ShopWall", "M_Bld_Paint")[(i + ord(key)) % 3])
        for x in (7.1, 8.3):
            mb.box((x, 1.35, 0.55), (0.95, 0.55, 1.1), "M_ShopWall")
            mb.box((x, 1.35, 1.14), (1.0, 0.6, 0.07), "M_Bld_Paint")
    for i, x in enumerate((1.9, 3.5, 5.0, 6.5, 8.1)):   # pendant lamps
        z = 3.9 + 0.35 * ((i * 7 + ord(key)) % 3)
        if lod == 0:
            mb.box((x, 1.5, (z + H) / 2), (0.025, 0.025, H - z), "M_Bld_Frame")
        mb.box((x, 1.5, z), (0.34, 0.34, 0.2), "M_Neon_White", skip_bottom=False)
    # ---- weather cover
    if kind == "scallop":
        n = 16
        z0, z1, yo = H - 0.15, H - 1.05, -1.7
        a0, a1 = Vector((gx0, 0, z0)), Vector((gx1, 0, z0))
        b0, b1 = Vector((gx0, yo, z1)), Vector((gx1, yo, z1))
        m = "M_Awning_" + awn
        for q in ([a0, b0, b1, a1], [a1, b1, b0, a0]):
            mb.face(q, [(0, 1), (0, 0), (1, 0), (1, 1)], m)
        for i in range(n):
            x0, x1 = gx0 + (gx1 - gx0) * i / n, gx0 + (gx1 - gx0) * (i + 1) / n
            xm = (x0 + x1) / 2
            p = [Vector((x0, yo, z1)), Vector((x0, yo, z1 - 0.26)), Vector((xm, yo, z1 - 0.42)), Vector((x1, yo, z1 - 0.26)), Vector((x1, yo, z1))]
            mb.face(p, [(0, 1), (0, 0.4), (0.5, 0), (1, 0.4), (1, 1)], m)
            mb.face(list(reversed(p)), [(1, 1), (1, 0.4), (0.5, 0), (0, 0.4), (0, 1)], m)
        if lod == 0:
            for x in (gx0 + 0.05, W / 2, gx1 - 0.05):    # arms
                mb.box((x, yo / 2, H - 1.02), (0.05, abs(yo), 0.05), "M_Bld_Metal", skip_bottom=False)
    elif kind == "canopy":
        mb.box((W / 2, -0.75, H - 0.28), (gx1 - gx0, 1.5, 0.16), "M_Bld_Frame", skip_bottom=False)
        mb.box((W / 2, -1.5, H - 0.28), (gx1 - gx0, 0.05, 0.26), "M_Bld_Metal", skip_bottom=False)
        mb.box((W / 2, -1.54, H - 0.42), (gx1 - gx0, 0.03, 0.04), ne, skip_bottom=False)
        for i in range(5):
            mb.box((gx0 + 1.0 + i * (gx1 - gx0 - 2.0) / 4, -0.75, H - 0.375), (0.28, 0.28, 0.03), "M_Neon_White", skip_bottom=False)
        if lod == 0:
            for x in (gx0 + 0.6, gx1 - 1.2):    # tie rods to the fascia
                mb.box((x, -0.7, H + 0.25), (0.04, 1.35, 0.04), "M_Bld_Metal", skip_bottom=False)
    else:
        if True:
            for x in (2.0, 5.0, 8.0):           # gooseneck lamps over the sign
                if lod == 0:
                    mb.box((x, -0.35, H + SB - 0.02), (0.05, 0.75, 0.05), "M_Bld_Metal", skip_bottom=False)
                mb.box((x, -0.72, H + SB - 0.1), (0.34, 0.24, 0.16), "M_Bld_Frame", skip_bottom=False)
                mb.box((x, -0.72, H + SB - 0.19), (0.26, 0.18, 0.03), "M_Neon_White", skip_bottom=False)
    # ---- blade box: same place and size as A..D
    mb.box((W - P / 2, -0.7, H + 0.2), (0.25, 1.2, 3.0), "M_ShopWall", skip_bottom=False)
    for s in (-0.14, 0.14):
        mb.box((W - P / 2 + s, -0.7, H + 0.2), (0.03, 1.0, 2.8), ne, skip_bottom=False)
    mb.box((W - P / 2, -0.05, H + 0.2), (0.12, 0.5, 0.12), "M_Bld_Metal", skip_bottom=False)
    ob = mb.finish()
    L.SIGN_FONT = os.path.join(FONTS, font)
    t = L.text_mesh(name + "_txt", text, size, 0.05 if lod == 0 else 0.0, ne, font_res=1)
    mn, mx = C.bounds([t])
    s = min(7.2 / (mx.x - mn.x), 1.02 / (mx.z - mn.z), 1.7)
    t.scale = (s, 1, s)
    C.apply_all(t)
    mn, mx = C.bounds([t])
    t.location = (W / 2 - 0.25 - (mn.x + mx.x) / 2, -0.06 - mx.y - (0.10 if lod else 0.0), H + SB / 2 - (mn.z + mx.z) / 2)
    C.apply_all(t, loc=True)
    ob = L.join([ob, t], name)
    ucx = [] if lod else [L.ucx_box("UCX_%s_00" % name, (W / 2, (0.6 + D) / 2, (H + SB) / 2), (W, 0.6 + D, H + SB))]
    return ob, ucx


C.reset_scene()
os.makedirs(OUT, exist_ok=True)
for spec in SHOPS:
    for lod in (0, 1):
        ob, ucx = shop(*spec, lod)
        L.triangulate(ob)
        C.shade_smooth(ob, 35)
        mn, mx = C.bounds([ob])
        print("SHOP", ob.name, L.tris(ob), [round(v, 2) for v in mn], [round(v, 2) for v in mx], [m.name for m in ob.data.materials])
        L.export(ob, os.path.join(OUT, ob.name + ".fbx"), ucx)
print("SHOPS DONE")
