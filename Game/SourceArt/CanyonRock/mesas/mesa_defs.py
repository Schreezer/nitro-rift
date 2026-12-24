"""Hero mesa / butte definitions (metres, base centre at the origin, z = 0 ground).
Every column top, zone edge and scale step sits on a 4 m / 12 m strata boundary so ledges match the world-Z bands.
zones: (z_from, z_to, formation, amp_lo, amp_hi, slope_rate)
   ledgy = thin-bedded, ledge + tread + soffit on every band boundary (3/4/7/8/11/12 m)
   cliff = massive cross-bedded sandstone: near-vertical, 12 m blocky fracture panels, deep joints
   slope = soft formation leaning back (slope_rate x soft-band thickness, cumulative), small ledges
Footprint 'rot' in degrees. Elongated pieces run along X; turn them freely in UE (strata are world-Z)."""

PREFIX = "SM_Canyon_Mesa_"


def alt(k, z):          # alternate full / lite ledge sets per 12 m period in ledgy zones
    return k % 2 == 1


def every3(k, z):
    return k % 3 == 2


HIFREQ = [(6, 0.035, 0.7), (9, 0.022, 2.3), (13, 0.012, 4.1)]

MESAS = [
    dict(name="Anvil", seed=11, budget=36000,
         title="flat-topped mesa: thick overhanging caprock, massive cliff over ledgy and slope formations",
         columns=[dict(shape=dict(kind="ellipse", a=74, b=46, n=2.7, rot=8, fbm=0.13,
                                  lobes=[(2, 0.06, 0.4), (3, 0.05, 1.3), (5, 0.04, 2.0)] + HIFREQ),
                       top=84, scale=[(0, 1.0), (84, 0.97)],
                       zones=[(0, 36, "slope", 0.5, 1.0, 0.6), (36, 72, "cliff", 0.6, 1.2, 0.0),
                              (72, 84, "ledgy", 0.8, 1.4, 0.0)],
                       talus=dict(h=10, hmin=7, reach=1.8, cone=0.5), undercut=(36.0, 40.0, 2.4),
                       joints=14, channels=4, bays=3, alcoves=4, cap_amp=1.5, cap_under=1.8, spacing=3.0)],
         blocks=dict(n=170, size=(1.0, 10.0), scree=528)),
    dict(name="Sentinel", seed=23, budget=30000,
         title="slender butte (needle) with a caprock hat over a waisted neck",
         columns=[dict(shape=dict(kind="ellipse", a=16, b=12.5, n=2.3, rot=-15, fbm=0.12,
                                  lobes=[(3, 0.06, 0.2), (5, 0.04, 1.4), (7, 0.02, 0.3)]),
                       top=132, scale=[(0, 1.0), (48, 1.0), (96, 0.94), (114, 0.82), (118.5, 1.0), (132, 1.0)],
                       zones=[(0, 48, "slope", 0.4, 0.9, 0.42), (48, 96, "cliff", 0.5, 1.0, 0.0),
                              (96, 120, "ledgy", 0.5, 1.0, 0.0), (120, 132, "cliff", 0.5, 0.9, 0.0)],
                       talus=dict(h=10, hmin=7, reach=1.8, cone=0.4, lump=0.7), undercut=(48.0, 51.0, 1.2),
                       retreat=0.6, ret_lambda=18.0,
                       # asymmetric stepped base with a collapsed sector (concentric rings read as a vase)
                       inset_var=dict(amp=0.5, ph1=35, ph2=120, collapse=(-125, 70, 0.15)),
                       joints=6, channels=2, alcoves=1, channel_w=0.6, channel_scale=0.45, joint_scale=0.6,
                       blocky_max=0.9, cap_amp=0.9, cap_under=0.8, facet=(4.0, 9.0), facet_jitter=0.6,
                       spacing=1.6, talus_win=6.0)],
         blocks=dict(n=80, size=(0.8, 6.0), scree=336)),
    dict(name="Terrace", seed=37, budget=39000,
         title="stepped mesa, three tiers with debris-covered treads",
         columns=[dict(shape=dict(kind="ellipse", a=86, b=60, n=2.2, fbm=0.12, lobes=[(2, 0.05, 1.0), (3, 0.04, 0.3)] + HIFREQ),
                       top=36, scale=[(0, 1.0), (36, 1.0)], talus=dict(h=8, hmin=6, reach=1.7, cone=0.5),
                       zones=[(0, 12, "slope", 0.4, 0.9, 0.5), (12, 36, "cliff", 0.6, 1.2, 0.0)],
                       undercut=(16.0, 19.0, 1.8), cap_bump=0.2, joints=10, channels=3, bays=2, alcoves=3, spacing=3.4),
                  dict(center=(6, -4), z0=36, sink=1.0,
                       shape=dict(kind="ellipse", a=64, b=42, n=2.4, rot=-6, fbm=0.12, lobes=[(3, 0.05, 2.0)] + HIFREQ),
                       top=72, scale=[(36, 1.03), (72, 0.98)], talus=dict(h=5, hmin=3.5, reach=1.6, cone=0.4, lump=0.4),
                       zones=[(36, 48, "ledgy", 0.8, 1.5, 0.0), (48, 72, "cliff", 0.6, 1.2, 0.0)], retreat=0.8,
                       cap_bump=0.2, joints=8, channels=2, bays=2, bay_w=(10.0, 16.0), bay_d=(5.0, 9.0), alcoves=2,
                       spacing=3.2),
                  dict(center=(12, -2), z0=72, sink=1.0,
                       shape=dict(kind="ellipse", a=40, b=27, n=2.6, rot=10, fbm=0.12, lobes=[(2, 0.05, 0.7), (5, 0.04, 1.0)]),
                       top=108, scale=[(72, 1.03), (108, 0.97)], talus=dict(h=5, hmin=3.5, reach=1.6, cone=0.4, lump=0.4),
                       zones=[(72, 84, "slope", 0.4, 0.8, 0.25), (84, 108, "cliff", 0.6, 1.1, 0.0)], retreat=0.7,
                       joints=6, channels=2, bays=1, bay_w=(8.0, 12.0), bay_d=(4.0, 7.0), alcoves=2, cap_amp=1.3,
                       spacing=2.6)],
         blocks=dict(n=130, size=(1.0, 8.0), scree=432)),
    dict(name="Twins", seed=41, budget=39000,
         title="twin buttes on a shared pedestal",
         columns=[dict(shape=dict(kind="ellipse", a=70, b=38, n=2.4, fbm=0.12, lobes=[(2, 0.05, 0.2), (4, 0.03, 1.1)] + HIFREQ),
                       top=36, scale=[(0, 1.0), (36, 1.0)], talus=dict(h=8, hmin=6, reach=1.7, cone=0.5),
                       zones=[(0, 12, "slope", 0.4, 0.9, 0.5), (12, 36, "ledgy", 0.7, 1.5, 0.0)],
                       undercut=(16.0, 19.0, 1.6), cap_bump=0.15, joints=9, channels=3, bays=2, alcoves=2,
                       spacing=3.2, lite=alt),
                  dict(center=(-30, 3), z0=36, sink=1.0,
                       shape=dict(kind="ellipse", a=21, b=17, n=2.3, rot=10, fbm=0.17, lobes=[(3, 0.06, 0.9), (5, 0.04, 2.2)]),
                       top=120, scale=[(36, 1.0), (108, 0.95), (120, 0.95)], retreat=0.55, ret_lambda=16.0,
                       zones=[(36, 60, "slope", 0.4, 0.8, 0.36), (60, 96, "cliff", 0.5, 1.1, 0.0),
                              (96, 108, "ledgy", 0.6, 1.2, 0.0), (108, 120, "cliff", 0.5, 1.0, 0.0)],
                       talus=dict(h=4, hmin=3, reach=1.3, cone=0.3, lump=0.3), joints=6, channels=2, alcoves=2,
                       inset_var=dict(amp=0.35, ph1=-60, ph2=40, collapse=(150, 45, 0.4)),
                       channel_w=0.7, channel_scale=0.6, joint_scale=0.8, facet=(4.5, 10.0),
                       spacing=2.0, talus_win=6.0, lite=alt),
                  dict(center=(28, -4), z0=36, sink=1.0,
                       shape=dict(kind="ellipse", a=17, b=14, n=2.4, rot=25, fbm=0.17, lobes=[(2, 0.06, 2.1), (5, 0.04, 0.4)]),
                       top=96, scale=[(36, 1.0), (96, 0.95)], retreat=0.55, ret_lambda=16.0,
                       zones=[(36, 60, "slope", 0.4, 0.8, 0.32), (60, 84, "cliff", 0.5, 1.1, 0.0),
                              (84, 96, "ledgy", 0.6, 1.2, 0.0)],
                       talus=dict(h=4, hmin=3, reach=1.3, cone=0.3, lump=0.3), joints=5, channels=2, alcoves=1,
                       inset_var=dict(amp=0.35, ph1=100, ph2=-30),
                       channel_w=0.7, channel_scale=0.6, joint_scale=0.8, facet=(4.5, 10.0),
                       spacing=2.0, talus_win=6.0, lite=alt)],
         blocks=dict(n=120, size=(1.0, 7.5), scree=408)),
    dict(name="Fin", seed=53, budget=39000,
         title="eroded sandstone fin: serrated wall of fused pinnacles on a long plinth",
         columns=[dict(shape=dict(kind="ellipse", a=88, b=18, n=3.2, fbm=0.06, lobes=[(3, 0.03, 0.5), (7, 0.03, 1.2)]),
                       top=24, scale=[(0, 1.0), (24, 1.0)], talus=dict(h=7, hmin=5, reach=1.8, cone=0.5),
                       zones=[(0, 12, "slope", 0.4, 0.9, 0.3), (12, 24, "ledgy", 0.7, 1.4, 0.0)], retreat=0.5,
                       cap_bump=0.1, joints=8, channels=4, alcoves=2, spacing=3.4, talus_win=10.0, lite=alt)] +
                 [dict(center=(cx, cy), z0=24, sink=1.0, shape=dict(kind="ellipse", a=a, b=b, n=2.3, rot=r, fbm=0.1,
                                                                    lobes=[(3, 0.05, cx * 0.1), (5, 0.035, cx * 0.07)]),
                       top=top, scale=[(24, 1.08), (top, 0.94)], talus=dict(h=3, hmin=2.2, reach=1.0, cone=0.2, lump=0.2),
                       retreat=0.45, ret_lambda=14.0,
                       zones=[(24, 36, "ledgy", 0.6, 1.3, 0.0), (36, top, "cliff", 0.5, 1.1, 0.0)],
                       joints=4, channels=1, alcoves=1 if top > 50 else 0, channel_w=0.6, channel_scale=0.5, cap_amp=0.6,
                       joint_scale=0.7, facet=(4.0, 9.0), facet_jitter=0.7, spacing=2.0, talus_win=5.0)
                  for (cx, cy, a, b, r, top) in [(-64, 1.0, 17, 10.5, 4, 52), (-38, -1.0, 17, 11.5, -3, 72),
                                                 (-12, 1.5, 16, 11.0, 2, 64), (14, -0.5, 18, 11.5, -4, 68),
                                                 (42, 1.0, 17, 10.5, 3, 56), (66, -1.0, 14, 9.0, -2, 40)]],
         blocks=dict(n=130, size=(0.9, 7.0), scree=408)),
    dict(name="Broken", seed=67, budget=39000,
         title="broad table with a collapsed flank (fresh scar, landslide cone, giant blocks)",
         columns=[dict(shape=dict(kind="ellipse", a=108, b=64, n=2.8, rot=-4, fbm=0.12,
                                  lobes=[(2, 0.05, 2.2), (3, 0.04, 0.6), (5, 0.03, 1.9)] + HIFREQ),
                       top=60, scale=[(0, 1.0), (60, 0.98)],
                       zones=[(0, 24, "slope", 0.5, 1.0, 0.55), (24, 48, "cliff", 0.6, 1.2, 0.0),
                              (48, 60, "ledgy", 0.8, 1.4, 0.0)],
                       talus=dict(h=8, hmin=6, reach=1.7, cone=0.55), undercut=(24.0, 27.0, 2.0),
                       scar=dict(frac=0.74, w=100, d=15, z=6, talus_extra=20, reach=0.8),
                       joints=12, channels=4, bays=3, alcoves=4, cap_amp=1.3, spacing=3.2)],
         blocks=dict(n=150, size=(1.0, 8.0), scree=480, scar_big=28, scar_size=(4.0, 11.0))),
    dict(name="Prow", seed=79, budget=39000,
         title="tall wedge mesa with a knife-edge prow",
         columns=[dict(shape=dict(kind="poly", pts=[(118, 2), (46, 23), (-20, 40), (-58, 26), (-66, -6), (-40, -36),
                                                    (10, -34), (64, -11)], fbm=0.07),
                       top=144, scale=[(0, 1.0), (36, 1.0), (144, 0.94)],
                       zones=[(0, 36, "slope", 0.4, 0.9, 0.55), (36, 48, "ledgy", 0.8, 1.6, 0.0),
                              (48, 96, "cliff", 0.6, 1.2, 0.0), (96, 108, "ledgy", 0.8, 1.5, 0.0),
                              (108, 132, "cliff", 0.6, 1.2, 0.0), (132, 144, "ledgy", 0.7, 1.3, 0.0)],
                       talus=dict(h=12, hmin=8, reach=1.7, cone=0.5), undercut=(36.0, 40.0, 2.2),
                       joints=14, channels=4, bays=3, alcoves=5, cap_amp=1.4, cap_under=1.6, spacing=3.0, joint_p=0.4)],
         blocks=dict(n=170, size=(1.0, 10.0), scree=528)),
]


