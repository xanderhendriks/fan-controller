"""
pcb_enclosure.py - 3D-printable snap-fit enclosure for the fan controller PCB
(fan_controller_1.0), build123d port of the earlier CadQuery script.

Two parts, no screws:
  * base  - tray. The PCB drops in from above and rests on a 0.8 mm ledge.
            Under the lid the walls rise to Z_SPLIT. At the connector end
            (J2/J4 fan headers, J3/J5 JST-XH sensors) they are only 1.5 mm above
            the PCB, for easy plugging. The tray is empty above the PCB, so the
            board drops straight in.
  * lid   - covers the front of the board (ESP32, USB-C, buck converter,
            100 uF cap). An inner skirt clamps the PCB edge onto the ledge (the
            PCB has no mounting holes). A comb of three fins comes down between
            the connectors, so a loose screw or wire can't bridge two
            connectors. The fins tie to the lid with low rails, and their back
            ends locate in slots in the base back wall. Four flexible hooks click
            into windows in the base side walls. To open, push the hooks in through
            the windows with a small screwdriver and lift. Paperclip holes for RESET
            (SW1) and BOOT (SW2).

USB-C (J1) is reached through a 13.4 x 7.2 mm opening in the front wall.

Print in PETG if possible. The hooks flex to about 2.3 % strain, which is fine
for PETG and borderline for repeated opening in PLA.

Coordinate frame = KiCad 3D/STEP export frame: x = KiCad x, y = -KiCad y,
z = 0 at the PCB bottom. Units mm.

Run:  python pcb_enclosure.py [path/to/fan_controller.step]
      -> writes ./out/pcb_enclosure_*.step and .stl (STL in print orientation).
         With the PCB STEP (from the PCB release) it also runs check_fit.py:
         collisions with every PCB component, plug clearance and the assembly
         path. The parts (and the PCB) are shown in OCP CAD Viewer if
         ocp_vscode is installed.
"""

import sys
from pathlib import Path

from build123d import *

HERE = Path(__file__).resolve().parent
OUT = HERE / "out"

# ----------------------------------------------------------------- PCB data
PCB_X0, PCB_X1 = 118.3586, 157.9826          # KiCad Edge.Cuts
PCB_Y0, PCB_Y1 = -124.9236, -58.164          # front (USB) .. back (connectors)
PCB_T = 1.6
PCB_TOP = PCB_T

USB_X = 138.17                               # J1 receptacle centre (STEP bbox)
USB_Z = 3.26                                 # receptacle axis height
SW = {"RST": (154.05, -101.56), "BOOT": (154.10, -93.94)}   # SW1, SW2
SW_TOP = 3.5                                 # KMR2 actuator top
ANT_Y = (-103.5, -83.5)                      # ESP32 antenna span along left edge (+1 mm)
ESP_Y_BACK = -84.45                          # back edge of the ESP32 module

# connector bodies (x span) at the back edge, from the STEP: J3, J5, J2, J4
CONN_X = [(119.02, 124.77), (129.18, 134.93), (141.43, 147.27), (151.38, 157.22)]
CONN_Y_FRONT = -69.09                        # front face of the connector bodies
SMALL_PARTS_TOP = 2.84                       # tallest SMD part between/in front of the connectors

# ----------------------------------------------------------------- parameters
CLR = 0.4             # PCB-to-wall gap (sides, back)
CLR_FRONT = 0.3       # PCB-to-wall gap at the USB edge
WALL = 2.2
FLOOR = 2.0
UNDER = 3.5           # air under the PCB (THT tails reach 1.9 mm)
LEDGE = 1.2           # ledge width from the wall (0.8 mm under the PCB)
RIM = 1.5             # base wall height above the PCB top at the connector end
SPLIT_ABOVE_PCB = 6.4 # base wall height above the PCB top under the lid
LID_PLATE = 1.8
CEIL_CLR = 1.0        # above the tallest part under the lid (C17, z = 9.3)
TALLEST_UNDER_LID = 9.3
LID_BACK_Y = -78.0    # back face of the lid (KiCad y 78.0)
LID_BACK_T = 1.6
SKIRT_GAP = 0.15      # skirt-to-base-wall fit
SKIRT_T = 1.3
SKIRT_PRELOAD = 0.1   # skirt reaches 0.1 mm below the nominal PCB top
USB_W, USB_H, USB_R = 13.4, 7.2, 1.2
CORNER_R = 2.0

