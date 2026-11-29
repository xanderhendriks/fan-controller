"""
cutting_template.py - 1:1 cutting template for the rear exhaust grille.

Writes ./out/rear_exhaust_grille_cutting_template.pdf (and .svg), A4 landscape,
true scale when printed at 100 %. The grille's dimensions come from
rear_exhaust_grille.py, so the template always matches the part.

Square hole, sawn by hand along the full perimeter. Nothing may go outside the line (the
flange has to cover any damage to the white veneer), so drilled holes can only touch the
line, never shorten the sawing; they are just saw entry points: one in each corner, 0.5 mm
inside both lines.

Run:  python cutting_template.py
"""

import math
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))          # mechanical/, for template_canvas

from rear_exhaust_grille import CLIP_W, CLIP_X, FLANGE, FLANGE_R, FLANGE_T, OUT, RIM, RIM_TOP
from template_canvas import PAGE_H, PAGE_W, REVISION, Canvas

# ---- grille outlines (half sizes, mm, centred on the grille) ---------------------------
FLANGE_H = FLANGE / 2
RIM_H = RIM / 2
PANEL_T = RIM_TOP - FLANGE_T     # back panel thickness the rim is made for

# ---- template-only numbers -------------------------------------------------------------
CUT = RIM_H + 0.25            # 0.25 mm per side for a snug fit
SAW_D = 10.0                  # saw entry holes
SAW_R = SAW_D / 2
HOLE_C = CUT - SAW_R - 0.5    # 0.5 mm inside both lines
SAW_LEN = 2 * CUT
CLIPS = [(x, y) for x in CLIP_X for y in (-1, 1)]
CLIP_MARK = 2.5               # depth of the clip marks past the cut line

CX, CY = 95.0, PAGE_H / 2     # grille centre on the page; notes go to the right


def P(x, y):
    return (x + CX, y + CY)


