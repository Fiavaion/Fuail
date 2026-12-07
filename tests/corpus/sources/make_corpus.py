"""Writes the drafting sources for the exported import corpus and the expected measurements.

The test pieces are defined here, in millimetres, as exact geometry. From that one definition
this script writes
  - the pattern files drafted for Seamly2D (.sm2d) and Valentina (.val) in tests/corpus/sources,
  - the SVG documents that Inkscape opens and re-saves, in tests/corpus/sources,
  - the sidecar of true measurements, <name>.expect.json, beside each exported file in
    tests/corpus/svg and tests/corpus/dxf.
The sidecars come from this geometry, computed at high precision with mpmath, never from
Fuail's importers. The programs that turn the sources into the corpus files, and the commands,
are listed in tests/corpus/README.md.

Usage (from any directory; needs mpmath):
  python make_corpus.py             write the sources and the sidecars
  python make_corpus.py export      also run the programs, named by the environment variables
                                    SEAMLY2D, VALENTINA and INKSCAPE (default: found on PATH)
"""

import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import mpmath

mpmath.mp.dps = 40
HERE = Path(__file__).resolve().parent
CORPUS = HERE.parent
MM_PER = {"mm": 1.0, "cm": 10.0, "inch": 25.4, "in": 25.4, "px": 25.4 / 96.0}

SEAMLY2D = "Seamly2D 2026.12.7.131"
VALENTINA = "Valentina 0.7.53"
INKSCAPE = "Inkscape 1.4.4 (dcaf3e7)"

# ---------------------------------------------------------------------------------------------
# Geometry. A loop is a list of segments, each ("L", p0, p1), ("C", p0, p1, p2, p3) or
# ("A", centre, radius, degrees_from, degrees_to). Points are (x, y) in mm, y down.


def poly(points):
    return [("L", points[i], points[(i + 1) % len(points)]) for i in range(len(points))]


def moved(loop, dx, dy):
    def m(p):
        return (p[0] + dx, p[1] + dy)

    out = []
    for s in loop:
        if s[0] == "A":
            out.append(("A", m(s[1]), s[2], s[3], s[4]))
        else:
            out.append((s[0],) + tuple(m(p) for p in s[1:]))
    return out


RECT = poly([(0, 0), (100, 0), (100, 200), (0, 200)])
TRIANGLE = poly([(0, 0), (120, 0), (0, 90)])  # right angle at the origin, legs 120 and 90
BODICE = poly(  # bodice front: neck, shoulder, armhole, side, waist dart, centre front
    [(0, 60), (70, 0), (190, 30), (200, 180), (190, 420), (140, 420), (120, 300), (100, 420),
     (0, 420)]
)
CURVE = [  # a straight top and sides, and one cubic Bezier hem
    ("L", (0, 0), (200, 0)),
    ("L", (200, 0), (200, 150)),
    ("C", (200, 150), (150, 230), (50, 70), (0, 150)),
    ("L", (0, 150), (0, 0)),
]
CIRCLE_R = 75.0
CIRCLE = [("A", (0, 0), CIRCLE_R, 0, 180), ("A", (0, 0), CIRCLE_R, 180, 360)]
HOLE_OUTER = poly([(0, 0), (200, 0), (200, 150), (0, 150)])
HOLE_INNER = poly([(70, 55), (130, 55), (130, 95), (70, 95)])


def cubic_point(c, t):
    p0, p1, p2, p3 = c
    u = 1 - t
    return tuple(u**3 * p0[i] + 3 * u * u * t * p1[i] + 3 * u * t * t * p2[i] + t**3 * p3[i]
                 for i in range(2))


def cubic_length(c):
    p0, p1, p2, p3 = [tuple(mpmath.mpf(v) for v in p) for p in c]

    def speed(t):
        u = 1 - t
        d = [3 * u * u * (p1[i] - p0[i]) + 6 * u * t * (p2[i] - p1[i]) + 3 * t * t * (p3[i] - p2[i])
             for i in range(2)]
        return mpmath.sqrt(d[0] ** 2 + d[1] ** 2)

    return mpmath.quad(speed, [0, 0.25, 0.5, 0.75, 1])