# snap hooks (cantilevers hanging from the lid ceiling, barbs point outwards)
HOOK_W = 3.5
HOOK_T = 1.0
HOOK_SLOT = 0.5       # gap either side of a hook
HOOK_ENGAGE = 0.6     # barb overlap with the window
HOOK_TIP_Z = PCB_TOP + 0.8
HOOK_CATCH_Z = PCB_TOP + 2.4  # flat top of the barb = top of the window
HOOK_RAMP = 1.0
HOOK_Y = (-113.0, ESP_Y_BACK + 0.85 + HOOK_W / 2)   # front pair, back pair (clear of ESP32)

# connector separator fins (part of the lid: they come down between the connectors)
FIN_T = 1.6
FIN_CHAMFER = 4.0     # top-front corner
FIN_FRONT_Y = CONN_Y_FRONT - 0.9    # front end of the tall part of each fin
FIN_RAIL_H = 2.0      # low rail that ties each fin to the lid back wall
FIN_CLR = 0.5         # fin/rail underside above the small SMD parts
FIN_SLOT_CLR = 0.2    # per side, slot in the base back wall that locates the fin ends

MOUNT_TABS = True     # floor-level screw tabs for fixing the box in place
TAB_Y = (-112.0, -64.0)
TAB_W, TAB_L, TAB_T, TAB_HOLE = 10.0, 9.0, 3.0, 4.2

LABELS = True         # engrave RST / BOOT on the lid
LABEL_SIZE, LABEL_DEPTH = 3.0, 0.4

# ----------------------------------------------------------------- derived
CX0, CX1 = PCB_X0 - CLR, PCB_X1 + CLR
CY0, CY1 = PCB_Y0 - CLR_FRONT, PCB_Y1 + CLR
OX0, OX1 = CX0 - WALL, CX1 + WALL
OY0, OY1 = CY0 - WALL, CY1 + WALL
XC = (CX0 + CX1) / 2
Z_FLOOR_TOP = -UNDER
Z_BOT = Z_FLOOR_TOP - FLOOR
Z_LOW = PCB_TOP + RIM               # base wall top at the connector end
Z_SPLIT = PCB_TOP + SPLIT_ABOVE_PCB  # base wall top under the lid
Z_CEIL = TALLEST_UNDER_LID + CEIL_CLR
Z_TOP = Z_CEIL + LID_PLATE
Z_FIN = SMALL_PARTS_TOP + FIN_CLR   # underside of fins/rails over the PCB
SKIRT_IN = SKIRT_GAP + SKIRT_T      # skirt inner face, inset from the cavity wall
FIN_X = [(a[1] + b[0]) / 2 for a, b in zip(CONN_X, CONN_X[1:])]


# ================================================================== helpers

def box(x0, x1, y0, y1, z0, z1) -> Part:
    return Pos(x0, y0, z0) * Box(x1 - x0, y1 - y0, z1 - z0, align=Align.MIN)


def rect_ring(x0, x1, y0, y1, inset_out, inset_in, z0, z1) -> Part:
    outer = box(x0 + inset_out, x1 - inset_out, y0 + inset_out, y1 - inset_out, z0, z1)
    inner = box(x0 + inset_in, x1 - inset_in, y0 + inset_in, y1 - inset_in, z0 - 1, z1 + 1)
    return outer - inner


def cyl(x, y, r, z0, z1) -> Part:
    return Pos(x, y, z0) * Cylinder(r, z1 - z0, align=(Align.CENTER, Align.CENTER, Align.MIN))


