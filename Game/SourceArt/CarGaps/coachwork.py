"""Original coachlines for the ten Nitro Rift bodies. Coordinates in car-local cm.

Paint coverage in the unused alpha of the linear, uncompressed shut-line atlas.
128 keeps the base finish, 1 lays down graphite, 255 uses the selected accent.
The two halves mirror. No lettering, badges, separate decal pass or new UVs.
"""
from PIL import Image, ImageDraw


def hexrunner(top, side, rear):
    # Key the dark blade to the existing honeycomb, with three broken facets.
    side(1, (-35, 85), (-4, 85), (55, 27), (-13, 27), (-35, 49))
    side(255, (-33, 54), (-10, 30), (31, 30), (12, 35), (-10, 35))
    side(255, (3, 84), (12, 84), (68, 28), (59, 28))
    side(22, (19, 84), (23, 84), (51, 56))
    side(20, (-36, 45), (-19, 27), (-36, 27))
    top(4, (102, 16), (102, 57), (138, 57), (200, 28), (200, 23), (139, 32))
    top(255, (105, 10), (105, 13), (151, 26), (133, 18))
    rear(8, (33, 64), (69, 64), (56, 51), (46, 51))
    rear(255, (51, 53), (56, 53), (65, 62), (60, 62))


def ironclad(top, side, rear):
    # Armour plate, inset hazard cuts and matching guards either side of the extractors.
    side(5, (-60, 39), (89, 39), (89, 49), (78, 60), (-60, 60))
    for x in (-55, -41, -27):
        side(255, (x, 42), (x + 8, 42), (x + 17, 57), (x + 9, 57))
    side(181, (-6, 57), (76, 57), (73, 54), (-8, 54))
    side(27, (-97, 40), (-67, 40), (-67, 85), (-79, 85), (-97, 66))
    top(4, (113, 42), (113, 59), (210, 55), (210, 48), (192, 40))
    top(255, (115, 54), (115, 57), (197, 53), (186, 50))
    for x in (116, 128, 140):
        top(239, (x, 44), (x + 6, 44), (x + 9, 50), (x + 3, 50))
    rear(255, (54, 57), (61, 64), (77, 64), (77, 61), (62, 61))


def aurora(top, side, rear):
    # A long scallop under the champagne spear. Follow the falling bonnet edges.
    side(42, (-64, 30), (-25, 30), (27, 32), (50, 35), (73, 42), (72, 29))
    side(239, (-51, 31), (15, 34), (46, 38), (73, 46), (73, 43), (46, 36), (13, 33))
    top(41, (79, 50), (79, 61), (148, 57), (208, 53), (149, 52))
    top(221, (80, 47), (80, 49), (177, 52))
    rear(37, (24, 58), (50, 57), (65, 54), (56, 51))


def sparrow(top, side, rear):
    # A cut-out alpine stage graphic tucked behind the rally stripes.
    # Keep the peaks inside the door, away from its raked trailing edge.
    side(1, (-29, 38), (-29, 67), (-23, 73), (-14, 73), (12, 59), (12, 38))
    side(255, (-25, 45), (-13, 65), (-5, 53), (0, 59), (9, 45), (0, 52),
         (-5, 46), (-13, 57))
    side(255, (-24, 41), (-22, 43), (7, 43), (5, 41))
    side(1, (-64, 38), (-64, 43), (-43, 62), (-43, 55))
    side(1, (-56, 38), (-42, 51), (-42, 44), (-49, 38))
    top(5, (-85, 34), (-85, 46), (10, 46), (28, 36))
    top(255, (-85, 48), (-85, 51), (3, 51), (8, 48))
    rear(7, (7, 80), (51, 80), (51, 87), (13, 87))