def cubic_extremes(c):
    """Parameter values where x or y of the cubic is extreme (ends included)."""
    ts = [0.0, 1.0]
    for i in range(2):
        a = [p[i] for p in c]
        # derivative / 3 = A t^2 + B t + C
        A = -a[0] + 3 * a[1] - 3 * a[2] + a[3]
        B = 2 * (a[0] - 2 * a[1] + a[2])
        C = a[1] - a[0]
        if abs(A) < 1e-12:
            if abs(B) > 1e-12:
                ts.append(-C / B)
        else:
            disc = B * B - 4 * A * C
            if disc >= 0:
                r = math.sqrt(disc)
                ts += [(-B + r) / (2 * A), (-B - r) / (2 * A)]
    return [t for t in ts if 0 <= t <= 1]


def transform_point(m, p):
    a, b, c, d, e, f = m
    return (a * p[0] + c * p[1] + e, b * p[0] + d * p[1] + f)


def loop_area(loop):
    """Area enclosed by a loop (mm^2), by Green's theorem: 1/2 the integral of x dy - y dx."""
    twice = mpmath.mpf(0)
    for s in loop:
        if s[0] == "L":
            (x0, y0), (x1, y1) = s[1], s[2]
            twice += mpmath.mpf(x0) * y1 - mpmath.mpf(x1) * y0
        elif s[0] == "C":
            c = [tuple(mpmath.mpf(v) for v in p) for p in s[1:]]

            def integrand(t, c=c):
                u = 1 - t
                x, y = cubic_point(c, t)
                d = [3 * u * u * (c[1][i] - c[0][i]) + 6 * u * t * (c[2][i] - c[1][i])
                     + 3 * t * t * (c[3][i] - c[2][i]) for i in range(2)]
                return x * d[1] - y * d[0]

            twice += mpmath.quad(integrand, [0, 0.5, 1])
        else:
            (cx, cy), r = s[1], mpmath.mpf(s[2])
            a0, a1 = mpmath.radians(s[3]), mpmath.radians(s[4])
            twice += (cx * r * (mpmath.sin(a1) - mpmath.sin(a0))
                      - cy * r * (mpmath.cos(a1) - mpmath.cos(a0)) + r * r * (a1 - a0))
    return abs(twice) / 2


def measure(loop, m=(1, 0, 0, 1, 0, 0)):
    """Bounding-box width, height, perimeter (mm) and area (mm^2) of a loop under a similarity
    transform."""
    scale = math.sqrt(abs(m[0] * m[3] - m[1] * m[2]))
    xs, ys = [], []
    perimeter = mpmath.mpf(0)
    for s in loop:
        if s[0] == "L":
            p0, p1 = (transform_point(m, p) for p in s[1:])
            xs += [p0[0], p1[0]]
            ys += [p0[1], p1[1]]
            perimeter += mpmath.sqrt((mpmath.mpf(p1[0]) - p0[0]) ** 2 + (mpmath.mpf(p1[1]) - p0[1]) ** 2)
        elif s[0] == "C":
            c = [transform_point(m, p) for p in s[1:]]
            for t in cubic_extremes(c):
                x, y = cubic_point(c, t)
                xs.append(x)
                ys.append(y)
            perimeter += cubic_length(c)
        else:  # arcs only appear as full circles here; a similarity keeps them circles
            centre = transform_point(m, s[1])
            r = s[2] * scale
            xs += [centre[0] - r, centre[0] + r]
            ys += [centre[1] - r, centre[1] + r]
            perimeter += mpmath.mpf(r) * mpmath.pi * (s[4] - s[3]) / 180
    return {
        "width": round(max(xs) - min(xs), 6),
        "height": round(max(ys) - min(ys), 6),
        "perimeter": round(float(perimeter), 6),
        "area": round(float(loop_area(loop) * abs(m[0] * m[3] - m[1] * m[2])), 4),
    }


def rotation(degrees, tx=0.0, ty=0.0, scale=1.0):
    r = math.radians(degrees)
    return (scale * math.cos(r), scale * math.sin(r), -scale * math.sin(r), scale * math.cos(r), tx, ty)


