"""
render_previews.py - PNG previews of the mechanical designs, for the release notes.

Renders two views of each design into its out/ folder:
  fan_cassette_top.png, fan_cassette_bottom.png          assembly with fans
  rear_exhaust_grille_back.png, rear_exhaust_grille_front.png
  pcb_enclosure_closed.png, pcb_enclosure_open.png       with the PCB inside when
                                                          its STEP export is given

Rendering is off-screen with VTK on OSMesa (software OpenGL), so it needs no
display or GPU: pip install vtk, apt install libosmesa6.

Run:  python render_previews.py [path/to/fan_controller.step]
"""

import os
import sys
from pathlib import Path

# Software rendering through OSMesa, chosen up front so VTK does not try X or EGL first.
os.environ.setdefault("VTK_DEFAULT_OPENGL_WINDOW", "vtkOSOpenGLRenderWindow")

import numpy as np
import vtk
from build123d import Location
from vtk.util.numpy_support import numpy_to_vtk, numpy_to_vtkIdTypeArray, vtk_to_numpy

HERE = Path(__file__).resolve().parent
for sub in ("fan_cassette", "rear_exhaust_grille", "pcb_enclosure"):
    sys.path.insert(0, str(HERE / sub))

import fan_cassette
import pcb_enclosure
import rear_exhaust_grille

SIZE = (2000, 1500)          # render size; the PNG is then cropped to the model
MARGIN = 0.03                # margin around the model, as a fraction of the render size


# ================================================================== rendering

def polydata(shape, tolerance):
    """Triangulate a build123d shape into VTK polygon data (None if it has no faces)."""
    verts, tris = shape.tessellate(tolerance, angular_tolerance=0.2)
    if not tris:
        return None
    pts = vtk.vtkPoints()
    pts.SetData(numpy_to_vtk(np.array([(v.X, v.Y, v.Z) for v in verts], dtype=np.float64), deep=True))
    offsets = np.arange(0, 3 * len(tris) + 1, 3, dtype=np.int64)
    polys = vtk.vtkCellArray()
    polys.SetData(numpy_to_vtkIdTypeArray(offsets, deep=True),
                  numpy_to_vtkIdTypeArray(np.array(tris, dtype=np.int64).ravel(), deep=True))
    pd = vtk.vtkPolyData()
    pd.SetPoints(pts)
    pd.SetPolys(polys)
    return pd


def actors(shape, color, opacity=1.0, tolerance=0.05):
    """A shaded surface plus dark feature edges, for a crisp CAD look."""
    pd = polydata(shape, tolerance)
    if pd is None:
        return []
    normals = vtk.vtkPolyDataNormals()
    normals.SetInputData(pd)
    normals.SetFeatureAngle(30)
    normals.SplittingOn()
    surface = vtk.vtkPolyDataMapper()
    surface.SetInputConnection(normals.GetOutputPort())
    a = vtk.vtkActor()
    a.SetMapper(surface)
    p = a.GetProperty()
    p.SetColor(*color)
    p.SetOpacity(opacity)
    p.SetAmbient(0.25)
    p.SetDiffuse(0.75)
    p.SetSpecular(0.15)
    p.SetSpecularPower(20)

    edges = vtk.vtkFeatureEdges()
    edges.SetInputConnection(normals.GetOutputPort())
    edges.SetFeatureAngle(30)
    edges.BoundaryEdgesOn()
    edges.FeatureEdgesOn()
    edges.ManifoldEdgesOff()
    edges.NonManifoldEdgesOff()
    edge_mapper = vtk.vtkPolyDataMapper()
    edge_mapper.SetInputConnection(edges.GetOutputPort())
    edge_mapper.ScalarVisibilityOff()
    e = vtk.vtkActor()
    e.SetMapper(edge_mapper)
    e.GetProperty().SetColor(*(c * 0.35 for c in color))
    e.GetProperty().SetOpacity(opacity)
    e.GetProperty().SetLineWidth(1.0)
    return [a, e]


