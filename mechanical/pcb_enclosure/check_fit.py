"""Fit check for pcb_enclosure.py against the KiCad STEP export of the PCB.

Checks for collisions with every PCB component, the clearance of the plugs, the
skirt clamp and the assembly path, and returns whether everything passed. The
previews the CadQuery version rendered with VTK are replaced by showing the
parts and the PCB in OCP CAD Viewer (pcb_enclosure.py does that).
"""

from build123d import *
from build123d.topology import Shape
from OCP.BRepAlgoAPI import BRepAlgoAPI_Common
from OCP.BRepGProp import BRepGProp
from OCP.GProp import GProp_GProps
from OCP.gp import gp_Trsf, gp_Vec
from OCP.TopLoc import TopLoc_Location

PCB_BODY = "fan_controller_PCB"     # label of the board itself in the KiCad STEP
# Contact that is intended: the lid skirt clamps the board edge with a small preload.
EXPECTED = {("lid", PCB_BODY)}
EPS = 1e-3                          # mm3; smaller overlaps are numerical noise


def relocated(s, loc: TopLoc_Location):
    """s moved by loc. Only the OpenCASCADE location changes, which is instant;
    build123d's moved() copies the whole shape and took half a second per call."""
    return Shape.cast(s.wrapped.Moved(loc))


def load_parts(path):
    """Return [(name, shape)] for every component of the PCB, placed in the global frame.

    A leaf of the imported assembly carries only its own location; the component's
    placement on the board is its parent's (global) location."""
    pcb = import_step(path)
    parts = [(leaf.label, relocated(leaf, leaf.parent.global_location.wrapped) if leaf.parent is not None
              else leaf) for leaf in pcb.leaves]
    return pcb, parts


def bbox(s) -> BoundBox:
    return s.bounding_box(optimal=False)     # the optimal box is several times slower


def overlaps(a: BoundBox, b: BoundBox) -> bool:
    return not (a.max.X < b.min.X or a.min.X > b.max.X or a.max.Y < b.min.Y or a.min.Y > b.max.Y
                or a.max.Z < b.min.Z or a.min.Z > b.max.Z)


def vol_common(a, b) -> float:
    """Volume shared by a and b (nan if OpenCASCADE cannot compute it).

    Calls OpenCASCADE's boolean directly: build123d's & gives the same volumes but
    took up to 8x longer on the larger components, which made the check run for
    a quarter of an hour."""
    if not overlaps(bbox(a), bbox(b)):
        return 0.0
    op = BRepAlgoAPI_Common(a.wrapped, b.wrapped)
    if not op.IsDone():
        return float("nan")
    props = GProp_GProps()
    BRepGProp.VolumeProperties_s(op.Shape(), props)
    return props.Mass()


def up(s, dz):
    t = gp_Trsf()
    t.SetTranslation(gp_Vec(0, 0, dz))
    return relocated(s, TopLoc_Location(t))


