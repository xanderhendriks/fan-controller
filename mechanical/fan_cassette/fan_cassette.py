"""
fan_cassette.py - build123d port of the Fusion 360 design
"vent_cover_rectangular" (NX Solutions / house): a two-fan exhaust cassette with a
gravity-flap damper lid.

Assembly coordinates match Fusion: origin at the inner corner of the box walls,
Z up from the underside of the flange. Units: mm.

Printed parts : body, lid, clamp_bar (x2), cable_cover_half (x2)
Cut parts     : mylar_comb (x2), fly_mesh   -> DXF outlines
Purchased     : Arctic P12 Pro fans (STEP from Fusion), FM-0330 rubber pins

The lid plate has the same footprint as the walls and rests on them; a rim underneath
plugs inside the walls with 0.2 mm clearance. It is not screwed down: gravity and the
fit hold it, with the fans hanging from it. Nothing sticks out past the walls, so the
cassette is assembled on the bench and pushed through the cabinet hole from the room
side, then screwed to the panel through the flange from below.

Run:  python fan_cassette.py
      -> writes ./out/fan_cassette_*.step, *.stl, *.dxf and shows the assembly
         in OCP CAD Viewer if ocp_vscode is installed.
"""

from pathlib import Path

from build123d import *

HERE = Path(__file__).resolve().parent
FAN_STEP = HERE / "step" / "arctic_p12_pro.step"
OUT = HERE / "out"

# ------------------------------------------------------------------ fans
FAN_X = (64.0, 187.0)        # fan centres
FAN_Y = 65.5
FAN_HOLE_OFF = 52.5          # 105 mm hole pitch / 2
FAN_STEP_LOC_Z = 16.88       # Fusion placement of the fan reference model

# ------------------------------------------------------------------ cassette
BOX_L, BOX_W = 251.0, 137.0  # outer wall size
WALL = 2.5
FLOOR_T = 4.0                # flange / grille plate
WALL_TOP = 36.0

FLANGE_MARGIN = 13.0
FLANGE_R = 8.0               # FlangeCornerR8
FLANGE_CHAMFER = 1.0         # FlangeEdgeChamfer, underside outer edge
FLANGE_HOLE_D = 4.5
CSK_DEPTH = 2.05             # Countersink90, on the underside
FLANGE_HOLES = [(-6, -6), (125.5, -6), (257, -6), (-6, 144), (125.5, 144), (257, 144)]

GRILLE_GAPS = [(24.0, 33.333), (36.333, 45.667), (48.667, 58.0)]  # open rings; r<24 is the hub
SPOKE_W = 3.5                # diagonal spokes at 45 / 135 deg
GRILLE_CHAMFER = 0.6         # GrilleEdgeChamfer, underside

# ------------------------------------------------------------------ lid
LID_T = 2.5
LID_CLEAR = 0.2                        # per side, rim to the inside of the walls
RIM_W = 1.6                            # locating rim under the lid, inside the walls
RIM_H = 3.0                            # stops 0.9 above the fans (frame top z 32.1)
PIN_HOLE_D = 5.0
# Fusion models M2.5x0.45 threads in these pilots (Thread1). Printed M2.5 threads
# won't hold, so they are plain holes here: tap them or use self-tappers.
PILOT_D = 2.0
CLAMP_HOLE_DX = 40.0
CLAMP_HOLE_Y = 6.0
CABLE_SLOT = ((110.0, 127.0), (141.0, 134.0))
CABLE_PILOTS = [(107, 127.25), (107, 133.75), (144, 127.25), (144, 133.75)]

# ------------------------------------------------------------------ small parts
CLAMP_T = 2.0
CLAMP_HOLE_D = 2.6
MYLAR_T = 0.125
MESH_T = 0.5
MESH_Z = 35.5
CABLE_COVER_ORIGIN = (125.5, 130.5)


# ================================================================== helpers

