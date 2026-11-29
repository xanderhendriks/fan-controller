"""Tiny vector backend for the 1:1 cutting templates: writes the same drawing as
PDF (for printing) and SVG (for a quick look in a browser). No dependencies.

Page coordinates are millimetres on an A4 landscape sheet, origin bottom-left,
y up. A PDF printed at 100 % / "Actual size" is true to scale.
"""

import math
import os
from pathlib import Path

PAGE_W, PAGE_H = 297.0, 210.0            # A4 landscape

# Printed in the corner of every template, so a sheet on the bench can be
# matched to its release. The mechanical workflow sets it to the release version.
REVISION = os.environ.get("MECH_VERSION", "dev")


class Canvas:
    def __init__(self):
        self.pdf = []
        self.svg = []

    def path(self, pts, closed=True, width=0.25, color=(0, 0, 0), dash=None, fill=None):
        pdf = [f"{width:.3f} w", "{:.3f} {:.3f} {:.3f} RG".format(*color),
               f"[{' '.join(f'{d:.2f}' for d in dash)}] 0 d" if dash else "[] 0 d"]
        if fill:
            pdf.append("{:.3f} {:.3f} {:.3f} rg".format(*fill))
        x0, y0 = pts[0]
        pdf.append(f"{x0:.3f} {y0:.3f} m")
        for x, y in pts[1:]:
            pdf.append(f"{x:.3f} {y:.3f} l")
        op = ("b" if fill else "s") if closed else "S"
        pdf.append(op)
        self.pdf += pdf
        d = "M " + " L ".join(f"{x:.3f},{PAGE_H - y:.3f}" for x, y in pts) + (" Z" if closed else "")
        self.svg.append(
            f'<path d="{d}" fill="{_rgb(fill) if fill else "none"}" stroke="{_rgb(color)}" '
            f'stroke-width="{width}"' + (f' stroke-dasharray="{",".join(map(str, dash))}"' if dash else "") + "/>")

    def line(self, a, b, **kw):
        self.path([a, b], closed=False, **kw)

    def circle(self, c, r, width=0.25, color=(0, 0, 0), dash=None):
        n = 72
        self.path([(c[0] + r * math.cos(2 * math.pi * i / n), c[1] + r * math.sin(2 * math.pi * i / n))
                   for i in range(n)], width=width, color=color, dash=dash)

    def text(self, pos, s, size=3.0, color=(0, 0, 0), anchor="start", bold=False):
        x, y = pos
        w = _text_width(s, size)
        if anchor == "middle":
            x -= w / 2
        elif anchor == "end":
            x -= w
        esc = s.replace("\\", "\\\\").replace("(", "\\(").replace(")", "\\)")
        self.pdf.append("{:.3f} {:.3f} {:.3f} rg".format(*color))
        self.pdf.append(f"BT /{'F2' if bold else 'F1'} {size:.2f} Tf {x:.3f} {y:.3f} Td ({esc}) Tj ET")
        s_xml = s.replace("&", "&amp;").replace("<", "&lt;")
        self.svg.append(
            f'<text x="{x:.3f}" y="{PAGE_H - y:.3f}" font-family="Helvetica,Arial,sans-serif" '
            f'font-size="{size}" font-weight="{"bold" if bold else "normal"}" fill="{_rgb(color)}">{s_xml}</text>')

    # -- output --
    def write_pdf(self, fn):
        k = 72 / 25.4
        content = (f"{k:.6f} 0 0 {k:.6f} 0 0 cm\n1 J 1 j\n" + "\n".join(self.pdf)).encode("cp1252")
        objs = [
            b"<< /Type /Catalog /Pages 2 0 R >>",
            b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
            f"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {PAGE_W * k:.2f} {PAGE_H * k:.2f}] "
            f"/Resources << /Font << /F1 5 0 R /F2 6 0 R >> >> /Contents 4 0 R >>".encode(),
            b"<< /Length " + str(len(content)).encode() + b" >>\nstream\n" + content + b"\nendstream",
            b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>",
            b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >>",
        ]
        out = bytearray(b"%PDF-1.4\n")
        offs = []
        for i, o in enumerate(objs, 1):
            offs.append(len(out))
            out += f"{i} 0 obj\n".encode() + o + b"\nendobj\n"
        xref = len(out)
        out += f"xref\n0 {len(objs) + 1}\n0000000000 65535 f \n".encode()
        for o in offs:
            out += f"{o:010d} 00000 n \n".encode()
        out += f"trailer\n<< /Size {len(objs) + 1} /Root 1 0 R >>\nstartxref\n{xref}\n%%EOF\n".encode()
        Path(fn).write_bytes(out)

    def write_svg(self, fn):
        Path(fn).write_text(
            f'<svg xmlns="http://www.w3.org/2000/svg" width="{PAGE_W}mm" height="{PAGE_H}mm" '
            f'viewBox="0 0 {PAGE_W} {PAGE_H}">\n<rect width="100%" height="100%" fill="white"/>\n'
            + "\n".join(self.svg) + "\n</svg>\n", encoding="utf-8")

    def write(self, out_dir, stem):
        """Write <stem>.pdf and <stem>.svg into out_dir; returns the PDF path."""
        Path(out_dir).mkdir(exist_ok=True)
        pdf = Path(out_dir) / f"{stem}.pdf"
        self.write_pdf(pdf)
        self.write_svg(Path(out_dir) / f"{stem}.svg")
        return pdf


def _rgb(c):
    return "#%02x%02x%02x" % tuple(int(v * 255) for v in c)


def _text_width(s, size):
    return 0.52 * size * len(s)   # Helvetica average; only used for centring labels