def prism_xz(pts, y1, length) -> Part:
    """Polygon of (x, z) points in the plane y = y1, extruded towards -Y."""
    return extrude(make_face(Polyline(*[(x, y1, z) for x, z in pts], close=True)), length, dir=(0, -1, 0))


def prism_yz(pts, x0, length) -> Part:
    """Polygon of (y, z) points in the plane x = x0, extruded towards +X."""
    return extrude(make_face(Polyline(*[(x0, y, z) for y, z in pts], close=True)), length, dir=(1, 0, 0))


def mirror_x(p: Part) -> Part:
    return mirror(p, about=Plane.YZ.offset(XC))


def usb_cutter(y0, y1, z_max=None) -> Part:
    """Rounded-rectangle tunnel along Y for the USB-C plug."""
    tunnel = Pos(USB_X, (y0 + y1) / 2, USB_Z) * Box(USB_W, y1 - y0, USB_H)
    tunnel = fillet(tunnel.edges().filter_by(Axis.Y), USB_R)
    if z_max is not None:   # open the notch upwards (so the PCB can drop in)
        tunnel += box(USB_X - USB_W / 2, USB_X + USB_W / 2, y0, y1, USB_Z, z_max)
    return tunnel


def hook_left(yc) -> Part:
    """Hook on the left wall (barb towards -x), hanging from the lid ceiling."""
    y0, y1 = yc - HOOK_W / 2, yc + HOOK_W / 2
    arm = box(CX0 + SKIRT_GAP, CX0 + SKIRT_GAP + HOOK_T, y0, y1, HOOK_TIP_Z, Z_CEIL + 0.01)
    out = CX0 - HOOK_ENGAGE
    face = CX0 + SKIRT_GAP
    barb = prism_xz([(face, HOOK_TIP_Z), (out, HOOK_TIP_Z + HOOK_RAMP),
                     (out, HOOK_CATCH_Z), (face + 0.01, HOOK_CATCH_Z)], y1, HOOK_W)
    return arm + barb


def hook_clearance_left(yc) -> Part:
    """Region cut out of the lid skirt/wall so the hook can flex freely."""
    return box(CX0 - 0.01, CX0 + SKIRT_IN + 0.01, yc - HOOK_W / 2 - HOOK_SLOT,
               yc + HOOK_W / 2 + HOOK_SLOT, PCB_TOP - 1, Z_CEIL)


def window_left(yc) -> Part:
    """Through-window in the base side wall that the barb clicks into."""
    return box(OX0 - 1, CX0 + 0.01, yc - HOOK_W / 2 - 0.3, yc + HOOK_W / 2 + 0.3,
               HOOK_TIP_Z - 0.1, HOOK_CATCH_Z)


# ================================================================== base

def make_base() -> Part:
    b = box(OX0, OX1, OY0, OY1, Z_BOT, Z_SPLIT)
    b = fillet(b.edges().filter_by(Axis.Z), CORNER_R)
    b -= box(CX0, CX1, CY0, CY1, Z_FLOOR_TOP, Z_SPLIT + 1)
    b -= box(OX0 - 1, OX1 + 1, LID_BACK_Y, OY1 + 1, Z_LOW, Z_SPLIT + 1)   # low connector end

    # PCB support ledge (interrupted under the USB shell tabs)
    ledge = rect_ring(CX0, CX1, CY0, CY1, 0, LEDGE, Z_FLOOR_TOP, 0.0)
    ledge -= box(USB_X - 5.6, USB_X + 5.6, CY0 - 1, CY0 + LEDGE + 1, -10, 10)
    b += ledge

    # slots in the back wall that locate the ends of the lid's separator fins
    for x in FIN_X:
        w = FIN_T / 2 + FIN_SLOT_CLR
        b -= box(x - w, x + w, CY1 - 0.01, OY1 + 1, PCB_TOP + 0.1, Z_LOW + 1)

    # snap windows
    for y in HOOK_Y:
        w = window_left(y)
        b = b - w - mirror_x(w)

    # mounting tabs
    if MOUNT_TABS:
        for y in TAB_Y:
            for side in (-1, 1):
                xw = OX0 if side < 0 else OX1
                x0, x1 = (xw - TAB_L, xw + 1) if side < 0 else (xw - 1, xw + TAB_L)
                tab = box(x0, x1, y - TAB_W / 2, y + TAB_W / 2, Z_BOT, Z_BOT + TAB_T)
                tab = fillet(tab.edges().filter_by(Axis.Z), 2.0)
                hx = xw - TAB_L / 2 - 0.5 if side < 0 else xw + TAB_L / 2 + 0.5
                tab -= cyl(hx, y, TAB_HOLE / 2, Z_BOT - 1, Z_BOT + TAB_T + 1)
                # 90 degree countersink from the top of the tab
                tab -= Pos(hx, y, Z_BOT + TAB_T - 2.0) * Cone(
                    TAB_HOLE / 2, TAB_HOLE / 2 + 2.0, 2.0, align=(Align.CENTER, Align.CENTER, Align.MIN))
                b += tab

    # USB-C opening, open to the top so the PCB drops straight in
    b -= usb_cutter(OY0 - 1, CY0 + 0.5, z_max=Z_SPLIT + 1)
    return b


