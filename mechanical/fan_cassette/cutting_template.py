"""
cutting_template.py - 1:1 cabinet cutting templates for the fan cassette.

Writes ./out/fan_cassette_cutting_template_<variant>.pdf (and .svg), A4 landscape,
true scale when printed at 100 %. The cassette's dimensions come from
fan_cassette.py, so the template always matches the part.

Variants:
  assembled   - no access behind the panel: the cassette goes in from the room side with
                lid and fans fitted, so the hole must clear the lid skirt and M3 heads.
  top_access  - the back of the panel is reachable: the bare cassette goes in from the
                room side, lid + fans are fitted from above. The hole only clears the walls.

Run:  python cutting_template.py
"""

import math
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))          # mechanical/, for template_canvas

from fan_cassette import (BOX_L, BOX_W, FLANGE_HOLE_D, FLANGE_HOLES, FLANGE_MARGIN, FLANGE_R,
                          LID_O, OUT, SIDE_SCREW_X)
from template_canvas import PAGE_H, PAGE_W, REVISION, Canvas

# ---- cassette outlines (mm, cassette coordinates) --------------------------------------
WALL = (0.0, 0.0, BOX_L, BOX_W)
LID = (-LID_O, -LID_O, BOX_L + LID_O, BOX_W + LID_O)            # skirt, the widest part
FLANGE = (-FLANGE_MARGIN, -FLANGE_MARGIN, BOX_L + FLANGE_MARGIN, BOX_W + FLANGE_MARGIN)
CENTRE = ((WALL[0] + WALL[2]) / 2, (WALL[1] + WALL[3]) / 2)

# ---- template-only numbers -------------------------------------------------------------
NOTCH_X = SIDE_SCREW_X                   # lid M3 screw axes
NOTCH_W = 10.0                           # fits pan / cap heads up to Ø6 with margin
NOTCH_DEPTH = 2.5                        # beyond the cut edge; head height <= 3 mm
START_HOLE_D = 10.0
START_HOLES = [(6.0, 6.0), (BOX_L - 6.0, 6.0), (6.0, BOX_W - 6.0), (BOX_L - 6.0, BOX_W - 6.0)]


def grow(r, d):
    return (r[0] - d, r[1] - d, r[2] + d, r[3] + d)


def size(r):
    return r[2] - r[0], r[3] - r[1]


VARIANTS = {
    # 0.8 mm per side over the lid skirt, plus M3 notches
    "assembled": dict(cut=grow(LID, 0.8), notches=True),
    # 1.0 mm per side over the walls (nothing sticks out above the flange)
    "top_access": dict(cut=grow(WALL, 1.0), notches=False),
}

# ---- page -----------------------------------------------------------------------------
DX = PAGE_W / 2 - CENTRE[0]
DY = PAGE_H / 2 - CENTRE[1]


def P(x, y):
    """Cassette coords -> page coords (mm, origin bottom-left, y up)."""
    return (x + DX, y + DY)


def rect_pts(r):
    x0, y0, x1, y1 = r
    return [P(x0, y0), P(x1, y0), P(x1, y1), P(x0, y1)]


def rounded_rect_pts(r, rad, n=12):
    x0, y0, x1, y1 = r
    pts = []
    for cx, cy, a0 in ((x1 - rad, y0 + rad, -90), (x1 - rad, y1 - rad, 0),
                       (x0 + rad, y1 - rad, 90), (x0 + rad, y0 + rad, 180)):
        for i in range(n + 1):
            a = math.radians(a0 + 90 * i / n)
            pts.append(P(cx + rad * math.cos(a), cy + rad * math.sin(a)))
    return pts


def cut_outline_pts(cut, notches):
    if not notches:
        return rect_pts(cut)
    x0, y0, x1, y1 = cut
    h = NOTCH_W / 2
    pts = [(x0, y0)]
    for nx in NOTCH_X:                                   # bottom edge, left -> right
        pts += [(nx - h, y0), (nx - h, y0 - NOTCH_DEPTH), (nx + h, y0 - NOTCH_DEPTH), (nx + h, y0)]
    pts += [(x1, y0), (x1, y1)]
    for nx in reversed(NOTCH_X):                         # top edge, right -> left
        pts += [(nx + h, y1), (nx + h, y1 + NOTCH_DEPTH), (nx - h, y1 + NOTCH_DEPTH), (nx - h, y1)]
    pts.append((x0, y1))
    return [P(*p) for p in pts]