# ---------------------------------------------------------------------------------------------
# Seamly2D and Valentina pattern files. Both read the same draft; the element names differ.


def fmt(v):
    return f"{v:.10f}".rstrip("0").rstrip(".") if v != int(v) else str(int(v))


def pattern_xml(dialect, unit, pieces, title):
    """dialect: 'seamly2d' or 'valentina'. pieces: (name, outline, holes, seam_allowance_mm)."""
    k = MM_PER[unit]
    calc, model, piece_xml = [], [], []
    next_id = [1]
    points = {}

    def new_id():
        next_id[0] += 1
        return next_id[0] - 1

    def calc_point(p):
        key = (round(p[0], 9), round(p[1], 9))
        if key not in points:
            i = new_id()
            points[key] = i
            calc.append(f'<point id="{i}" mx="1" my="1" name="P{i}" type="single" '
                        f'x="{fmt(p[0] / k)}" y="{fmt(p[1] / k)}"/>')
        return points[key]

    def model_point(p):
        i = new_id()
        model.append(f'<point id="{i}" idObject="{calc_point(p)}" inUse="true" mx="1" my="1" '
                     f'type="modeling"/>')
        return f'<node idObject="{i}" type="NodePoint"/>'

    def loop_nodes(loop):
        nodes = []
        for s in loop:
            if s[0] == "L":
                nodes.append(model_point(s[1]))
            elif s[0] == "C":
                nodes.append(model_point(s[1]))
                ids = [calc_point(p) for p in s[1:]]
                sid = new_id()
                calc.append(f'<spline color="black" id="{sid}" point1="{ids[0]}" point2="{ids[1]}" '
                            f'point3="{ids[2]}" point4="{ids[3]}" type="cubicBezier"/>')
                mid = new_id()
                model.append(f'<spline id="{mid}" idObject="{sid}" inUse="true" type="modelingSpline"/>')
                nodes.append(f'<node idObject="{mid}" reverse="0" type="NodeSpline"/>')
            else:
                centre = calc_point(s[1])
                aid = new_id()
                calc.append(f'<arc angle1="{fmt(s[3])}" angle2="{fmt(s[4])}" center="{centre}" '
                            f'color="black" id="{aid}" radius="{fmt(s[2] / k)}" type="simple"/>')
                mid = new_id()
                model.append(f'<arc id="{mid}" idObject="{aid}" inUse="true" type="modeling"/>')
                nodes.append(f'<node idObject="{mid}" reverse="0" type="NodeArc"/>')
        return nodes

    for name, outline, holes, allowance in pieces:
        nodes = loop_nodes(outline)
        paths = []
        for hole in holes:
            hnodes = loop_nodes(hole) + [model_point(hole[0][1])]  # closed: back to the start
            pid = new_id()
            pen = ' lineType="solidLine"' if dialect == "seamly2d" else ""
            model.append(f'<path cut="true" id="{pid}"{pen} name="Cut-out" type="2">'
                         f'<nodes>{"".join(hnodes)}</nodes></path>')
            paths.append(pid)
        pid = new_id()
        tag = "piece" if dialect == "seamly2d" else "detail"
        ipaths = ("<iPaths>" + "".join(f'<record path="{p}"/>' for p in paths) + "</iPaths>"
                  if paths else "")
        piece_xml.append(
            f'<{tag} closed="1" id="{pid}" mx="0" my="0" name="{name}" '
            f'seamAllowance="{1 if allowance else 0}" version="2" width="{fmt((allowance or 10) / k)}">'
            '<data annotation="" foldPosition="" fontSize="0" height="" letter="" mx="0" my="0" '
            'onFold="false" orientation="" quantity="1" rotation="" rotationWay="" tilt="" '
            'visible="false" width=""/>'
            '<patternInfo fontSize="0" height="" mx="0" my="0" rotation="" visible="false" width=""/>'
            '<grainline arrows="0" length="" mx="0" my="0" rotation="" visible="false"/>'
            f'<nodes>{"".join(nodes)}</nodes>{ipaths}</{tag}>'
        )

    block, plural = ("draftBlock", "pieces") if dialect == "seamly2d" else ("draw", "details")
    version = "0.6.8" if dialect == "seamly2d" else "0.6.0"
    nl = "\n            "
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\n<pattern>\n'
        f"    <version>{version}</version>\n    <unit>{unit}</unit>\n"
        f"    <description>Fuail import corpus: {title}. CC0 1.0.</description>\n"
        "    <notes/>\n    <measurements/>\n    <increments/>\n"
        f'    <{block} name="Corpus">\n        <calculation>{nl}{nl.join(calc)}\n        </calculation>\n'
        f"        <modeling>{nl}{nl.join(model)}\n        </modeling>\n"
        f"        <{plural}>{nl}{nl.join(piece_xml)}\n        </{plural}>\n"
        f"    </{block}>\n</pattern>\n"
    )