def run(step_path, base: Part, lid: Part, m):
    """Print the fit report; returns (pcb, ok)."""
    pcb, parts = load_parts(step_path)
    ok = len(base.solids()) == 1 and len(lid.solids()) == 1
    print(f"\nloaded {len(parts)} PCB components")

    collisions = []
    for nm, s in parts:
        for tag, enc in (("base", base), ("lid", lid)):
            v = vol_common(s, enc)
            if v > EPS or v != v:
                collisions.append((tag, nm, v))
    for tag, nm, v in collisions:
        note = "expected: skirt preload" if (tag, nm) in EXPECTED else "UNEXPECTED"
        print(f"  collision {tag:4s} x {nm:45s} {v:8.3f} mm3  ({note})")
    if not collisions:
        print("  no collisions")
    unexpected = [c for c in collisions if (c[0], c[1]) not in EXPECTED]
    ok &= not unexpected
    overlap = vol_common(base, lid)
    print(f"  base x lid overlap: {overlap:.3f} mm3")
    ok &= overlap <= EPS

    # clearance from the enclosure to the nearest PCB part (closest 10)
    dists = sorted((s.distance_to(enc), tag, nm) for nm, s in parts
                   for tag, enc in (("base", base), ("lid", lid)))
    print("  closest PCB parts (mm):")
    for d, tag, nm in dists[:10]:
        print(f"    {d:6.3f}  {tag:4s} {nm}")

    # plug envelopes: they must not hit the enclosure
    env = {
        # USB-C overmold 12.35 x 6.5, from the receptacle mouth outwards
        "USB-C overmold 12.35x6.5": m.box(m.USB_X - 6.175, m.USB_X + 6.175, -150, -126.1,
                                          m.USB_Z - 3.25, m.USB_Z + 3.25),
        # plugs sit on the headers and go straight up
        "J3 XH plug": m.box(119.02, 124.77, -68.91, -59.01, 1.6, 40),
        "J5 XH plug": m.box(129.18, 134.93, -68.91, -59.01, 1.6, 40),
        "J2 fan plug": m.box(141.43, 147.27, -69.09, -58.89, 1.6, 40),
        "J4 fan plug": m.box(151.38, 157.22, -69.09, -58.89, 1.6, 40),
    }
    for k, e in env.items():
        vb, vl = vol_common(e, base), vol_common(e, lid)
        print(f"  {k:28s} base {vb:7.3f}  lid {vl:7.3f} mm3")
        ok &= vb <= EPS and vl <= EPS
    # finger room in front of the connectors (lid back face to connector front)
    print(f"  finger gap lid -> connectors: {(-m.LID_BACK_Y) - 69.09:.1f} mm, "
          f"cover {m.Z_COVER - m.PCB_TOP:.2f} mm above the PCB")

    # skirt clamp contact with the PCB top
    board = [s for nm, s in parts if nm == PCB_BODY]
    if board:
        print(f"  lid skirt -> PCB distance: {lid.distance_to(board[0]):.3f} mm (0 = clamping)")
        print(f"  base ledge -> PCB distance: {base.distance_to(board[0]):.3f} mm")

    ok &= assembly_path(parts, base, lid, m)
    print("\nFIT CHECK " + ("PASSED" if ok else "FAILED"))
    return pcb, ok


def assembly_path(parts, base, lid, m) -> bool:
    """Sweep the real assembly order: PCB straight down into the base, then the lid
    straight down onto PCB + base. The only lid/base contact allowed is the hook
    barbs riding over the wall (they flex by HOOK_ENGAGE)."""
    print("\n  assembly path (vertical insertion):")
    steps = [0.25 + 0.5 * i for i in range(30)]          # 0.25 .. 14.75 mm above seated
    bad = {(nm, dz) for dz in steps for nm, s in parts if vol_common(up(s, dz), base) > EPS}
    worst = sorted(bad, key=lambda t: t[1])[:5]
    print("    PCB into base  :", "clear" if not bad else f"BLOCKED {worst}")
    pcb_ok = not bad

    bad, hook_bad = set(), []
    for dz in steps:
        lt = up(lid, dz)
        for nm, s in parts:
            if vol_common(s, lt) > EPS:
                bad.add((nm, dz))
        try:
            common = lt & base          # None when the two do not overlap at all
            for so in (common.solids() if common is not None else []):
                if so.volume < EPS:
                    continue
                c = so.center()
                at_hook = any(abs(c.Y - y) < m.HOOK_W / 2 + 0.5 for y in m.HOOK_Y)
                w = bbox(so)
                if not at_hook or w.size.X > m.HOOK_ENGAGE + 0.2:
                    hook_bad.append((dz, round(c.X, 1), round(c.Y, 1), round(c.Z, 1)))
        except Exception as e:  # noqa
            hook_bad.append((dz, "boolean failed", str(e)))
    worst = sorted(bad, key=lambda t: t[1])[:5]
    print("    lid onto PCB   :", "clear" if not bad else f"BLOCKED {worst}")
    print("    lid onto base  :", "only hook barbs flex" if not hook_bad else f"BLOCKED {hook_bad[:5]}")
    return pcb_ok and not bad and not hook_bad
