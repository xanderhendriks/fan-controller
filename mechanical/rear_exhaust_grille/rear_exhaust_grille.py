"""
rear_exhaust_grille.py - build123d port of the Fusion 360 design
"rear_exhaust_grille" (NX Solutions / house): the square exhaust grille in the
cabinet back panel, held by four snap clips, no screws.

Frame matches Fusion: origin at the centre of the grille, Z up from the front
(room-side) face, which is at z = 0. The part prints face-down as modelled.
Units: mm.

Printed part : rear_exhaust_grille

Run:  python rear_exhaust_grille.py
      -> writes ./out/rear_exhaust_grille.step and .stl and shows the part in
         OCP CAD Viewer if ocp_vscode is installed.
"""

from pathlib import Path

from build123d import *

HERE = Path(__file__).resolve().parent
OUT = HERE / "out"

# ------------------------------------------------------------------ flange
FLANGE = 152.0               # square, covers the veneer around the sawn hole
FLANGE_T = 2.5               # carries no screws, so kept thin
FLANGE_R = 8.0               # plan corner radius
FLANGE_CHAMFER = 1.0         # front outer edge

# ------------------------------------------------------------------ rim
RIM = 136.0                  # square locating rim, sharp corners (cabinet cut 138)
RIM_WALL = 2.0
RIM_TOP = 18.5               # flange 2.5 + 16 mm back panel
WINDOW = RIM - 2 * RIM_WALL  # 132, open through the flange

# ------------------------------------------------------------------ slats
SLAT_COUNT = 12              # horizontal slats, 13 equal gaps of 8.31 mm
SLAT_T = 2.0
SLAT_DEPTH = 12.0
SLAT_OVERLAP = 0.5           # slats and rib run this far into the rim wall
RIB_W = 2.0                  # vertical centre rib
GRILLE_CHAMFER = 0.6         # front edges of every opening

# ------------------------------------------------------------------ snap clips
CLIP_X = (-18.0, 18.0)       # on the top and bottom (+-Y) rim walls
CLIP_W = 12.0
CLIP_SLOT_W = 1.0            # slots either side free the tongue from the wall
CLIP_SLOT_CLEAR = 0.5        # slots extend this far past both wall faces
CLIP_SLOT_Z0 = FLANGE_T      # tongue flexes from the flange
CLIP_TOP = 23.5              # tongue continues 5 mm past the rim
BARB = 1.8                   # outward reach past the rim wall
BARB_CATCH_Z = 18.7          # catch face: flange 2.5 + panel 16 + 0.2
BARB_FLAT_Z = 19.3           # top of the barb's vertical land


def centred_square(size, z0, z1) -> Part:
    return Pos(0, 0, z0) * Box(size, size, z1 - z0, align=(Align.CENTER, Align.CENTER, Align.MIN))


def box(x0, y0, z0, x1, y1, z1) -> Part:
    return Pos(x0, y0, z0) * Box(x1 - x0, y1 - y0, z1 - z0, align=Align.MIN)


def slat_centres():
    gap = (WINDOW - SLAT_COUNT * SLAT_T) / (SLAT_COUNT + 1)
    first = -WINDOW / 2 + gap + SLAT_T / 2
    return [first + i * (gap + SLAT_T) for i in range(SLAT_COUNT)]


def barb(x, side) -> Part:
    """Ramp barb on the outside of a clip tongue; side is +1 / -1 for the +Y / -Y wall."""
    y_out = RIM / 2
    pts = [(y_out, BARB_CATCH_Z), (y_out + BARB, BARB_CATCH_Z),
           (y_out + BARB, BARB_FLAT_Z), (y_out, CLIP_TOP)]
    profile = Plane.YZ * make_face(Polyline(*[(side * y, z) for y, z in pts], close=True))
    return Pos(x, 0, 0) * extrude(profile, CLIP_W / 2, both=True)


def rear_exhaust_grille() -> Part:
    # Flange with rounded plan corners
    part = centred_square(FLANGE, 0, FLANGE_T)
    part = fillet(part.edges().filter_by(Axis.Z), FLANGE_R)

    # Locating rim, then the window through flange and rim
    part += centred_square(RIM, 0, RIM_TOP)
    part -= centred_square(WINDOW, 0, RIM_TOP + 2.5)

    # Slats and the centre rib
    half = WINDOW / 2 + SLAT_OVERLAP
    for y in slat_centres():
        part += box(-half, y - SLAT_T / 2, 0, half, y + SLAT_T / 2, SLAT_DEPTH)
    part += box(-RIB_W / 2, -half, 0, RIB_W / 2, half, SLAT_DEPTH)

    # Snap clips: tongue extension above the rim, slots either side, barb on the outside
    w_in, w_out = WINDOW / 2, RIM / 2
    for x in CLIP_X:
        x0, x1 = x - CLIP_W / 2, x + CLIP_W / 2
        for side in (-1, 1):
            y0, y1 = sorted((side * w_in, side * w_out))
            part += box(x0, y0, RIM_TOP, x1, y1, CLIP_TOP)
            s0, s1 = sorted((side * (w_in - CLIP_SLOT_CLEAR), side * (w_out + CLIP_SLOT_CLEAR)))
            for sx0 in (x0 - CLIP_SLOT_W, x1):
                part -= box(sx0, s0, CLIP_SLOT_Z0, sx0 + CLIP_SLOT_W, s1, RIM_TOP + 0.01)
            part += barb(x, side)

    # Front chamfers: flange outline first, then every grille opening
    front = part.faces().sort_by(Axis.Z)[0]
    part = chamfer(front.outer_wire().edges(), FLANGE_CHAMFER)
    front = part.faces().sort_by(Axis.Z)[0]
    part = chamfer([e for w in front.inner_wires() for e in w.edges()], GRILLE_CHAMFER)
    return part


def open_area(part: Part) -> float:
    """Clear area through the grille, measured at the narrowest section (z = 1)."""
    section = part & centred_square(WINDOW, 1.0, 1.0 + 1e-3)
    return WINDOW * WINDOW - section.volume / 1e-3


def export_all():
    OUT.mkdir(exist_ok=True)
    part = rear_exhaust_grille()
    part.label, part.color = "rear_exhaust_grille", Color("ivory")
    export_step(part, OUT / "rear_exhaust_grille.step")
    export_stl(part, OUT / "rear_exhaust_grille.stl")
    print(f"rear_exhaust_grille volume {part.volume / 1000:8.3f} cm3, "
          f"open area {open_area(part):8.0f} mm2")
    return part


if __name__ == "__main__":
    part = export_all()
    try:
        from ocp_vscode import show
        show(part)
    except ImportError:
        print("ocp_vscode not installed; skipping the viewer (pip install ocp_vscode)")