def phantomx(top, side, rear):
    # Let the copper on the hubs run up the spats and around the service hatches.
    side(19, (-194, 39), (-120, 39), (-114, 46), (-163, 46))
    side(255, (-193, 42), (-160, 49), (-113, 49), (-111, 52), (-158, 52))
    side(203, (-158, 55), (-109, 55), (-105, 60))
    top(15, (139, 42), (139, 31), (153, 34), (198, 38))
    top(254, (140, 27), (140, 30), (193, 36))
    top(255, (-195, 45), (-195, 48), (-163, 46), (-163, 42))


def bulldog(top, side, rear):
    # Echo the cut through the side pipes in the strobes on the flanks.
    side(9, (-48, 48), (68, 47), (62, 38), (-48, 39))
    for x in (-45, -36, -27):
        side(255, (x, 40), (x + 4, 40), (x + 8, 46), (x + 4, 46))
    side(255, (-20, 41), (-17, 45), (57, 42))
    for x in (-209, -199, -189):
        side(8, (x, 58), (x + 5, 58), (x + 13, 78), (x + 8, 78))
    # Recess along the outside of the two existing white racing stripes.
    top(16, (75, 39), (213, 39), (231, 36), (75, 36))


def spectre(top, side, rear):
    # Fine warm inlays on the black bonnet and the long tail.
    top(222, (126, 42), (126, 39), (187, 34), (196, 28), (188, 36))
    top(220, (-229, 55), (-169, 65), (-154, 64), (-168, 62))
    side(207, (-222, 66), (-195, 69), (-172, 69), (-185, 66))


def kestrel(top, side, rear):
    # Forked centre stripe ending before the nose mark. Twin spines behind the hoops.
    top(3, (83, 0), (83, 15), (116, 15), (167, 0))
    top(255, (85, 6), (85, 10), (110, 10), (149, 2), (108, 6))
    top(23, (-182, 44), (-112, 46), (-112, 52), (-164, 49))
    side(255, (14, 48), (45, 45), (65, 45), (57, 49))


def vanta(top, side, rear):
    # Stealth wedge. Double-cut tips run from the hood vents towards the nose.
    top(8, (126, 12), (126, 36), (159, 33), (193, 9), (162, 16))
    top(255, (127, 8), (127, 11), (159, 14))
    side(255, (-201, 60), (-187, 68), (-172, 68), (-179, 64))
    side(241, (-199, 53), (-187, 60), (-177, 60), (-185, 56))


def novazero(top, side, rear):
    # Keep the three-colour prototype intact. Add a split timing mark on the door.
    side(4, (-35, 43), (-27, 56), (9, 54), (-1, 43))
    side(255, (-30, 45), (-24, 54), (-18, 54), (-24, 45))
    side(255, (-19, 45), (-13, 53), (-8, 53), (-14, 45))
    side(13, (6, 43), (16, 54), (23, 53), (14, 43))
    top(12, (-205, 44), (-120, 45), (-114, 53), (-141, 49))


DESIGNS = {f.__name__: f for f in (
    hexrunner, ironclad, aurora, sparrow, phantomx, bulldog, spectre, kestrel, vanta, novazero
)}


def coverage(size, cells):
    """Use the same half-car projections as bake_gaps. Average 8x8 subpixels per cm."""
    alpha = Image.new("L", size, 128)
    scale = 8
    for car, index in cells.items():
        if car not in DESIGNS:
            continue
        tile = Image.new("L", (592 * scale, 256 * scale), 128)
        draw = ImageDraw.Draw(tile)

        def plane(dx, dy, w, h):
            def polygon(value, *points):
                assert 1 <= value <= 255
                assert all(0 <= x + dx <= w and 0 <= y + dy <= h for x, y in points)
                draw.polygon([((x + dx) * scale, (y + dy) * scale) for x, y in points], fill=value)
            return polygon

        DESIGNS[car](plane(240, 0, 480, 110), plane(240, 110, 480, 254), plane(480, -35, 590, 110))
        alpha.paste(tile.resize((592, 256), Image.Resampling.BOX), (index % 3 * 592, index // 3 * 256))
    return alpha