# ---------------------------------------------------------------------------------------------
# SVG documents for Inkscape.


def svg_path_d(loop, k):
    def p(q):
        return f"{fmt(q[0] / k)},{fmt(q[1] / k)}"

    parts = [f"M {p(loop[0][1])}"]
    for s in loop:
        if s[0] == "L":
            parts.append(f"L {p(s[2])}")
        elif s[0] == "C":
            parts.append(f"C {p(s[2])} {p(s[3])} {p(s[4])}")
    parts.append("Z")
    return " ".join(parts)


def svg_doc(unit, width, height, body, user_unit_mm=None):
    """A document `width` x `height` in `unit` whose user unit is `user_unit_mm` mm."""
    uu = user_unit_mm or MM_PER[unit]
    vw, vh = width * MM_PER[unit] / uu, height * MM_PER[unit] / uu
    size = f'width="{fmt(width)}{"" if unit == "px" else unit}" height="{fmt(height)}{"" if unit == "px" else unit}"'
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<svg xmlns="http://www.w3.org/2000/svg" '
        'xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" '
        f'{size} viewBox="0 0 {fmt(vw)} {fmt(vh)}">\n'
        "  <title>Fuail import corpus, CC0 1.0</title>\n"
        f"{body}</svg>\n"
    )


def layer(label, content, transform=None):
    t = f' transform="{transform}"' if transform else ""
    return (f'  <g inkscape:groupmode="layer" inkscape:label="{label}" id="{label.lower()}"{t}>\n'
            f"{content}  </g>\n")


def path(loop, k, extra=""):
    return f'    <path d="{svg_path_d(loop, k)}" fill="none" stroke="#000"{extra}/>\n'


# ---------------------------------------------------------------------------------------------
# The corpus.

SOURCES = {}  # file name in sources/ -> text
EXPECT = {}  # corpus path (relative to tests/corpus) -> sidecar


def expect(rel, source, pieces):
    EXPECT[rel] = {"source": source, "synthetic": False, "pieces": pieces}


# Pattern-tool drafts. (source base name, unit, pieces, title)
DRAFTS = {
    "rect_mm": ("mm", [("Rectangle", RECT, [], 0)], "rectangle 100 x 200 mm"),
    "triangle_cm": ("cm", [("Triangle", TRIANGLE, [], 0)], "right triangle 120 x 90 mm"),
    "triangle_inch": ("inch", [("Triangle", TRIANGLE, [], 0)], "right triangle 120 x 90 mm"),
    "bodice_mm": ("mm", [("Bodice", BODICE, [], 0)], "bodice front with a waist dart"),
    "bodice_sa_mm": ("mm", [("Bodice", BODICE, [], 10)],
                     "bodice front with a waist dart, 10 mm seam allowance"),
    "curve_inch": ("inch", [("Curve", CURVE, [], 0)], "piece with one cubic Bezier hem"),
    "curve_mm": ("mm", [("Curve", CURVE, [], 0)], "piece with one cubic Bezier hem"),
    "circle_mm": ("mm", [("Circle", moved(CIRCLE, 100, 100), [], 0)], "circle radius 75 mm"),
    "circle_cm": ("cm", [("Circle", moved(CIRCLE, 100, 100), [], 0)], "circle radius 75 mm"),
    "hole_cm": ("cm", [("Hole", HOLE_OUTER, [HOLE_INNER], 0)],
                "rectangle 200 x 150 mm with a 60 x 40 mm cut-out"),
    "hole_mm": ("mm", [("Hole", HOLE_OUTER, [HOLE_INNER], 0)],
                "rectangle 200 x 150 mm with a 60 x 40 mm cut-out"),
    "rect_cm": ("cm", [("Rectangle", RECT, [], 0)], "rectangle 100 x 200 mm"),
    "multi_mm": ("mm", [("Rectangle", RECT, [], 0), ("Triangle", moved(TRIANGLE, 150, 0), [], 0),
                        ("Bodice", moved(BODICE, 320, 0), [], 0)],
                 "three pieces: rectangle, triangle, bodice"),
    "multi_inch": ("inch", [("Rectangle", RECT, [], 0), ("Curve", moved(CURVE, 150, 0), [], 0),
                            ("Circle", moved(CIRCLE, 450, 100), [], 0)],
                   "three pieces: rectangle, curve, circle"),
}