def rect(x0, y0, x1, y1) -> Face:
    return Rectangle(x1 - x0, y1 - y0, align=Align.MIN).moved(Location((x0, y0)))


def poly(pts) -> Face:
    return make_face(Polyline(*pts, close=True))


def ring(r_in, r_out) -> Face:
    return Circle(r_out) - Circle(r_in)


def countersink(d_hole, depth, length) -> Solid:
    """Through hole along +Z from z=0 with a 90 deg countersink at z=0."""
    return Cylinder(d_hole / 2, length, align=(Align.CENTER, Align.CENTER, Align.MIN)) + Cone(
        d_hole / 2 + depth, d_hole / 2, depth, align=(Align.CENTER, Align.CENTER, Align.MIN)
    )


# ================================================================== 2D profiles

def grille_sketch() -> Sketch:
    rings = Sketch() + [ring(a, b) for a, b in GRILLE_GAPS]
    span = 2 * GRILLE_GAPS[-1][1] + 2
    spokes = Sketch() + [Rectangle(span, SPOKE_W).rotate(Axis.Z, a) for a in (45, 135)]
    return rings - spokes


def lid_cutouts_sketch() -> Sketch:
    outer = poly([(-45, 10.5), (-29.75, 10.5), (-29.75, 120.5), (-45, 120.5),
                  (-45, 110.5), (-55, 110.5), (-55, 20.5), (-45, 20.5)])
    inner = rect(-26.75, 10.5, -1.5, 120.5)
    faces = []
    for fx in FAN_X:
        for f in (outer, inner):
            faces += [f.moved(Location((fx, 0))), f.mirror(Plane.YZ).moved(Location((fx, 0)))]
        for sx in (-1, 1):
            for y in (FAN_Y - FAN_HOLE_OFF, FAN_Y + FAN_HOLE_OFF):
                faces.append(Circle(PIN_HOLE_D / 2).moved(Location((fx + sx * FAN_HOLE_OFF, y))))
            faces.append(Circle(PILOT_D / 2).moved(Location((fx + sx * CLAMP_HOLE_DX, CLAMP_HOLE_Y))))
    faces.append(rect(*CABLE_SLOT[0], *CABLE_SLOT[1]))
    faces += [Circle(PILOT_D / 2).moved(Location(p)) for p in CABLE_PILOTS]
    return Sketch() + faces


def mylar_comb_sketch() -> Sketch:
    """One flap sheet; 0.5 mm slits split it into four flaps."""
    return Sketch() + poly([
        (-47, 2), (47, 2), (47, 10.5), (46.25, 10.5), (46.25, 21), (56.25, 21),
        (56.25, 110), (46.25, 110), (46.25, 123.5), (28.5, 123.5), (28.5, 10.5),
        (28, 10.5), (28, 123.5), (0.25, 123.5), (0.25, 10.5), (-0.25, 10.5),
        (-0.25, 123.5), (-28, 123.5), (-28, 10.5), (-28.5, 10.5), (-28.5, 123.5),
        (-46.25, 123.5), (-46.25, 110), (-56.25, 110), (-56.25, 21), (-46.25, 21),
        (-46.25, 10.5), (-47, 10.5)])


def fly_mesh_sketch() -> Sketch:
    """Under the lid, inside its rim (inner face 4.3 from the outside of the walls)."""
    holes = [Circle(2.0).moved(Location((fx + sx * FAN_HOLE_OFF, y)))
             for fx in FAN_X for sx in (-1, 1) for y in (FAN_Y - FAN_HOLE_OFF, FAN_Y + FAN_HOLE_OFF)]
    return Sketch() + rect(4.5, 4.5, BOX_L - 4.5, 125) - holes


# ================================================================== parts