# ================================================================== lid

def label(text, x, y) -> Part:
    """Engraving cutter: text right-aligned to x, centred on y, LABEL_DEPTH into the lid top."""
    t = Text(text, LABEL_SIZE, font_style=FontStyle.BOLD, align=(Align.MAX, Align.CENTER))
    return Pos(x, y, Z_TOP - LABEL_DEPTH) * extrude(t, 1.0)


def make_lid() -> Part:
    lid = box(OX0, OX1, OY0, LID_BACK_Y, Z_SPLIT, Z_TOP)
    lid = fillet(lid.edges().filter_by(Axis.Z).group_by(Axis.Y)[0], CORNER_R)
    # walls are thickened inwards to the skirt's inner face, so the skirt is tied in
    lid -= box(CX0 + SKIRT_IN, CX1 - SKIRT_IN, CY0 + SKIRT_IN, LID_BACK_Y - LID_BACK_T, Z_SPLIT - 1, Z_CEIL)

    # skirt: locates the lid in the base and clamps the PCB edge
    skirt = rect_ring(CX0, CX1, CY0, CY1, SKIRT_GAP, SKIRT_IN, PCB_TOP - SKIRT_PRELOAD, Z_SPLIT + 0.5)
    skirt &= box(OX0, OX1, OY0, LID_BACK_Y, -10, 50)
    skirt -= box(USB_X - 5.6, USB_X + 5.6, CY0 - 1, CY0 + 5, -10, 50)       # USB
    skirt -= box(CX0 - 1, CX0 + 5, ANT_Y[0], ANT_Y[1], -10, 50)              # antenna
    lid += skirt
    # back wall drops into the base, closing the gap above the PCB
    lid += box(CX0 + SKIRT_GAP, CX1 - SKIRT_GAP, LID_BACK_Y - LID_BACK_T, LID_BACK_Y, Z_LOW, Z_SPLIT + 0.5)

    # connector separator comb. Each fin is tall between the connectors and ties to
    # the lid back wall with a low rail, which keeps the finger room in front of
    # the connectors open. The fin end drops into a slot in the base back wall.
    rail_y0 = LID_BACK_Y - LID_BACK_T / 2
    for x in FIN_X:
        x0, x1 = x - FIN_T / 2, x + FIN_T / 2
        fin = box(x0, x1, FIN_FRONT_Y, CY1, Z_FIN, Z_TOP)                     # over the PCB
        fin += box(x0, x1, CY1 - 0.01, OY1, PCB_TOP + 0.2, Z_TOP)             # end in the wall slot
        fin -= prism_yz([(FIN_FRONT_Y - 0.01, Z_TOP - FIN_CHAMFER), (FIN_FRONT_Y - 0.01, Z_TOP + 0.01),
                         (FIN_FRONT_Y + FIN_CHAMFER, Z_TOP + 0.01)], x0 - 1, FIN_T + 2)
        fin += box(x0, x1, rail_y0, FIN_FRONT_Y + 0.01, Z_FIN, Z_FIN + FIN_RAIL_H)
        lid += fin
    # side rails: carry the edge clamp on to just in front of J3 / J4
    side = box(CX0 + SKIRT_GAP, CX0 + SKIRT_IN, rail_y0, FIN_FRONT_Y, PCB_TOP - SKIRT_PRELOAD, Z_FIN + FIN_RAIL_H)
    lid = lid + side + mirror_x(side)
    # tongue that fills the base's USB notch above the opening
    tongue = box(USB_X - USB_W / 2 + 0.1, USB_X + USB_W / 2 - 0.1, OY0, CY0, USB_Z, Z_SPLIT + 0.5)
    lid += tongue - usb_cutter(OY0 - 1, CY0 + 1)

    # snap hooks
    for y in HOOK_Y:
        c = hook_clearance_left(y)
        lid = lid - c - mirror_x(c)
    for y in HOOK_Y:
        h = hook_left(y)
        lid = lid + h + mirror_x(h)

    # paperclip guide tubes for RESET / BOOT
    for name, (x, y) in SW.items():
        lid += cyl(x, y, 2.0, SW_TOP + 1.0, Z_CEIL + 0.01)
        lid -= cyl(x, y, 0.9, SW_TOP, Z_TOP + 1)
        if LABELS:
            lid -= label(name, x - 4.0, y)
    return lid


