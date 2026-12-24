"""The kit: every piece with its seed and tri target (LOD0 budget 15k per segment, contract)."""
import cliff_lib as CL

P = CL.Piece


def kit():
    return [
        P("SM_Canyon_Cliff_30m_P15_A", "straight", 11, L=30, cls="P15", target=9000),
        P("SM_Canyon_Cliff_40m_P30_A", "straight", 23, L=40, cls="P30", target=13000),
        P("SM_Canyon_Cliff_20m_P30_B", "straight", 37, L=20, cls="P30", target=8000,
          style=dict(buttress=1.0, overhang=0.7, massive=2.2, scars=1.5)),
        P("SM_Canyon_Cliff_40m_P60_A", "straight", 41, L=40, cls="P60", target=14000),
        P("SM_Canyon_Cliff_30m_P15toP30_A", "transition", 53, L=30, cls_low="P15", cls_high="P30", target=11000),
        P("SM_Canyon_Cliff_40m_P30toP60_A", "transition", 67, L=40, cls_low="P30", cls_high="P60", target=14000),
        P("SM_Canyon_CliffCorner_30_Concave", "corner", 71, cls="P30", angle_deg=30, R=48.0, concave=True, target=11000),
        P("SM_Canyon_CliffCorner_30_Convex", "corner", 79, cls="P30", angle_deg=30, R=44.0, concave=False, target=11000),
        P("SM_Canyon_CliffCorner_60_Concave", "corner", 83, cls="P30", angle_deg=60, R=36.0, concave=True, target=13500),
        P("SM_Canyon_CliffCorner_60_Convex", "corner", 89, cls="P30", angle_deg=60, R=36.0, concave=False, target=13500),
    ]


def by_name():
    return {p.name: p for p in kit()}