def cassette() -> Part:
    m = FLANGE_MARGIN
    part = extrude(rect(-m, -m, BOX_L + m, BOX_W + m), FLOOR_T)
    part = fillet(part.edges().filter_by(Axis.Z), FLANGE_R)
    part = chamfer(part.faces().sort_by(Axis.Z)[0].outer_wire().edges(), FLANGE_CHAMFER)

    walls = rect(0, 0, BOX_L, BOX_W) - rect(WALL, WALL, BOX_L - WALL, BOX_W - WALL)
    part += Pos(0, 0, FLOOR_T) * extrude(walls, WALL_TOP - FLOOR_T)

    grille = grille_sketch()
    for fx in FAN_X:
        part -= extrude(grille.moved(Location((fx, FAN_Y))), FLOOR_T)
    # chamfer the grille openings on the underside
    bottom = part.faces().sort_by(Axis.Z)[0]
    part = chamfer([e for w in bottom.inner_wires() for e in w.edges()], GRILLE_CHAMFER)

    for x, y in FLANGE_HOLES:
        part -= Pos(x, y, 0) * countersink(FLANGE_HOLE_D, CSK_DEPTH, FLOOR_T)
    return part


def lid() -> Part:
    """Plate on the wall tops (same footprint as the walls) with a rim inside them."""
    part = Pos(0, 0, WALL_TOP) * extrude(rect(0, 0, BOX_L, BOX_W), LID_T)

    c = WALL + LID_CLEAR
    rim = rect(c, c, BOX_L - c, BOX_W - c) - rect(c + RIM_W, c + RIM_W, BOX_L - c - RIM_W, BOX_W - c - RIM_W)
    rim -= rect(*CABLE_SLOT[0], *CABLE_SLOT[1])
    part += Pos(0, 0, WALL_TOP - RIM_H) * extrude(rim, RIM_H)

    part -= Pos(0, 0, WALL_TOP) * extrude(lid_cutouts_sketch(), LID_T)
    return part


def clamp_bar() -> Part:
    """Local frame: X centred on the fan, Y from the lid's front edge."""
    sk = Sketch() + rect(-47, 2, 47, 10) - [
        Circle(CLAMP_HOLE_D / 2).moved(Location((sx * CLAMP_HOLE_DX, CLAMP_HOLE_Y))) for sx in (-1, 1)]
    return extrude(sk, CLAMP_T)


def cable_cover_half() -> Part:
    """Two halves butt on y=0; the 0.6 mm notches form the cable passes."""
    outline = poly([(-22.5, 0), (-13.6, 0), (-13.6, 0.6), (-9.4, 0.6), (-9.4, 0),
                    (9.4, 0), (9.4, 0.6), (13.6, 0.6), (13.6, 0), (22.5, 0),
                    (22.5, 6.5), (-22.5, 6.5)])
    sk = Sketch() + outline - [Circle(CLAMP_HOLE_D / 2).moved(Location((sx * 18.5, 3.25)))
                               for sx in (-1, 1)]
    return extrude(sk, CLAMP_T)


def fm0330_pin() -> Part:
    """Rubber anti-vibration pin, revolved from the Fusion PinProfile sketch."""
    pts = [(0, -14.4), (1.5, -14.4), (1.5, -12.9), (2.45, -11.95), (2.45, -4.9),
           (1.9, -4.9), (1.9, -3.4), (3.6, -3.4), (3.6, -2.1), (5.5, -2.1), (5.5, 0),
           (1.9, 0), (1.9, 3.5), (3.275, 3.5), (3.275, 5.5), (2, 13.5), (2, 15.5), (0, 15.5)]
    profile = Plane.XZ * poly(pts)
    return revolve(profile, Axis.Z)