# ================================================================== export

def export(base: Part, lid: Part):
    """Every file is named pcb_enclosure_<part>, so it is clear what it belongs to."""
    OUT.mkdir(exist_ok=True)
    export_step(base, OUT / "pcb_enclosure_base.step")
    export_step(lid, OUT / "pcb_enclosure_lid.step")
    base.label, base.color = "base", Color(0.25, 0.25, 0.28)
    lid.label, lid.color = "lid", Color(0.85, 0.85, 0.82)
    export_step(Compound(label="pcb_enclosure", children=[base, lid]), OUT / "pcb_enclosure_assembly.step")
    # print orientation: base floor down, lid upside down (top plate on the bed)
    base_p = Pos(-OX0, -OY0, -Z_BOT) * base
    lid_p = Rot(180, 0, 0) * lid
    lid_p = Pos(-lid_p.bounding_box().min) * lid_p
    for p, n in ((base_p, "base"), (lid_p, "lid")):
        export_stl(p, OUT / f"pcb_enclosure_{n}.stl", tolerance=0.02, angular_tolerance=0.1)


def summary(base: Part, lid: Part):
    print(f"outer box   : {OX1 - OX0:.1f} x {OY1 - OY0:.1f} mm, height {Z_TOP - Z_BOT:.1f} mm "
          f"(connector-end walls {Z_LOW - Z_BOT:.1f} mm, fins {Z_TOP - Z_BOT:.1f} mm)")
    print(f"solids      : base {len(base.solids())}, lid {len(lid.solids())} (must be 1 each)")
    print(f"volume      : base {base.volume / 1000:.3f} cm3, lid {lid.volume / 1000:.3f} cm3")
    print(f"fins at x   : {', '.join(f'{x:.2f}' for x in FIN_X)}")
    print(f"hooks at y  : {', '.join(f'{y:.2f}' for y in HOOK_Y)}; strain "
          f"{1.5 * HOOK_T * HOOK_ENGAGE / (Z_CEIL - HOOK_CATCH_Z) ** 2 * 100:.1f} %")


if __name__ == "__main__":
    base, lid = make_base(), make_lid()
    summary(base, lid)
    export(base, lid)
    print("written to", OUT)
    shown = [base, lid]
    ok = True
    if len(sys.argv) > 1:
        import check_fit
        pcb, ok = check_fit.run(sys.argv[1], base, lid, sys.modules[__name__])
        shown.append(pcb)
    try:
        from ocp_vscode import show
        show(*shown)
    except ImportError:
        print("ocp_vscode not installed; skipping the viewer (pip install ocp_vscode)")
    sys.exit(0 if ok else 1)