def render(items, path, direction, up=(0, 0, 1)):
    """Render [(shape, rgb, opacity, tolerance)] seen from `direction` (towards the
    model centre) into a PNG with a transparent background, cropped to the model."""
    ren = vtk.vtkRenderer()
    ren.SetBackground(1, 1, 1)
    ren.SetBackgroundAlpha(0.0)
    ren.SetUseDepthPeeling(1)
    ren.SetMaximumNumberOfPeels(8)
    ren.UseFXAAOn()
    for shape, color, opacity, tol in items:
        for a in actors(shape, color, opacity, tol):
            ren.AddActor(a)
    light_kit = vtk.vtkLightKit()
    light_kit.AddLightsToRenderer(ren)

    win = vtk.vtkRenderWindow()
    win.SetOffScreenRendering(1)
    win.SetAlphaBitPlanes(1)
    win.SetMultiSamples(0)
    win.AddRenderer(ren)
    win.SetSize(*SIZE)

    cam = ren.GetActiveCamera()
    d = np.array(direction, dtype=float)
    cam.SetFocalPoint(0, 0, 0)
    cam.SetPosition(*(-d / np.linalg.norm(d)))
    cam.SetViewUp(*up)
    ren.ResetCamera()
    ren.ResetCameraClippingRange()
    win.Render()

    w2i = vtk.vtkWindowToImageFilter()
    w2i.SetInput(win)
    w2i.SetInputBufferTypeToRGBA()
    w2i.ReadFrontBufferOff()
    w2i.Update()

    # crop to the pixels the model covers (alpha > 0), plus a margin
    img = w2i.GetOutput()
    w, h, _ = img.GetDimensions()
    alpha = vtk_to_numpy(img.GetPointData().GetScalars()).reshape(h, w, 4)[:, :, 3]
    ys, xs = np.nonzero(alpha)
    pad = int(MARGIN * max(w, h))
    crop = vtk.vtkExtractVOI()
    crop.SetInputData(img)
    crop.SetVOI(max(xs.min() - pad, 0), min(xs.max() + pad, w - 1),
                max(ys.min() - pad, 0), min(ys.max() + pad, h - 1), 0, 0)

    writer = vtk.vtkPNGWriter()
    writer.SetFileName(str(path))
    writer.SetInputConnection(crop.GetOutputPort())
    writer.Write()
    print("rendered", path.name)


def rgb(color, default=(0.6, 0.6, 0.6)):
    if color is None:
        return default, 1.0
    r, g, b, a = tuple(color)
    return (r, g, b), a


# ================================================================== the designs

def fan_cassette_views():
    out = fan_cassette.OUT
    out.mkdir(exist_ok=True)
    items = []
    for child in fan_cassette.assembly().children:
        fan = child.label.startswith("p12_pro")
        color, alpha = rgb(child.color, default=(0.18, 0.18, 0.2) if fan else (0.6, 0.6, 0.6))
        items.append((child, color, alpha, 0.2 if fan else 0.08))
    # lid side, from above the cable side corner; room side, from below
    render(items, out / "fan_cassette_top.png", direction=(0.55, 0.75, -0.75))
    render(items, out / "fan_cassette_bottom.png", direction=(0.55, 0.75, 0.75))


def rear_exhaust_grille_views():
    out = rear_exhaust_grille.OUT
    out.mkdir(exist_ok=True)
    items = [(rear_exhaust_grille.rear_exhaust_grille(), (0.93, 0.92, 0.86), 1.0, 0.05)]
    # back (clips, panel side) from above; front (room side, z = 0) from below
    render(items, out / "rear_exhaust_grille_back.png", direction=(-0.5, 0.8, -0.9))
    render(items, out / "rear_exhaust_grille_front.png", direction=(-0.5, 0.8, 0.9))


def pcb_colour(name):
    if name == "fan_controller_PCB":
        return (0.1, 0.45, 0.2)
    if "JST" in name or "XH" in name:
        return (0.95, 0.95, 0.9)
    if "Fan" in name:
        return (0.15, 0.15, 0.15)
    if "ESP32" in name:
        return (0.6, 0.6, 0.65)
    return (0.75, 0.75, 0.75)


def pcb_enclosure_views(pcb_step=None):
    out = pcb_enclosure.OUT
    out.mkdir(exist_ok=True)
    base, lid = pcb_enclosure.make_base(), pcb_enclosure.make_lid()
    base_item = (base, (0.3, 0.32, 0.36), 1.0, 0.03)
    pcb_items = []
    if pcb_step:
        import check_fit
        _, parts = check_fit.load_parts(pcb_step)
        pcb_items = [(s, pcb_colour(n), 1.0, 0.03) for n, s in parts]
    lid_colour = (0.88, 0.86, 0.8)
    # closed, from behind the connector end; open with the lid lifted 30 mm, from the front
    render([base_item, (lid, lid_colour, 1.0, 0.03)] + pcb_items,
           out / "pcb_enclosure_closed.png", direction=(-1.2, -1.6, -1.2))
    render([base_item, (lid.moved(Location((0, 0, 30))), lid_colour, 1.0, 0.03)] + pcb_items,
           out / "pcb_enclosure_open.png", direction=(-1.4, 1.7, -1.5))


if __name__ == "__main__":
    fan_cassette_views()
    rear_exhaust_grille_views()
    pcb_enclosure_views(sys.argv[1] if len(sys.argv) > 1 else None)