# Exports from the pattern programs: (corpus file, program, draft, flavour)
SEAMLY_FORMATS = {19: "DXF-AAMA R10", 20: "DXF-AAMA R11/12", 21: "DXF-AAMA R13",
                  22: "DXF-AAMA R14", 23: "DXF-AAMA 2000", 24: "DXF-AAMA 2004", 0: "SVG"}
# Valentina's SVG export is left out: see "Not included" in ../README.md.
VALENTINA_FORMATS = {16: "DXF-AAMA", 25: "DXF-ASTM"}
EXPORTS = [
    ("dxf/seamly2d_rect_mm_aama_r12.dxf", "seamly2d", "rect_mm", 20),
    ("dxf/seamly2d_triangle_cm_aama_r10.dxf", "seamly2d", "triangle_cm", 19),
    ("dxf/seamly2d_bodice_mm_aama_r13.dxf", "seamly2d", "bodice_mm", 21),
    ("dxf/seamly2d_bodice_sa_mm_aama_r12.dxf", "seamly2d", "bodice_sa_mm", 20),
    ("dxf/seamly2d_curve_inch_aama_2000.dxf", "seamly2d", "curve_inch", 23),
    ("dxf/seamly2d_circle_mm_aama_r14.dxf", "seamly2d", "circle_mm", 22),
    ("dxf/seamly2d_hole_cm_aama_2004.dxf", "seamly2d", "hole_cm", 24),
    ("dxf/seamly2d_multi_mm_aama_r12.dxf", "seamly2d", "multi_mm", 20),
    ("dxf/valentina_rect_cm_aama.dxf", "valentina", "rect_cm", 16),
    ("dxf/valentina_triangle_inch_astm.dxf", "valentina", "triangle_inch", 25),
    ("dxf/valentina_bodice_mm_aama.dxf", "valentina", "bodice_mm", 16),
    ("dxf/valentina_curve_mm_astm.dxf", "valentina", "curve_mm", 25),
    ("dxf/valentina_circle_cm_aama.dxf", "valentina", "circle_cm", 16),
    ("dxf/valentina_hole_mm_aama.dxf", "valentina", "hole_mm", 16),
    ("dxf/valentina_multi_inch_astm.dxf", "valentina", "multi_inch", 25),
    ("svg/seamly2d_multi_mm.svg", "seamly2d", "multi_mm", 0),
    ("svg/seamly2d_bodice_sa_mm.svg", "seamly2d", "bodice_sa_mm", 0),
]
# Exported files known to leave out a piece's holes (see "Known limits" in ../README.md): their
# sidecars give no hole count.
HOLES_NOT_WRITTEN = {"dxf/seamly2d_hole_cm_aama_2004.dxf"}


def program_name(program, fmt_number):
    if program == "seamly2d":
        return f"{SEAMLY2D}, export {SEAMLY_FORMATS[fmt_number]} (format {fmt_number}), details only"
    return f"{VALENTINA}, export {VALENTINA_FORMATS[fmt_number]} (format {fmt_number}), details only"