def rounded_square(h, r, n=12):
    pts = []
    for cx, cy, a0 in ((h - r, -h + r, -90), (h - r, h - r, 0), (-h + r, h - r, 90), (-h + r, -h + r, 180)):
        for i in range(n + 1):
            a = math.radians(a0 + 90 * i / n)
            pts.append(P(cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts


def square(h):
    return [P(-h, -h), P(h, -h), P(h, h), P(-h, h)]


def build():
    c = Canvas()
    RED, DRED, GREY, DARK, BLUE = (0.85, 0.0, 0.0), (0.55, 0.0, 0.0), (0.55, 0.55, 0.55), (0.15, 0.15, 0.15), \
        (0.1, 0.35, 0.8)

    c.path(rounded_square(FLANGE_H, FLANGE_R), width=0.25, color=GREY, dash=(3, 1.5))
    c.path(square(CUT), width=0.25, color=RED)                       # the finished square hole

    # corner saw entry holes
    for sx in (-1, 1):
        for sy in (-1, 1):
            p = P(sx * HOLE_C, sy * HOLE_C)
            c.circle(p, SAW_R, width=0.35, color=DRED)
            c.line((p[0] - 2, p[1]), (p[0] + 2, p[1]), width=0.2, color=DARK)
            c.line((p[0], p[1] - 2), (p[0], p[1] + 2), width=0.2, color=DARK)
            c.text((p[0] - sx * 7 - (6 if sx > 0 else 0), p[1] - sy * 9 - 1), f"Ø{SAW_D:.0f}", size=3.0,
                   color=DRED, bold=True)

    # saw cuts: the full square
    s = CUT
    for a, b in (((-s, -CUT), (s, -CUT)), ((CUT, -s), (CUT, s)), ((s, CUT), (-s, CUT)), ((-CUT, s), (-CUT, -s))):
        c.line(P(*a), P(*b), width=1.0, color=RED)
        for ex, ey in (a, b):
            nx, ny = (0, 1) if abs(ey) == CUT else (1, 0)
            c.line(P(ex - 2.5 * nx, ey - 2.5 * ny), P(ex + 2.5 * nx, ey + 2.5 * ny), width=0.3, color=RED)
    c.text(P(0, CUT - 5.5), f"SAW {SAW_LEN:.1f}", size=3.0, color=RED, anchor="middle", bold=True)
    c.text(P(0, -CUT + 2.5), f"SAW {SAW_LEN:.1f}", size=3.0, color=RED, anchor="middle", bold=True)
    c.text(P(-CUT + 2.0, 8.0), "SAW", size=2.8, color=RED, bold=True)
    c.text(P(-CUT + 2.0, 4.0), f"{SAW_LEN:.1f}", size=2.8, color=RED, bold=True)
    c.text(P(CUT - 2.0, 8.0), "SAW", size=2.8, color=RED, anchor="end", bold=True)
    c.text(P(CUT - 2.0, 4.0), f"{SAW_LEN:.1f}", size=2.8, color=RED, anchor="end", bold=True)

    # clip positions: keep these bits of edge clean and straight
    for x, sy in CLIPS:
        y0 = sy * CUT
        pts = [P(x - CLIP_W / 2, y0), P(x + CLIP_W / 2, y0), P(x + CLIP_W / 2, y0 + sy * CLIP_MARK),
               P(x - CLIP_W / 2, y0 + sy * CLIP_MARK)]          # barb overlap on the wood
        c.path(pts, width=0.3, color=BLUE)
    c.text(P(0, CUT - 11.0), "blue = snap clips (keep edge clean here)", size=2.4, color=BLUE, anchor="middle")

    # centre lines
    for a, b in (((-FLANGE_H - 8, 0), (-CUT + 14, 0)), ((CUT - 14, 0), (FLANGE_H + 8, 0)),
                 ((0, -FLANGE_H - 8), (0, -CUT + 8)), ((0, CUT - 15), (0, FLANGE_H + 8))):
        c.line(P(*a), P(*b), width=0.25, color=DARK, dash=(6, 1.5, 1, 1.5))

    # dimensions below / right of the flange
    a, b = P(-CUT, -FLANGE_H - 6), P(CUT, -FLANGE_H - 6)
    c.line(a, b, width=0.2, color=RED)
    for p in (a, b):
        c.line((p[0], p[1] - 1.5), (p[0], p[1] + 1.5), width=0.2, color=RED)
        c.line((p[0], p[1]), (p[0], P(0, -CUT)[1]), width=0.1, color=RED, dash=(1, 1))
    c.text((CX, a[1] + 0.8), f"SQUARE HOLE {2 * CUT:.1f} x {2 * CUT:.1f} mm", size=3.0, color=RED,
           anchor="middle", bold=True)
    a, b = P(-HOLE_C, -FLANGE_H - 12), P(HOLE_C, -FLANGE_H - 12)
    c.line(a, b, width=0.2, color=DARK)
    for p in (a, b):
        c.line((p[0], p[1] - 1.2), (p[0], p[1] + 1.2), width=0.2, color=DARK)
    c.text((CX, a[1] + 0.8), f"entry hole centres {2 * HOLE_C:.1f}", size=2.6, color=DARK, anchor="middle")
    a, b = P(FLANGE_H + 5, -CUT), P(FLANGE_H + 5, CUT)
    c.line(a, b, width=0.2, color=RED)
    for p in (a, b):
        c.line((p[0] - 1.5, p[1]), (p[0] + 1.5, p[1]), width=0.2, color=RED)
    c.text((a[0] + 1.5, CY - 1.0), f"{2 * CUT:.1f}", size=2.8, color=RED, bold=True)

    notes = [
        ("CUTTING TEMPLATE", 5.0, True, DARK),
        ("Rear exhaust grille (rear_exhaust_grille)", 3.2, True, DARK),
        ("", 0.5, False, DARK),
        ("1:1 - print at 100 % / 'Actual size',", 2.8, False, DARK),
        ("no 'fit to page'. Check both scale bars.", 2.8, False, DARK),
        ("", 0.5, False, DARK),
        ("1. Prick the 4 corners and the 4 hole centres", 2.8, True, DARK),
        ("   through the paper. Score the lines with a", 2.8, False, DARK),
        ("   knife first to stop the veneer chipping.", 2.8, False, DARK),
        (f"2. Drill the 4 Ø{SAW_D:.0f} saw entry holes (they stay", 2.8, True, DRED),
        ("   0.5 mm inside the lines).", 2.8, False, DARK),
        (f"3. Saw the 4 red lines ({SAW_LEN:.1f} mm each) with a", 2.8, True, RED),
        ("   pad / keyhole saw from the holes, on the", 2.8, False, DARK),
        ("   waste (inside) of the line. Square up the", 2.8, False, DARK),
        ("   corners; the centre drops out.", 2.8, False, DARK),
        (f"4. Rasp / file to a snug fit: hole {2 * CUT:.1f},", 2.8, True, DARK),
        (f"   grille rim {RIM:.0f}. Push the grille in from", 2.8, False, DARK),
        (f"   outside; {len(CLIPS)} clips snap behind the {PANEL_T:.0f} mm", 2.8, False, DARK),
        ("   panel (top and bottom edges).", 2.8, False, DARK),
        ("", 0.5, False, DARK),
        (f"Grey dashed = flange {FLANGE:.0f} x {FLANGE:.0f}: covers {FLANGE_H - CUT:.2f} mm", 2.6, False, GREY),
        ("of veneer around the hole.", 2.6, False, GREY),
        ("Top = either way; the grille is symmetric.", 2.6, False, GREY),
    ]
    x, y = 190.0, PAGE_H - 18
    for s_, size, bold, col in notes:
        if s_:
            c.text((x, y), s_, size=size, color=col, bold=bold)
        y -= size + 1.9

    # scale check bars
    x0, y0 = 190.0, 22.0
    c.line((x0, y0), (x0 + 100, y0), width=0.4, color=DARK)
    for i in range(11):
        c.line((x0 + 10 * i, y0), (x0 + 10 * i, y0 + (2.5 if i % 5 == 0 else 1.5)), width=0.2, color=DARK)
    c.text((x0, y0 - 4.5), "must measure 100.0 mm", size=3.0, color=DARK)
    vx, vy = 290.0, 32.0
    c.line((vx, vy), (vx, vy + 50), width=0.4, color=DARK)
    for i in range(6):
        c.line((vx, vy + 10 * i), (vx - (2.5 if i % 5 == 0 else 1.5), vy + 10 * i), width=0.2, color=DARK)
    c.text((vx - 3.0, vy + 24), "50.0 mm", size=3.0, color=DARK, anchor="end")
    c.text((PAGE_W - 10, 4), f"rear_exhaust_grille - {REVISION}", size=2.4, color=GREY, anchor="end")
    return c


if __name__ == "__main__":
    pdf = build().write(OUT, "rear_exhaust_grille_cutting_template")
    print(f"square hole {2 * CUT:.1f} mm, saw {SAW_LEN:.1f} x 4 -> {pdf.name}")