def dim_h(c, xa, xb, y, label, color):
    """Horizontal dimension between cassette x-coords xa..xb at cassette y."""
    a, b = P(xa, y), P(xb, y)
    c.line(a, b, width=0.2, color=color)
    for p in (a, b):
        c.line((p[0], p[1] - 1.5), (p[0], p[1] + 1.5), width=0.2, color=color)
    c.text(((a[0] + b[0]) / 2, a[1] + 1.0), label, size=3.2, color=color, anchor="middle", bold=True)


def dim_v(c, x, ya, yb, label, color):
    a, b = P(x, ya), P(x, yb)
    c.line(a, b, width=0.2, color=color)
    for p in (a, b):
        c.line((p[0] - 1.5, p[1]), (p[0] + 1.5, p[1]), width=0.2, color=color)
    c.text((a[0] - 1.5, (a[1] + b[1]) / 2 - 1.2), label, size=3.2, color=color, anchor="end", bold=True)


def build(name):
    CUT, notches = VARIANTS[name]["cut"], VARIANTS[name]["notches"]
    c = Canvas()
    RED, BLUE, GREY, DARK = (0.85, 0.0, 0.0), (0.1, 0.35, 0.8), (0.55, 0.55, 0.55), (0.15, 0.15, 0.15)
    cw, ch = size(CUT)
    lw, lh = size(LID)
    ww, wh = size(WALL)
    fw, fh = size(FLANGE)
    edge = CUT[0] - FLANGE_HOLES[0][0]           # flange screw centre -> cut edge

    # reference outlines
    c.path(rounded_rect_pts(FLANGE, FLANGE_R), width=0.25, color=GREY, dash=(3, 1.5))
    c.path(rect_pts(WALL), width=0.2, color=GREY, dash=(0.6, 1.2))
    if notches:
        c.path(rect_pts(LID), width=0.3, color=BLUE, dash=(2, 1))

    # the cut line
    c.path(cut_outline_pts(CUT, notches), width=0.6, color=RED)

    # centre lines
    for a, b in (((CUT[0] - 10, CENTRE[1]), (CUT[0] + 15, CENTRE[1])),     # centre ticks to align
                 ((CUT[2] - 15, CENTRE[1]), (CUT[2] + 10, CENTRE[1])),     # with marks on the panel
                 ((CENTRE[0], CUT[1] - 10), (CENTRE[0], CUT[1] + 15)),
                 ((CENTRE[0], CUT[3] - 15), (CENTRE[0], CUT[3] + 10))):
        c.line(P(*a), P(*b), width=0.25, color=DARK, dash=(6, 1.5, 1, 1.5))

    # flange screw positions
    for h in FLANGE_HOLES:
        p = P(*h)
        c.circle(p, FLANGE_HOLE_D / 2, width=0.25, color=DARK)
        c.line((p[0] - 3.5, p[1]), (p[0] + 3.5, p[1]), width=0.15, color=DARK)
        c.line((p[0], p[1] - 3.5), (p[0], p[1] + 3.5), width=0.15, color=DARK)

    # jigsaw start holes (waste side)
    for h in START_HOLES:
        c.circle(P(*h), START_HOLE_D / 2, width=0.2, color=RED, dash=(1, 1))

    # dimensions
    dim_h(c, CUT[0], CUT[2], CENTRE[1] + 30, f"CUT {cw:.0f} mm", RED)
    dim_v(c, 232.0, CUT[1], CUT[3], f"CUT {ch:.0f} mm", RED)
    if notches:
        nx = NOTCH_X[0]
        c.text(P(nx - 4.5, CUT[1] + 6.0), f"notch {NOTCH_W:.0f} x {NOTCH_DEPTH:.1f}", size=2.4, color=RED)
        c.text(P(nx - 4.5, CUT[1] + 2.5), f"(lid M3 head) @ {nx - CUT[0]:.0f} from corner", size=2.4,
               color=RED)

    # notes inside the waste area
    if notches:
        body = [
            ("ASSEMBLED: cassette with lid + fans goes in from the room side.", 3.0, True, DARK),
            (f"Cut on the RED line: {cw:.0f} x {ch:.0f} mm, SQUARE corners (lid corners are sharp),", 3.0, False, RED),
            ("plus 4 notches for the lid M3 screw heads. Keep the saw kerf on the waste (inside).", 3.0, False, RED),
            (f"Blue dashed = lid skirt {lw:.1f} x {lh:.1f} (widest part, must pass through).", 2.8, False, BLUE),
        ]
        screws = [
            (f"Crosshairs = flange screw holes, only ~{edge:.0f} mm from the cut edge: drill pilots", 2.8, False, DARK),
            ("through the fitted flange (Ø2.5), 3.5 mm countersunk screws + a bead of adhesive.", 2.8, False, DARK),
        ]
    else:
        body = [
            ("TOP ACCESS: bare cassette in from the room side, lid + fans fitted from above.", 3.0, True, DARK),
            (f"Cut on the RED line: {cw:.0f} x {ch:.0f} mm, SQUARE corners (wall corners are sharp).", 3.0, False, RED),
            ("1 mm clearance per side over the walls. Keep the saw kerf on the waste (inside).", 3.0, False, RED),
            (f"The lid ({lw:.1f} x {lh:.1f}) does NOT fit through this hole - fit it from above.", 2.8, False, DARK),
        ]
        screws = [
            (f"Crosshairs = flange screw holes, {edge:.0f} mm from the cut edge: 4 mm countersunk", 2.8, False, DARK),
            ("wood screws, pilot Ø2.5 (Ø3 in hardwood) drilled through the fitted flange.", 2.8, False, DARK),
        ]
    notes = [
        ("CUTTING TEMPLATE - fan cassette (fan_cassette)", 4.2, True, DARK),
        ("1:1 - print at 100 % / 'Actual size', no 'fit to page'. Check the 100 mm bar first.", 3.0, False, DARK),
    ] + body + [
        (f"Grey dotted = walls {ww:.0f} x {wh:.0f}.  Grey dashed = flange {fw:.0f} x {fh:.0f}, "
         f"R{FLANGE_R:.0f} (covers the cut edge).", 2.8, False, GREY),
    ] + screws + [
        (f"Dashed red circles = optional Ø{START_HOLE_D:.0f} jigsaw start holes in the waste.", 2.8, False, DARK),
    ]
    y = CENTRE[1] + 24
    for s, size_, bold, col in notes:
        c.text(P(CENTRE[0], y), s, size=size_, color=col, anchor="middle", bold=bold)
        y -= size_ + 2.2

    c.text(P(CENTRE[0], CUT[3] - 20), "cable side (lid cable slot)", size=2.6, color=GREY, anchor="middle")

    # scale check bars (bottom margin)
    x0, y0 = 20.0, 9.0
    c.line((x0, y0), (x0 + 100, y0), width=0.4, color=DARK)
    for i in range(11):
        t = 2.5 if i % 5 == 0 else 1.5
        c.line((x0 + 10 * i, y0), (x0 + 10 * i, y0 + t), width=0.2, color=DARK)
    c.text((x0 + 102, y0 - 0.8), "must measure 100.0 mm", size=3.0, color=DARK)
    vx, vy = P(14.0, 40.0)                       # inside the waste area
    c.line((vx, vy), (vx, vy + 50), width=0.4, color=DARK)
    for i in range(6):
        c.line((vx, vy + 10 * i), (vx + (2.5 if i % 5 == 0 else 1.5), vy + 10 * i), width=0.2, color=DARK)
    c.text((vx + 2.5, vy + 24), "50.0 mm", size=3.0, color=DARK)
    c.text((PAGE_W - 20, 4), f"fan_cassette {name} - {REVISION}", size=2.4, color=GREY, anchor="end")
    return c


if __name__ == "__main__":
    for name in VARIANTS:
        pdf = build(name).write(OUT, f"fan_cassette_cutting_template_{name}")
        cw, ch = size(VARIANTS[name]["cut"])
        print(f"{name:10s} cut {cw:.0f} x {ch:.0f} mm -> {pdf.name}")