def p12_fan():
    """Arctic P12 Pro reference model exported from Fusion, or a placeholder."""
    if FAN_STEP.exists():
        return import_step(FAN_STEP)
    print(f"[warn] {FAN_STEP} not found, using a placeholder fan")
    frame = Box(120, 120, 25) - Cylinder(58, 25)
    for sx in (-1, 1):
        for sy in (-1, 1):
            frame -= Pos(sx * FAN_HOLE_OFF, sy * FAN_HOLE_OFF) * Cylinder(2.25, 25)
    # placeholder in the STEP model's own frame: axis along -Y, inlet side at y = +10
    return Pos(0, -2.5, 0) * Rot(90, 0, 0) * (frame + Pos(0, 0, -4.5) * Cylinder(21, 8))


# ================================================================== assembly

def assembly() -> Compound:
    parts = []

    c = cassette(); c.label, c.color = "body", Color("ivory")
    l = lid(); l.label, l.color = "lid", Color("beige")
    parts += [c, l]

    bar, comb = clamp_bar(), extrude(mylar_comb_sketch(), MYLAR_T)
    for i, fx in enumerate(FAN_X, 1):
        b = Pos(fx, 0, WALL_TOP + LID_T + MYLAR_T) * bar
        b.label, b.color = f"clamp_bar_{i}", Color("silver")
        m = Pos(fx, 0, WALL_TOP + LID_T) * comb
        m.label, m.color = f"mylar_comb_{i}", Color(0.68, 0.85, 0.9, 0.5)
        parts += [b, m]

    mesh = Pos(0, 0, MESH_Z) * extrude(fly_mesh_sketch(), MESH_T)
    mesh.label, mesh.color = "fly_mesh", Color(0.3, 0.3, 0.3, 0.6)
    parts.append(mesh)

    half = cable_cover_half()
    for i, r in enumerate((0, 180), 1):
        h = Pos(*CABLE_COVER_ORIGIN, WALL_TOP + LID_T) * Rot(0, 0, r) * half
        h.label, h.color = f"cable_cover_half_{i}", Color("silver")
        parts.append(h)

    fan, pin = p12_fan(), fm0330_pin()
    for i, fx in enumerate(FAN_X, 1):
        # Fusion placement: fan axis along local -Y, rotated -90 deg about X
        f = Location((fx, FAN_Y, FAN_STEP_LOC_Z), (-90, 0, 0)) * fan
        f.label = f"p12_pro_{i}"
        parts.append(f)
        for sx in (-1, 1):
            for sy in (-1, 1):
                p = Pos(fx + sx * FAN_HOLE_OFF, FAN_Y + sy * FAN_HOLE_OFF, 35.5) * pin
                p.label, p.color = f"fm0330_{i}{'ab'[sx > 0]}{'ab'[sy > 0]}", Color("black")
                parts.append(p)

    return Compound(label="fan_cassette", children=parts)


def export_all():
    """Every file is named fan_cassette_<part>, so it is clear what it belongs to."""
    OUT.mkdir(exist_ok=True)
    printed = {
        "body": cassette(),  # print flange down
        # flipped so it prints with the lid plate on the bed
        "lid": Pos(0, 0, WALL_TOP + LID_T) * mirror(lid(), Plane.XY),
        "clamp_bar": clamp_bar(),
        "cable_cover_half": cable_cover_half(),
    }
    for name, p in printed.items():
        export_step(p, OUT / f"fan_cassette_{name}.step")
        export_stl(p, OUT / f"fan_cassette_{name}.stl")
        print(f"{name:18s} volume {p.volume / 1000:8.3f} cm3")

    for name, sk in {"mylar_comb": mylar_comb_sketch(), "fly_mesh": fly_mesh_sketch()}.items():
        dxf = ExportDXF(unit=Unit.MM)
        dxf.add_shape(sk)
        dxf.write(OUT / f"fan_cassette_{name}.dxf")

    asm = assembly()
    export_step(asm, OUT / "fan_cassette_assembly.step")
    return asm


if __name__ == "__main__":
    asm = export_all()
    try:
        from ocp_vscode import show
        show(asm)
    except ImportError:
        print("ocp_vscode not installed; skipping the viewer (pip install ocp_vscode)")
