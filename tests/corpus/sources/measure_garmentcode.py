"""Writes the expected measurements of the GarmentCode corpus files (FR-IMP-06, NFR-QUAL-06).

    python tests/corpus/sources/measure_garmentcode.py

For each garmentcode/<name>_specification.json it writes <name>.expect.json. Panels are measured by
walking densely along every edge, circular arcs by the end-point form of the SVG standard. Which
ends of a seam go together is taken from where the file places the panels round the body, not
from the order of its edges. Nothing here is shared with Fuáil's importer. Needs numpy.
"""

import json
from pathlib import Path

import numpy as np

CORPUS = Path(__file__).resolve().parent.parent / "garmentcode"
STEPS = 200_001


def arc(a, b, radius, large, sweep):
    """SVG 1.1, F.6.5, for a circle; angles grow towards +y whichever way y is drawn."""
    half = (a - b) / 2
    r = max(radius, float(np.hypot(*half)))
    square = max(0.0, (r * r - half @ half) / (half @ half))
    sign = -1.0 if bool(large) == bool(sweep) else 1.0
    centre = sign * np.sqrt(square) * np.array([half[1], -half[0]]) + (a + b) / 2
    first = np.arctan2(*(a - centre)[::-1])
    turn = np.arctan2(*(b - centre)[::-1]) - first
    if sweep and turn < 0:
        turn += 2 * np.pi
    if not sweep and turn > 0:
        turn -= 2 * np.pi
    angle = first + turn * np.linspace(0, 1, STEPS)
    return centre + r * np.column_stack([np.cos(angle), np.sin(angle)])


def walk(a, b, curvature):
    if curvature is None:
        return np.array([a, b])
    kind, params = curvature["type"], curvature["params"]
    if kind == "circle":
        # The file's y points up, the standard's down, and "right" is seen in the file's own way
        # up: there an arc bulging to the right turns anticlockwise, towards growing angles.
        return arc(a, b, params[0], params[1], params[2])
    along = b - a
    left = np.array([-along[1], along[0]])
    points = [a] + [a + x * along + y * left for x, y in params] + [b]
    t = np.linspace(0, 1, STEPS)[:, None]
    while len(points) > 1:  # de Casteljau
        points = [(1 - t) * p + t * q for p, q in zip(points, points[1:])]
    return points[0]


def rotation(degrees):
    x, y, z = np.radians(degrees)
    rx = np.array([[1, 0, 0], [0, np.cos(x), -np.sin(x)], [0, np.sin(x), np.cos(x)]])
    ry = np.array([[np.cos(y), 0, np.sin(y)], [0, 1, 0], [-np.sin(y), 0, np.cos(y)]])
    rz = np.array([[np.cos(z), -np.sin(z), 0], [np.sin(z), np.cos(z), 0], [0, 0, 1]])
    return rz @ ry @ rx  # "xyz" Euler angles, as Maya


def measure(path):
    spec = json.loads(path.read_text(encoding="utf-8"))
    mm = 1000.0 / spec["properties"]["units_in_meter"]
    pieces, corners, placed, faces = [], {}, {}, {}
    for name, panel in spec["pattern"]["panels"].items():
        vertices = np.array(panel["vertices"], float)
        ends = [e["endpoints"] for e in panel["edges"]]
        line = np.vstack([walk(vertices[i], vertices[j], e.get("curvature"))[:-1]
                          for (i, j), e in zip(ends, panel["edges"])]) * mm
        step = np.roll(line, -1, axis=0) - line
        x, y = line.T
        area = float((x * np.roll(y, -1) - np.roll(x, -1) * y).sum()) / 2
        low, high = line.min(axis=0), line.max(axis=0)
        pieces.append({"name": name.replace("_", " "),
                       "width": round(high[0] - low[0], 6), "height": round(high[1] - low[1], 6),
                       "perimeter": round(float(np.hypot(*step.T).sum()), 6),
                       "area": round(abs(area), 4)})
        solid = np.column_stack([vertices, np.zeros(len(vertices))])
        faces[name] = rotation(panel["rotation"])[:, 2] * np.sign(area)
        world = (solid @ rotation(panel["rotation"]).T + panel["translation"]) * mm
        placed[name] = [(world[i], world[j]) for i, j in ends]
        if area < 0:  # drawn from the wrong side: Fuáil shows every piece from its right side
            vertices[:, 0] = (low[0] + high[0]) / mm - vertices[:, 0]
        corners[name] = [(vertices[i] * mm - low, vertices[j] * mm - low) for i, j in ends]

    seams, darts = [], 0
    for stitch in spec["pattern"]["stitches"]:
        (p, e), (q, f) = ((s["panel"], s["edge"]) for s in stitch[:2])
        a, b = corners[p][e], corners[q][f]
        if p == q and any(np.allclose(s, t) for s in a for t in b):
            darts += 1
            continue
        # Panels hang apart from each other, so the ends that go together are told by which way
        # the two edges run in the room. Edges nearly at right angles there do not say, nor do level
        # edges of a front and a back: cloth that goes on round the side turns about on the way.
        along_a, along_b = (t - s for s, t in (placed[p][e], placed[q][f]))
        cosine = along_a @ along_b / np.linalg.norm(along_a) / np.linalg.norm(along_b)
        if cosine < 0:
            b = b[::-1]
        same_side = faces[p] @ faces[q] > 0
        steep = min(abs(e3[1]) / np.linalg.norm(e3) for e3 in (along_a, along_b)) > 0.5
        clear = abs(cosine) > 0.5 and (same_side or steep)
        seams.append({"a": p.replace("_", " "), "b": q.replace("_", " "),
                      "a_from": a[0].round(6).tolist(), "a_to": a[1].round(6).tolist(),
                      "b_from": b[0].round(6).tolist(), "b_to": b[1].round(6).tolist(),
                      "clear": bool(clear)})
    out = {"source": "GarmentCode (github.com/maria-korosteleva/GarmentCode), "
                     f"{path.name}; MIT, see LICENSE",
           "synthetic": False, "pieces": pieces, "darts": darts, "seams": seams}
    target = path.with_name(path.name.replace("_specification.json", ".expect.json"))
    target.write_text(json.dumps(out, indent=1) + "\n", encoding="utf-8", newline="\n")
    print(target.name, len(pieces), "pieces,", darts, "darts,", len(seams), "seams,",
          sum(s["clear"] for s in seams), "with clear ends")


if __name__ == "__main__":
    for file in sorted(CORPUS.glob("*_specification.json")):
        measure(file)