def build_pattern_tools():
    used = {(prog, draft) for _, prog, draft, _ in EXPORTS}
    for prog, draft in sorted(used):
        unit, pieces, title = DRAFTS[draft]
        ext = ".sm2d" if prog == "seamly2d" else ".val"
        SOURCES[f"{prog}_{draft}{ext}"] = pattern_xml(prog, unit, pieces, title)
    for rel, prog, draft, number in EXPORTS:
        unit, pieces, title = DRAFTS[draft]
        expect(rel, f"{program_name(prog, number)}; drafted in sources/{prog}_{draft}"
               f"{'.sm2d' if prog == 'seamly2d' else '.val'} ({unit}): {title}",
               [dict(measure(outline),
                     # Only the SVG exports carry the piece name (as a group id).
                     **({"name": name} if rel.startswith("svg/") else {}),
                     **({} if rel in HOLES_NOT_WRITTEN else {"holes": len(holes)}))
                for name, outline, holes, _ in pieces])


# Inkscape documents: (corpus file, source file, export mode, svg text, expected pieces)
def build_inkscape():
    docs = []

    # 1. mm document, a <rect> element.
    body = layer("Pattern", '    <rect x="20" y="20" width="100" height="200" fill="none" stroke="#000"/>\n')
    docs.append(("rect_mm", "plain", svg_doc("mm", 210, 297, body), [measure(RECT)]))

    # 2. cm document (user unit 1 cm), the triangle as a <polygon> in a layer.
    pts = " ".join(f"{fmt((x + 20) / 10)},{fmt((y + 20) / 10)}" for (_, (x, y), _) in TRIANGLE)
    body = layer("Pieces", f'    <polygon points="{pts}" fill="none" stroke="#000"/>\n')
    docs.append(("triangle_cm", "inkscape", svg_doc("cm", 20, 20, body), [measure(TRIANGLE)]))

    # 3. mm document, the bodice in a layer rotated and moved by a transform.
    m = rotation(30, 150, 20)
    body = layer("Bodice", path(BODICE, 1.0), "translate(150,20) rotate(30)")
    docs.append(("bodice_layer_transform_mm", "plain", svg_doc("mm", 500, 500, body),
                 [measure(BODICE, m)]))

    # 4. inch document (user unit 1 in), the cubic piece.
    body = layer("Pattern", path(moved(CURVE, 25.4, 25.4), 25.4))
    docs.append(("curve_inch", "plain", svg_doc("in", 10, 10, body), [measure(CURVE)]))

    # 5. mm document, <circle> converted to a path by Inkscape (object-to-path).
    body = layer("Pattern", '    <circle cx="100" cy="100" r="75" fill="none" stroke="#000"/>\n')
    docs.append(("circle_to_path_mm", "plain-to-path", svg_doc("mm", 210, 210, body),
                 [measure(CIRCLE)]))

    # 6. px document (96 px per inch, no unit on width and height), a <circle> element kept.
    px = 96.0 / 25.4
    body = layer("Pattern", f'    <circle cx="{fmt(100 * px)}" cy="{fmt(100 * px)}" '
                            f'r="{fmt(75 * px)}" fill="none" stroke="#000"/>\n')
    docs.append(("circle_px", "inkscape", svg_doc("px", 800, 800, body), [measure(CIRCLE)]))

    # 7. mm document, the piece with a hole as one path of two sub-paths, even-odd fill.
    d = svg_path_d(moved(HOLE_OUTER, 10, 10), 1.0) + " " + svg_path_d(moved(HOLE_INNER, 10, 10), 1.0)
    body = layer("Pattern", f'    <path d="{d}" fill="#ccc" fill-rule="evenodd" stroke="#000"/>\n')
    docs.append(("hole_mm", "plain", svg_doc("mm", 250, 200, body),
                 [dict(measure(HOLE_OUTER), holes=1)]))

    # 8. mm document, three pieces in three layers, one layer moved.
    body = (layer("Front", path(moved(BODICE, 10, 10), 1.0))
            + layer("Back", path(moved(RECT, 230, 10), 1.0))
            + layer("Facing", path(TRIANGLE, 1.0), "translate(350,10)"))
    docs.append(("multi_layers_mm", "inkscape", svg_doc("mm", 500, 450, body),
                 [measure(BODICE), measure(RECT), measure(TRIANGLE)]))

    # 9. mm document with a scaled viewBox (user unit 0.5 mm): rectangle rotated 90 degrees.
    m = rotation(90, 300, 20)
    body = layer("Pattern", f'    <rect x="0" y="0" width="200" height="400" fill="none" '
                            f'stroke="#000" transform="translate(600,40) rotate(90)"/>\n')
    docs.append(("rect_rotated_halfmm", "plain-to-path", svg_doc("mm", 400, 300, body, 0.5),
                 [measure(RECT, m)]))

    # 10. cm document (user unit 1 cm): the cubic piece drawn in mm inside a group scaled by 0.1.
    body = layer("Pattern", f'    <g transform="translate(2,2) scale(0.1)">\n'
                            f'  {path(CURVE, 1.0)}    </g>\n')
    docs.append(("curve_nested_groups_cm", "plain", svg_doc("cm", 30, 30, body), [measure(CURVE)]))

    # 11. inch document, the bodice rotated by -15 degrees about a point, as Inkscape SVG.
    m = rotation(-15, 0, 0)
    body = layer("Pattern", f'    <g transform="translate(1,6) rotate(-15)">\n  {path(BODICE, 25.4)}    </g>\n')
    docs.append(("bodice_rotated_inch", "inkscape", svg_doc("in", 12, 24, body), [measure(BODICE, m)]))

    modes = {"plain": "plain SVG", "inkscape": "Inkscape SVG",
             "plain-to-path": "plain SVG after Object to Path"}
    for name, mode, text, pieces in docs:
        for piece in pieces:
            piece.setdefault("holes", 0)
        src = f"inkscape_{name}.svg"
        SOURCES[src] = text
        expect(f"svg/inkscape_{name}.svg",
               f"{INKSCAPE}, opened and saved as {modes[mode]}; source sources/{src}", pieces)
    return docs