# ---------------------------------------------------------------------------------------------- round 7 restyle
# Three parts, as in the reference photos: a sheer jointed cap, a little ledge, then a long apron of fallen rock at about
# 35 degrees that takes the lower quarter to third of the height. The stepped "slope" flare hides under it.
APRON = {"Anvil": 27.0, "Sentinel": 34.0, "Terrace": 17.0, "Twins": 18.0, "Fin": 13.0, "Broken": 21.0, "Prow": 36.0}
for _m in MESAS:
    for _i, _c in enumerate(_m["columns"]):
        _t = _c.get("talus")
        _h = _c["top"] - _c.get("z0", 0.0)
        if _t:
            if _i == 0:
                _t.update(h=APRON[_m["name"]], hmin=APRON[_m["name"]] * 0.62, reach=1.32, p=1.28, ribs=2.2, lump=1.1,
                          var=0.45, hmax=1.45)
            else:
                _t.update(h=max(_t["h"], 0.2 * _h), hmin=max(_t["hmin"], 0.12 * _h), reach=1.15, p=1.25, ribs=1.0)
        _c["zones"] = [(a, b, z, lo * 0.8, hi * 0.8, r * 0.45) for a, b, z, lo, hi, r in _c["zones"]]
        _c["joints"] = int(round(_c.get("joints", 8) * 2.2))
        _c["cap_amp"] = _c.get("cap_amp", 1.0) * 0.6
        _c["cap_under"] = _c.get("cap_under", 1.2) * 0.6
        _c["flute"] = 1.0 if _c["shape"].get("a", 60) > 40 else (0.75 if _c["shape"].get("a", 60) > 20 else 0.5)
        _c["flute_len"] = 13.0 if _c["shape"].get("a", 60) > 40 else 8.0
    _m["blocks"]["n"] = int(_m["blocks"]["n"] * 1.2)