def export(docs, tools):
    """Runs the three programs on the sources and copies their output into the corpus."""
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        for rel, prog, draft, number in EXPORTS:
            name = f"{prog}_{draft}{'.sm2d' if prog == 'seamly2d' else '.val'}"
            out = tmp / Path(rel).stem
            out.mkdir()
            # A copy: Valentina upgrades an older pattern file in place and leaves a backup.
            src = tmp / f"{out.name}-{name}"
            shutil.copyfile(HERE / name, src)
            subprocess.run([tools[prog], "-b", "export", "-d", str(out), "-f", str(number),
                            "--exportOnlyDetails", str(src)], check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            made = sorted(out.iterdir())
            if len(made) != 1:
                sys.exit(f"{rel}: expected one exported file, got {[p.name for p in made]}")
            scrub(made[0], CORPUS / rel, tmp)
        for name, mode, _, _ in docs:
            src = HERE / f"inkscape_{name}.svg"
            out = tmp / f"inkscape_{name}.svg"
            args = [tools["inkscape"], f"--export-filename={out}"]
            if mode != "inkscape":
                args.append("--export-plain-svg")
            if mode == "plain-to-path":
                args.append("--actions=select-all:all;object-to-path")
            subprocess.run(args + [str(src)], check=True, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL)
            scrub(out, CORPUS / "svg" / out.name, tmp)


def scrub(src, dst, tmp):
    """Copies an exported file, removing the temporary folder and file names programs embed."""
    text = src.read_text(encoding="utf-8")
    text = text.replace(str(tmp).replace("\\", "/"), "").replace(str(tmp), "")
    text = re.sub(r'\s+(sodipodi:docname|inkscape:export-filename)="[^"]*"', "", text)
    dst.write_text(text, encoding="utf-8", newline="")


def main():
    build_pattern_tools()
    docs = build_inkscape()
    for name, text in SOURCES.items():
        (HERE / name).write_text(text, encoding="utf-8", newline="\n")
    for rel, data in EXPECT.items():
        target = CORPUS / Path(rel).with_suffix(".expect.json")
        target.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8", newline="\n")
    if sys.argv[1:] == ["export"]:
        tools = {k: os.environ.get(k.upper(), k) for k in ("seamly2d", "valentina", "inkscape")}
        export(docs, tools)


if __name__ == "__main__":
    main()
