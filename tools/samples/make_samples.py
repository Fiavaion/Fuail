"""Write the sample projects (FR-APP-06) as plain project.json files (docs/formats/project.md).

Development-time only. The samples are drafted here for this project and released CC0: a basic
T-shirt, a circle skirt, a shirt with a collar and cuffs and a lined jacket, sized to the built-in
body and arranged round it (ADR 0005).

    python -I tools/samples/make_samples.py            # rewrite fuail-app/samples/*/project.json
    python -I tools/samples/make_samples.py --fuail <dir>   # also write <dir>/<sample>.fuail

Each project carries copies of its fabrics (FR-FAB-02), read from the presets in
fuail-core/fabrics/, so rerun this after a preset changes, then regenerate the goldens
(tests/golden/garments/README.md). Identifiers are derived from names, so the output is the same on
every run, and it is written in the form the app saves (sorted keys, two-space indent).
"""

import argparse
import hashlib
import json
import math
import uuid
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SAMPLES = REPO_ROOT / "fuail-app" / "samples"
FABRICS = REPO_ROOT / "fuail-core" / "fabrics"
SEAM_ALLOWANCE_MM = 10.0


class Ids:
    """Version 4 UUIDs derived from a sample name and a label, so every run writes the same ids."""

    def __init__(self, sample):
        self.sample = sample

    def __call__(self, label):
        raw = bytearray(hashlib.sha256(f"fuail-sample/{self.sample}/{label}".encode()).digest()[:16])
        raw[6] = (raw[6] & 0x0F) | 0x40
        raw[8] = (raw[8] & 0x3F) | 0x80
        return str(uuid.UUID(bytes=bytes(raw)))


def num(x):
    return float(round(x, 4)) + 0.0  # never -0.0


def point(p):
    return [num(p[0]), num(p[1])]


def line(ids, label, p):
    return {"id": ids(label), "p": point(p), "segment": "line", "seam_allowance": SEAM_ALLOWANCE_MM}


def cubic(ids, label, p, h1, h2):
    return {"id": ids(label), "p": point(p), "segment": "cubic", "h1": point(h1), "h2": point(h2),
            "seam_allowance": SEAM_ALLOWANCE_MM}


def piece(ids, name, outline, grain=((0.0, 50.0), (0.0, 150.0))):
    return {"id": ids(name), "name": name, "quantity": 1, "outline": outline, "holes": [],
            "internals": [], "points": [], "notches": [], "darts": [],
            "grainline": {"start": point(grain[0]), "end": point(grain[1])}}


def run(piece_, first, last, reversed_=False):
    """A run over the outline edges starting at node `first` up to and including edge `last`."""
    return {"piece": piece_["id"], "from": {"edge": piece_["outline"][first]["id"], "fraction": 0.0},
            "to": {"edge": piece_["outline"][last]["id"], "fraction": 1.0}, "reversed": reversed_}


def seam(ids, label, a, b):
    return {"id": ids(label), "a": a, "b": b, "welded": True}


def fabric(ids, preset):
    data = json.loads((FABRICS / f"{preset}.fufab").read_text(encoding="utf-8"))
    del data["schema"]
    data["id"] = ids(f"fabric/{preset}")
    return data


# The measurements below are in the built-in body's old frame (origin at the hips, Spike C).
# Schema 4 stands the body on the floor (ADR 0006): every body-frame y rises by this much, mm
# (schema3_body_floor_mm in project_json.hpp).
FLOOR_MM = 818.36


def lifted(p):
    return [num(p[0]), num(p[1] + FLOOR_MM), num(p[2])]


def placement(piece_, position, rotation, wrap=None, layer=None, bend=None):
    """bend: (height, radius), the height in the piece's own frame (above its outline's centre)."""
    p = {"piece": piece_["id"], "position_mm": lifted(position),
         "rotation_deg": [num(c) for c in rotation]}
    if wrap is not None:
        p["wrap_radius_mm"] = num(wrap)
    if layer is not None:
        p["layer"] = layer
    if bend is not None:
        p["bend"] = {"height_mm": num(bend[0]), "radius_mm": num(bend[1])}
    return p


def project(pieces, seams, fabrics, assignments, placements, tacks=()):
    return {"schema": 5, "units": "mm", "pieces": pieces, "backgrounds": [], "seams": seams,
            "fabrics": fabrics, "assignments": assignments, "pins": [], "tacks": list(tacks),
            "elastics": [], "maps": [], "interfacing": [], "prints": [],
            "scene": {"placements": placements,
                      "body": {"source": "default", "parameters": {}, "pose": "a"},
                      "simulation": {"quality": "normal", "solver": "auto", "overrides": {}},
                      "frozen": []}}


def lay_out(pieces, tacks=()):
    """Moves the pieces, each drawn about its own centre line, side by side for the pattern window:
    in rows, top down, in the order given. Tacks move with their piece."""
    width, gap = 1300.0, 60.0  # of a row; between outlines, room for two seam allowances
    x = y = depth = 0.0
    for piece_ in pieces:
        (x0, y0), (x1, y1) = outline_bounds(piece_)
        nodes = piece_["outline"] + [n for path in piece_["internals"] for n in path["nodes"]]
        if x > 0.0 and x + x1 - x0 > width:
            x, y, depth = 0.0, y - depth - gap, 0.0
        move = (x - x0, y - y1)
        points = [(n, k) for n in nodes for k in ("p", "h1", "h2") if k in n]
        points += [(piece_["grainline"], k) for k in ("start", "end")]
        points += [(end, "point_mm") for t in tacks for end in (t["a"], t["b"])
                   if end.get("piece") == piece_["id"]]
        for holder, key in points:
            holder[key] = point((holder[key][0] + move[0], holder[key][1] + move[1]))
        x += x1 - x0 + gap
        depth = max(depth, y1 - y0)


def bezier(p0, h1, h2, p1, t):
    s = 1.0 - t
    return tuple(s**3 * p0[i] + 3 * s * s * t * h1[i] + 3 * s * t * t * h2[i] + t**3 * p1[i]
                 for i in range(2))


# --- T-shirt -------------------------------------------------------------------------------------
# Front and back (each a whole piece, drawn as seen from outside, hem along y = 0) and two sleeves,
# sewn at the shoulders, the sides, the sleeve caps and the sleeve underarms. Sized to the built-in
# body (bust about 890 mm, hips about 1000 mm): 1000 mm round the chest, 1080 mm round the hem.
TEE = {
    "half_chest": 250.0,      # a quarter of the garment's chest, at the underarm
    "half_hem": 270.0,
    "length": 650.0,          # hem to the neck point
    "armhole_depth": 200.0,   # shoulder point down to the underarm
    "shoulder_half": 210.0,   # centre to the shoulder point
    "shoulder_drop": 45.0,
    "neck_half": 95.0,
    "front_neck_depth": 90.0,
    "back_neck_depth": 25.0,
    "sleeve_length": 120.0,   # underarm to hem
    "sleeve_half": 215.0,     # half the sleeve's width at the underarm
    "sleeve_hem_half": 200.0,
    "cap_height": 1.0,        # the sleeve cap's rise above the underarm line
}


def tee_bodice(ids, name, neck_depth, t=TEE):
    H, W, L = t["half_chest"], t["half_hem"], t["length"]
    S, N = t["shoulder_half"], t["neck_half"]
    ys = L - t["shoulder_drop"]          # shoulder point height
    yu = ys - t["armhole_depth"]         # underarm height
    k = 4.0 * neck_depth / 3.0           # one cubic from neck point to neck point, depth neck_depth
    arm_r = ((H - 0.55 * (H - S), yu), (S, yu + 0.45 * t["armhole_depth"]))
    arm_l = ((-S, yu + 0.45 * t["armhole_depth"]), (-H + 0.55 * (H - S), yu))
    outline = [
        line(ids, f"{name}/hem_left", (-W, 0.0)),
        line(ids, f"{name}/hem_right", (W, 0.0)),
        cubic(ids, f"{name}/underarm_right", (H, yu), *arm_r),
        line(ids, f"{name}/shoulder_right", (S, ys)),
        cubic(ids, f"{name}/neck_right", (N, L), (N, L - k), (-N, L - k)),
        line(ids, f"{name}/neck_left", (-N, L)),
        cubic(ids, f"{name}/shoulder_left", (-S, ys), *arm_l),
        line(ids, f"{name}/underarm_left", (-H, yu)),
    ]
    return piece(ids, name, outline)


def tee_sleeve(ids, name, t=TEE):
    """A drop-shoulder sleeve with a nearly flat cap: it has to be wide enough to start round the
    built-in body's A-pose arm, so each half of the cap is about 5 mm longer than the armhole it
    is sewn into and is eased in (FR-SEW-03)."""
    B, Hs, Ls, h = t["sleeve_half"], t["sleeve_hem_half"], t["sleeve_length"], t["cap_height"]
    r = ((0.75 * B, Ls + 0.30 * h), (0.45 * B, Ls + h))
    l = ((-0.45 * B, Ls + h), (-0.75 * B, Ls + 0.30 * h))
    outline = [
        line(ids, f"{name}/hem_left", (-Hs, 0.0)),
        line(ids, f"{name}/hem_right", (Hs, 0.0)),
        cubic(ids, f"{name}/underarm_right", (B, Ls), *r),
        cubic(ids, f"{name}/cap_top", (0.0, Ls + h), *l),
        line(ids, f"{name}/underarm_left", (-B, Ls)),
    ]
    return piece(ids, name, outline)


def t_shirt():
    ids = Ids("t-shirt")
    front = tee_bodice(ids, "Front", TEE["front_neck_depth"])
    back = tee_bodice(ids, "Back", TEE["back_neck_depth"])
    left = tee_sleeve(ids, "Left sleeve")
    right = tee_sleeve(ids, "Right sleeve")
    # Outline nodes: bodice 0 hem left, 1 hem right, 2 underarm right, 3 shoulder right,
    # 4 neck right, 5 neck left, 6 shoulder left, 7 underarm left; sleeve 0 hem left, 1 hem right,
    # 2 underarm right, 3 cap top, 4 underarm left. Seen from outside, the front's +x is the body's
    # left and the back's +x its right. Every seam sews side b backwards (both outlines run
    # anticlockwise seen from outside, so they meet running opposite ways).
    seams = [
        seam(ids, "shoulder_left", [run(front, 3, 3)], [run(back, 5, 5, True)]),
        seam(ids, "shoulder_right", [run(back, 3, 3)], [run(front, 5, 5, True)]),
        seam(ids, "side_left", [run(front, 1, 1)], [run(back, 7, 7, True)]),
        seam(ids, "side_right", [run(back, 1, 1)], [run(front, 7, 7, True)]),
        # The cap's x < 0 half meets the front of the left arm and the back of the right one.
        seam(ids, "cap_left", [run(front, 2, 2), run(back, 6, 6)], [run(left, 2, 3, True)]),
        seam(ids, "cap_right", [run(back, 2, 2), run(front, 6, 6)], [run(right, 2, 3, True)]),
        seam(ids, "underarm_left", [run(left, 1, 1)], [run(left, 4, 4, True)]),
        seam(ids, "underarm_right", [run(right, 1, 1)], [run(right, 4, 4, True)]),
    ]
    jersey = fabric(ids, "cotton_jersey")
    pieces = [front, back, left, right]
    placements = tee_placements(front, back, left, right)
    lay_out(pieces)
    return project(pieces, seams, [jersey], {p["id"]: jersey["id"] for p in pieces}, placements)


# Placement round the built-in body (its frame: +Y up, +Z its front, +X its left, origin at the
# hips; measured from its rest-pose mesh): its shoulders are at about y = 700 mm, its armpits at
# about 560 mm, and its arms hang in an A pose, the left upper arm along ARM_DIR through ARM_POINT.
TEE_PLACE = {
    "hem_y": 150.0,          # the hem's height: the shoulder seams start above the shoulders
    "axis_z": 20.0,          # the front and back are wrapped round one vertical axis
    "wrap": 200.0,
    "sleeve_drop": -60.0,     # how far down the arm, from the armhole, each sleeve starts
}
ARM_POINT = (340.0, 474.0, 32.0)
ARM_DIR = (0.701, -0.69, 0.178)


def normalise(v):
    n = math.sqrt(sum(c * c for c in v))
    return tuple(c / n for c in v)


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def euler_xyz(x_axis, y_axis, z_axis):
    """Degrees (a, b, c) with Rz(c) Ry(b) Rx(a) taking the local axes onto these world axes."""
    m = [[x_axis[r], y_axis[r], z_axis[r]] for r in range(3)]
    b = math.asin(max(-1.0, min(1.0, -m[2][0])))
    if abs(m[2][0]) > 1.0 - 1e-9:  # b = +-90 degrees: only a - c or a + c is fixed; take a = 0
        a, c = 0.0, math.atan2(-m[0][1], m[1][1])
    else:
        a, c = math.atan2(m[2][1], m[2][2]), math.atan2(m[1][0], m[0][0])
    return tuple(math.degrees(t) for t in (a, b, c))


def outline_bounds(piece_):
    """The bounding box of the outline's curves (not their handles), as place_point uses."""
    pts = []
    nodes = piece_["outline"]
    for i, n in enumerate(nodes):
        nxt = nodes[(i + 1) % len(nodes)]["p"]
        if n["segment"] == "line":
            pts += [n["p"], nxt]
        else:
            pts += [bezier(n["p"], n["h1"], n["h2"], nxt, k / 200) for k in range(201)]
    xs, ys = [p[0] for p in pts], [p[1] for p in pts]
    return (min(xs), min(ys)), (max(xs), max(ys))


def tee_placements(front, back, left, right):
    t, p = TEE, TEE_PLACE
    y = p["hem_y"] + 0.5 * t["length"]
    out = [placement(front, (0.0, y, p["axis_z"] + p["wrap"]), (0.0, 0.0, 0.0), p["wrap"]),
           placement(back, (0.0, y, p["axis_z"] - p["wrap"]), (0.0, 180.0, 0.0), p["wrap"])]
    # Each sleeve is rolled into a tube round its upper arm: its length along the arm, the middle
    # of its cap on top, its underarm seam underneath.
    (_, y0), (_, y1) = outline_bounds(left)
    radius = 2.0 * t["sleeve_half"] / (2.0 * math.pi)
    k = t["sleeve_length"] - 0.5 * (y0 + y1)  # the underarm line in the sleeve's own frame
    for sleeve, side in ((left, 1.0), (right, -1.0)):
        out.append(arm_tube(sleeve, side, p["sleeve_drop"], k, radius))
    return out


def arm_tube(piece_, side, s, k, radius, layer=None):
    """Rolls a piece into a tube of this radius round the left (side 1) or right (side -1) upper
    arm: its y running up the arm, its middle on top. The point of its own y axis k above its
    centre lies on the arm's axis s down the arm from ARM_POINT."""
    d = normalise((side * ARM_DIR[0], ARM_DIR[1], ARM_DIR[2]))
    up = normalise(cross(cross(d, (0.0, 1.0, 0.0)), d))  # the arm's top, square to it
    if up[1] < 0.0:
        up = tuple(-c for c in up)
    y_axis = tuple(-c for c in d)  # the length runs up the arm
    x_axis = cross(y_axis, up)
    a = ARM_POINT if side > 0 else (-ARM_POINT[0], ARM_POINT[1], ARM_POINT[2])
    under = tuple(a[i] + s * d[i] for i in range(3))
    pos = tuple(under[i] + k * d[i] + radius * up[i] for i in range(3))
    return placement(piece_, pos, euler_xyz(x_axis, y_axis, up), radius, layer)


# --- Circle skirt --------------------------------------------------------------------------------
# Four quarter circles (gores: left, front, right and back, the grain down the middle of each),
# sewn edge to edge into a full circle with a waist opening. Each starts sloping down and out from
# the waist like part of a cone, a little way out from it, and the seams close as it falls; 16
# tacks hold the waist edge to the body's waist (FR-SEW-09). The format has no waistband or
# elastic yet, and a round waist sized to this body's waist, which is wider than it is deep, could
# not start whole round it without passing through it. A flat start would have to buckle into
# folds with nothing to start them.
SKIRT = {
    "waist_y": 340.0,        # the body's waist, where it is narrowest: about 790 mm round
    "centre_z": 49.0,        # the waist's centre, front to back
    "waist_radius": 134.0,   # an 842 mm waist edge, eased onto the 819 mm round the tacks
    "length": 400.0,
    "tilt": 40.0,            # degrees below the horizontal each gore starts at
    "gap": 80.0,             # each gore starts this far out from the waist's centre
    "tack_offset": 5.0,      # the waist is held this far outside the skin
}
# The body's waist outline at waist_y, about (0, centre_z): (angle from +X towards +Z, degrees;
# distance from the centre, mm), from the rest-pose mesh's cross-section.
WAIST = [(0, 145.7), (10, 144.3), (20, 140.9), (30, 135.5), (40, 125.3), (50, 114.7), (60, 106.8),
         (70, 100.7), (80, 95.3), (90, 93.7), (100, 95.3), (110, 100.7), (120, 106.8),
         (130, 114.7), (140, 125.3), (150, 135.5), (160, 140.9), (170, 144.3), (180, 145.7),
         (190, 145.0), (200, 137.0), (210, 132.4), (220, 120.0), (230, 114.7), (240, 106.3),
         (250, 102.1), (260, 95.1), (270, 91.6), (280, 95.1), (290, 102.1), (300, 106.3),
         (310, 114.7), (320, 120.0), (330, 132.4), (340, 137.0), (350, 145.0), (360, 145.7)]


def quarter_annulus(ids, name, r, big):
    """A quarter of an annulus about the origin, from 45 to 135 degrees, anticlockwise: edge 0 the
    radial edge at 45 degrees, outward; 1 the hem; 2 the radial edge at 135 degrees, inward; 3 the
    waist."""
    c = math.sqrt(0.5)

    def arc(radius, a, b):  # one cubic from angle a to b, degrees
        k = 4.0 / 3.0 * math.tan(math.radians(b - a) / 4.0)
        ta, tb = math.radians(a), math.radians(b)
        p0 = (radius * math.cos(ta), radius * math.sin(ta))
        p1 = (radius * math.cos(tb), radius * math.sin(tb))
        h1 = (p0[0] - k * radius * math.sin(ta), p0[1] + k * radius * math.cos(ta))
        h2 = (p1[0] + k * radius * math.sin(tb), p1[1] - k * radius * math.cos(tb))
        return p0, h1, h2

    outline = [
        line(ids, f"{name}/waist_45", (r * c, r * c)),
        cubic(ids, f"{name}/hem_45", *arc(big, 45.0, 135.0)),
        line(ids, f"{name}/hem_135", (-big * c, big * c)),
        cubic(ids, f"{name}/waist_135", *arc(r, 135.0, 45.0)),
    ]
    return piece(ids, name, outline, grain=((0.0, r + 20.0), (0.0, r + 120.0)))


def waist_outline():
    """The body's waist outline pushed out by the tack offset, as points a degree apart, mm."""
    out = []
    for k in range(361):
        for (a0, d0), (a1, d1) in zip(WAIST, WAIST[1:]):
            if a0 <= k <= a1:
                d = d0 + (d1 - d0) * (k - a0) / (a1 - a0) + SKIRT["tack_offset"]
                t = math.radians(k)
                out.append((d * math.cos(t), SKIRT["centre_z"] + d * math.sin(t)))
                break
    return out


def waist_point(fraction):
    """The point this fraction of the way round the offset waist outline from +X towards +Z, mm:
    tacks spaced evenly round the skirt's waist edge hold it evenly round the body's."""
    pts = waist_outline()
    lengths = [math.dist(p, q) for p, q in zip(pts, pts[1:])]
    goal = fraction * sum(lengths)
    for (p, q), length in zip(zip(pts, pts[1:]), lengths):
        if goal <= length:
            x, z = (p[i] + (q[i] - p[i]) * goal / length for i in range(2))
            return (x, SKIRT["waist_y"], z)
        goal -= length
    return (pts[-1][0], SKIRT["waist_y"], pts[-1][1])


def circle_skirt():
    ids = Ids("circle-skirt")
    sk = SKIRT
    r, big = sk["waist_radius"], sk["waist_radius"] + sk["length"]
    tilt = math.radians(sk["tilt"])
    # Each gore by the direction its middle points, degrees from +X (the body's left) towards +Z.
    gores = [(quarter_annulus(ids, name, r, big), phi)
             for name, phi in (("Left", 0.0), ("Front", 90.0), ("Right", 180.0), ("Back", 270.0))]
    placements, tacks = [], []
    for piece_, phi in gores:
        f = math.radians(phi)
        # The local axes in the world: y (pattern +y, the gore's middle) out and down, x along the
        # waist, z (the right side) up and out. A pattern angle theta points to the world angle
        # phi + 90 - theta.
        y_axis = (math.cos(f) * math.cos(tilt), -math.sin(tilt), math.sin(f) * math.cos(tilt))
        x_axis = (-math.sin(f), 0.0, math.cos(f))
        z_axis = cross(x_axis, y_axis)
        (_, y0), (_, y1) = outline_bounds(piece_)
        centre = (sk["gap"] * math.cos(f), sk["waist_y"], sk["centre_z"] + sk["gap"] * math.sin(f))
        position = tuple(centre[i] + 0.5 * (y0 + y1) * y_axis[i] for i in range(3))
        placements.append(placement(piece_, position, euler_xyz(x_axis, y_axis, z_axis)))
        # 4 tacks along the waist edge, at an eighth of the way into each quarter of its cubic,
        # so 16 round the waist, 22.5 degrees apart.
        n, nxt = piece_["outline"][3], piece_["outline"][0]
        for j in range(4):
            q = bezier(n["p"], n["h1"], n["h2"], nxt["p"], (j + 0.5) / 4.0)
            world_angle = (phi + 90.0 - math.degrees(math.atan2(q[1], q[0]))) % 360.0
            tacks.append({"id": ids(f"tack/{piece_['name']}/{j}"),
                          "a": {"piece": piece_["id"], "point_mm": point(q)},
                          "b": {"body_mm": lifted(waist_point(world_angle / 360.0))}})
    # Each gore's 45-degree edge lies at phi + 45, where the next gore round has its 135-degree
    # edge; sewn the other way round.
    seams = []
    for k, (piece_, phi) in enumerate(gores):
        other = gores[(k + 1) % 4][0]
        seams.append(seam(ids, f"{piece_['name']}/{other['name']}", [run(piece_, 0, 0)],
                          [run(other, 2, 2, True)]))
    satin = fabric(ids, "satin")
    pieces = [g[0] for g in gores]
    lay_out(pieces, tacks)
    return project(pieces, seams, [satin], {p["id"]: satin["id"] for p in pieces}, placements,
                   tacks)


# --- Shared by the shirt and the jacket ----------------------------------------------------------
def cubic_length(p0, h1, h2, p1):
    pts = [bezier(p0, h1, h2, p1, k / 400) for k in range(401)]
    return sum(math.dist(a, b) for a, b in zip(pts, pts[1:]))


def armhole_length(t):
    """The length of the bodice armhole tee_bodice draws for these measurements, mm."""
    H, S = t["half_chest"], t["shoulder_half"]
    yu = t["length"] - t["shoulder_drop"] - t["armhole_depth"]
    return cubic_length((H, yu), (H - 0.55 * (H - S), yu), (S, yu + 0.45 * t["armhole_depth"]),
                        (S, yu + t["armhole_depth"]))


def cap_width(armhole):
    """The sleeve half width whose flat cap (tee_sleeve, cap height 1 mm) is 5 mm longer than the
    armhole, so it eases in as the T-shirt's does."""
    B = armhole + 5.0
    for _ in range(4):
        cap = cubic_length((B, 0.0), (0.75 * B, 0.3), (0.45 * B, 1.0), (0.0, 1.0))
        B += armhole + 5.0 - cap
    return B


def edge_index(piece_, ids, label):
    """The outline index of the node with this label."""
    wanted = ids(f"{piece_['name']}/{label}")
    return next(i for i, n in enumerate(piece_["outline"]) if n["id"] == wanted)


def part_run(piece_, ids, label, reversed_=False, start=0.0, end=1.0):
    """A run over the one outline edge starting at the node with this label, from fraction start
    to fraction end."""
    edge = piece_["outline"][edge_index(piece_, ids, label)]["id"]
    return {"piece": piece_["id"], "from": {"edge": edge, "fraction": start},
            "to": {"edge": edge, "fraction": end}, "reversed": reversed_}


def swapped(label):
    return label.replace("_right", "_LEFT").replace("_left", "_right").replace("_LEFT", "_left")


def mirrored(ids, name, nodes):
    """The mirror image in x of an outline given as (label, p, h1, h2) nodes (h1 None for a line
    to the next node), still anticlockwise: node 0 stays first and the rest run backwards, each
    segment with its handles swapped. Each node keeps its label with left and right swapped."""
    k = len(nodes)
    out = []
    for j in range(k):
        label, p, _, _ = nodes[-j % k]
        label = swapped(label)
        _, _, h1, h2 = nodes[(k - j - 1) % k]  # the segment now leaving this node, reversed
        m = (-p[0], p[1])
        if h1 is None:
            out.append(line(ids, f"{name}/{label}", m))
        else:
            out.append(cubic(ids, f"{name}/{label}", m, (-h2[0], h2[1]), (-h1[0], h1[1])))
    return out


def drawn(ids, name, nodes):
    return [line(ids, f"{name}/{label}", p) if h1 is None
            else cubic(ids, f"{name}/{label}", p, h1, h2) for label, p, h1, h2 in nodes]


# Tubes (sleeves and cuffs) start rolled a little wider than closed, so the two edges their seam
# joins start a few millimetres apart rather than on top of each other.
TUBE_EASE = 1.04


def front_placement(piece_, axis_z, radius, y, layer):
    """A front piece (or one half of a front) wrapped round a vertical cylinder about (0, axis_z)
    where it would lie as part of a whole front centred on +Z: its centre turned round the axis by
    its own centre's arc length."""
    (x0, _), (x1, _) = outline_bounds(piece_)
    theta = 0.5 * (x0 + x1) / radius
    position = (radius * math.sin(theta), y, axis_z + radius * math.cos(theta))
    return placement(piece_, position, (0.0, math.degrees(theta), 0.0), radius, layer)


def back_placement(piece_, axis_z, radius, y, layer):
    return placement(piece_, (0.0, y, axis_z - radius), (0.0, 180.0, 0.0), radius, layer)


def sleeve_seams(ids, front_left, front_right, back, left, right, prefix=""):
    """The T-shirt's armhole and underarm seams (t_shirt) for a front cut in one or two pieces:
    front_left holds the body's left armhole, front_right the right one. Bodices drawn by
    tee_bodice or front_half."""
    return [
        seam(ids, f"{prefix}cap_left",
             [part_run(front_left, ids, "underarm_right"), part_run(back, ids, "shoulder_left")],
             [run(left, 2, 3, True)]),
        seam(ids, f"{prefix}cap_right",
             [part_run(back, ids, "underarm_right"), part_run(front_right, ids, "shoulder_left")],
             [run(right, 2, 3, True)]),
        seam(ids, f"{prefix}underarm_left", [run(left, 1, 1)], [run(left, 4, 4, True)]),
        seam(ids, f"{prefix}underarm_right", [run(right, 1, 1)], [run(right, 4, 4, True)]),
    ]


def body_seams(ids, front_left, front_right, back, prefix=""):
    """The T-shirt's shoulder and side seams (t_shirt) for a front cut in one or two pieces."""
    return [
        seam(ids, f"{prefix}shoulder_left", [part_run(front_left, ids, "shoulder_right")],
             [part_run(back, ids, "neck_left", True)]),
        seam(ids, f"{prefix}shoulder_right", [part_run(back, ids, "shoulder_right")],
             [part_run(front_right, ids, "neck_left", True)]),
        seam(ids, f"{prefix}side_left", [part_run(front_left, ids, "hem_right")],
             [part_run(back, ids, "underarm_left", True)]),
        seam(ids, f"{prefix}side_right", [part_run(back, ids, "hem_right")],
             [part_run(front_right, ids, "underarm_left", True)]),
    ]


# --- Shirt ---------------------------------------------------------------------------------------
# A short-sleeved shirt in poplin: front (one piece, the button placket marked down the centre),
# back, two sleeves finished with cuffs, and a one-piece shirt collar whose fall turns down over
# its stand along a fold line (FR-SEW-07). The bodice is the T-shirt's block (tee_bodice) with a
# higher, closer neck and a longer body; the sleeves are short because the built-in body's A pose
# bends the elbows about 45 degrees forward, and a straight tube started round the arm cannot
# reach past the elbow without the forearm passing through it. Each cuff is a band sewn into a
# tube and sewn 1:1 to the sleeve's hem. No interfacing yet (M4 painting): the collar droops.
SHIRT = {
    "half_chest": 250.0,
    "half_hem": 260.0,
    "length": 700.0,
    "armhole_depth": 210.0,
    "shoulder_half": 200.0,
    "shoulder_drop": 45.0,
    "neck_half": 75.0,
    "front_neck_depth": 75.0,
    "back_neck_depth": 20.0,
    "sleeve_length": 100.0,   # underarm to hem, without the cuff
    "sleeve_taper": 15.0,     # the sleeve's hem is this much narrower each side than its top
    "cap_height": 1.0,
    "cuff_depth": 35.0,
    "collar_stand": 30.0,     # neck edge to the roll line
    "collar_fall": 50.0,      # roll line to the outer edge
    # How far each collar point reaches past the neck edge's end. A straight band could not turn
    # down without stretching its outer edge round the neck: this flare gives the fall's outer
    # edge about 110 mm more than the roll line.
    "collar_point": 90.0,
    "collar_fold_deg": -160.0,  # the fall turns outwards, towards the collar's right side
    "placket_half": 15.0,
}
SHIRT["sleeve_half"] = cap_width(armhole_length(SHIRT))
SHIRT["sleeve_hem_half"] = SHIRT["sleeve_half"] - SHIRT["sleeve_taper"]
SHIRT_PLACE = {
    "hem_y": 100.0,
    "axis_z": 20.0,
    "wrap": 200.0,
    # 40 mm higher up the arm than the T-shirt's: started lower, each sleeve head has to climb
    # over the curve of the shoulder, and the armhole's pull, a chord through the shoulder, can
    # press it into the body there and hold it (one sleeve stayed 57 mm open).
    "sleeve_drop": -100.0,
    "neck_z": 30.0,          # the centre of the body's neck, front to back
    # The collar starts as an open ring this wide, clear of the head, its open front tipped down as
    # the neckline runs. Level and 130 mm wide it lay so far from the neckline's front that one end
    # whipped round and under before its seam closed, and the seam shut on the end (10 mm open).
    "collar_wrap": 110.0,
    "collar_tilt_deg": -20.0,
    "collar_drop": 20.0,      # its neck edge starts this far below the bodice's neck points
}


def neck_length(t, depth):
    N, L, k = t["neck_half"], t["length"], 4.0 * depth / 3.0
    return cubic_length((N, L), (N, L - k), (-N, L - k), (-N, L))


def placket_arc(t):
    """The length of the front neckline from the centre front out to a placket mark, mm."""
    N, L, k = t["neck_half"], t["length"], 4.0 * t["front_neck_depth"] / 3.0
    pts = [bezier((N, L), (N, L - k), (-N, L - k), (-N, L), 0.5 * j / 2000) for j in range(2001)]
    out = 0.0
    for a, b in zip(reversed(pts), reversed(pts[:-1])):  # from the centre front outwards
        if b[0] > t["placket_half"]:
            return out + math.dist(a, b) * (t["placket_half"] - a[0]) / (b[0] - a[0])
        out += math.dist(a, b)
    raise ValueError("the placket is wider than the neckline")


def shirt_collar(ids, name, t):
    """Edge 0 the neck edge, from the end that sits at the body's left front round the back to the
    right front; 1 and 3 the ends, slanting out to the points; 2 the outer edge of the fall. The
    roll line is a fold path across it. The neck edge runs from placket mark to placket mark: the
    collar's ends finish at the edges of the button stand, as a shirt collar's do, not both at the
    one centre-front point."""
    c = (0.5 * (neck_length(t, t["front_neck_depth"]) + neck_length(t, t["back_neck_depth"]))
         - placket_arc(t))
    h, stand, reach = t["collar_stand"] + t["collar_fall"], t["collar_stand"], t["collar_point"]
    outline = [
        line(ids, f"{name}/neck", (-c, 0.0)),
        line(ids, f"{name}/end_right", (c, 0.0)),
        line(ids, f"{name}/outer", (c + reach, h)),
        line(ids, f"{name}/end_left", (-c - reach, h)),
    ]
    p = piece(ids, name, outline, grain=((0.0, 10.0), (0.0, h - 10.0)))
    x = c + reach * stand / h  # where the roll line meets the ends
    p["internals"].append({"id": ids(f"{name}/roll"), "kind": "fold", "closed": False,
                           "fold_angle_deg": num(t["collar_fold_deg"]),
                           "nodes": [{"id": ids(f"{name}/roll/0"), "p": point((-x, stand)),
                                      "segment": "line"},
                                     {"id": ids(f"{name}/roll/1"), "p": point((x, stand)),
                                      "segment": "line"}]})
    return p


def band(ids, name, half, depth):
    """A rectangle 2 half wide and depth high, centred on x = 0: edge 0 the bottom, 1 the right
    end, 2 the top, 3 the left end."""
    outline = [
        line(ids, f"{name}/bottom", (-half, 0.0)),
        line(ids, f"{name}/right", (half, 0.0)),
        line(ids, f"{name}/top", (half, depth)),
        line(ids, f"{name}/left", (-half, depth)),
    ]
    return piece(ids, name, outline, grain=((0.0, 0.25 * depth), (0.0, 0.75 * depth)))


def placket_marks(ids, piece_, t):
    """The placket's two edges, marked down the centre front from the hem to just below the
    neck."""
    top = t["length"] - t["front_neck_depth"] - 10.0
    for side, x in (("left", t["placket_half"]), ("right", -t["placket_half"])):
        label = f"{piece_['name']}/placket_{side}"
        piece_["internals"].append(
            {"id": ids(label), "kind": "mark", "closed": False,
             "nodes": [{"id": ids(f"{label}/0"), "p": point((x, 0.0)), "segment": "line"},
                       {"id": ids(f"{label}/1"), "p": point((x, top)), "segment": "line"}]})


def shirt():
    ids = Ids("shirt")
    t, p = SHIRT, SHIRT_PLACE
    front = tee_bodice(ids, "Front", t["front_neck_depth"], t)
    placket_marks(ids, front, t)
    back = tee_bodice(ids, "Back", t["back_neck_depth"], t)
    left = tee_sleeve(ids, "Left sleeve", t)
    right = tee_sleeve(ids, "Right sleeve", t)
    cuffs = [band(ids, f"{side} cuff", t["sleeve_hem_half"], t["cuff_depth"])
             for side in ("Left", "Right")]
    collar = shirt_collar(ids, "Collar", t)
    seams = body_seams(ids, front, front, back) + sleeve_seams(ids, front, front, back, left,
                                                               right)
    for sleeve, cuff in zip((left, right), cuffs):
        # The cuff's top edge to the sleeve's hem, both running round the arm the same way once
        # the cuff is sewn backwards; the cuff's ends to each other, as the sleeve's underarm.
        seams.append(seam(ids, f"{cuff['name']}/hem", [run(sleeve, 0, 0)], [run(cuff, 2, 2, True)]))
        seams.append(seam(ids, f"{cuff['name']}/ends", [run(cuff, 1, 1)], [run(cuff, 3, 3, True)]))
    # The collar's neck edge runs from the left front round the back to the right front; the
    # neckline the other way round, so every neckline run is sewn backwards. The front neck edge
    # is sewn on either side of the placket, from each placket mark outwards. Sewn up to the
    # centre front, both collar ends had to reach the one point there, and the first to arrive
    # held the other off it.
    gap = placket_arc(t) / neck_length(t, t["front_neck_depth"])
    seams.append(seam(ids, "collar", [run(collar, 0, 0)],
                      [part_run(front, ids, "neck_right", True, 0.0, 0.5 - gap),
                       part_run(back, ids, "neck_right", True),
                       part_run(front, ids, "neck_right", True, 0.5 + gap, 1.0)]))
    poplin = fabric(ids, "poplin")
    pieces = [front, back, left, right, *cuffs, collar]
    y = p["hem_y"] + 0.5 * t["length"]
    placements = [front_placement(front, p["axis_z"], p["wrap"], y, 0),
                  back_placement(back, p["axis_z"], p["wrap"], y, 0)]
    (_, y0), (_, y1) = outline_bounds(left)
    radius = TUBE_EASE * 2.0 * t["sleeve_half"] / (2.0 * math.pi)
    cuff_radius = TUBE_EASE * 2.0 * t["sleeve_hem_half"] / (2.0 * math.pi)
    for sleeve, cuff, side in ((left, cuffs[0], 1.0), (right, cuffs[1], -1.0)):
        placements.append(arm_tube(sleeve, side, p["sleeve_drop"],
                                   t["sleeve_length"] - 0.5 * (y0 + y1), radius, 0))
        # The cuff's top edge level with the sleeve's hem, round the same axis.
        placements.append(arm_tube(cuff, side, p["sleeve_drop"],
                                   t["sleeve_length"] + 0.5 * t["cuff_depth"], cuff_radius, 0))
    (_, c0), (_, c1) = outline_bounds(collar)
    collar_y = p["hem_y"] + t["length"] - p["collar_drop"] + 0.5 * (c1 - c0)
    placements.append(placement(collar, (0.0, collar_y, p["neck_z"] - p["collar_wrap"]),
                                (p["collar_tilt_deg"], 180.0, 0.0), p["collar_wrap"], 0))
    lay_out(pieces)
    return project(pieces, seams, [poplin], {q["id"]: poplin["id"] for q in pieces}, placements)


# --- Lined jacket --------------------------------------------------------------------------------
# A short, edge-to-edge jacket in wool suiting, worn open over the shirt: left and right fronts
# (their centre-front edges 15 mm short of the centre front), a back and two elbow-length sleeves
# (short for the same reason as the shirt's), on the T-shirt's block. The body is lined: lining
# fronts and back of the same shape, sewn to each other as the shell is, and to the shell round
# the front edges, the neckline and the hem. The lining's seams to the shell are not welded, so it
# turns in at those edges. Along the shoulders and round the armholes, whose edges the shell's own
# seams already use, it is tacked to the shell (FR-SEW-09), as a tailor tacks a lining to the
# shoulder seams and round the armholes of a jacket with unlined sleeves. Left free, those edges
# of the lining rolled round the shell's while the seams were open, and were caught outside it
# when they closed. The shell is layer 2 and the lining layer 1
# (FR-SEW-10), so the jacket goes over the shirt (layer 0). The lining is cut from the viscose
# lining preset (FR-FAB-03).
JACKET = {
    "half_chest": 275.0,
    "half_hem": 285.0,
    "length": 600.0,
    "armhole_depth": 225.0,
    "shoulder_half": 215.0,
    "shoulder_drop": 45.0,
    "neck_half": 95.0,
    "front_neck_depth": 170.0,  # the fronts' neckline curves down to the front edge
    "back_neck_depth": 25.0,
    "front_gap": 15.0,          # each front edge from the centre front
    "sleeve_length": 170.0,
    "sleeve_taper": 10.0,
    "cap_height": 1.0,
    "tack_spacing": 20.0,       # at most, between the tacks that hold the lining to the shell
}
JACKET["sleeve_half"] = cap_width(armhole_length(JACKET))
JACKET["sleeve_hem_half"] = JACKET["sleeve_half"] - JACKET["sleeve_taper"]
# Placement round the built-in body. Wrapped round one cylinder, as the T-shirt and the shirt
# start, the 1100 mm chest would leave each side seam about 200 mm open and the shoulders 440 mm
# apart. Instead the back and each front are wrapped round vertical axes of their own, so that
# together they follow the body's cross-section: measured from its rest-pose mesh, the torso is
# about 350 mm across at the chest and runs from z = -92 mm (the seat, 200 mm up) to z = 162 mm
# (the bust, 530 mm up). Each front's side edge starts in front of the back's: between the
# underarm and the shoulder the root of the arm fills the body's sides (z = -56 to 91 mm at
# x = 175 to 200 mm, 580 to 660 mm up), and the two armholes start either side of it. Above the
# bust each front bends back over a horizontal axis, and above the shoulder blades the back bends
# forward, so the shoulder seams start about 180 mm apart. The lining starts on the same axes, a
# little inside the shell.
JACKET_PLACE = {
    "hem_y": 150.0,
    "back_z": -150.0,               # the middle of the back
    "back_wrap": 250.0,
    "front_wrap": 175.0,
    "side_gap": 75.0,               # each front's side edge starts this far in front of the back's
    "front_bend": (585.0, 150.0),   # the height of the bend and its radius
    "back_bend": (645.0, 80.0),
    "lining_inset": 5.0,
    "sleeve_drop": -55.0,
}
SHELL_LAYER = 2
LINING_LAYER = 1


def front_half(ids, name, t, mirror):
    """The body's left front, drawn as seen from outside (+x towards the side seam), or with
    `mirror` the right front. Labels as tee_bodice's where the edges match; cf_hem and cf_neck
    are the front edge's ends."""
    H, W, L = t["half_chest"], t["half_hem"], t["length"]
    S, N, g, depth = t["shoulder_half"], t["neck_half"], t["front_gap"], t["front_neck_depth"]
    ys = L - t["shoulder_drop"]
    yu = ys - t["armhole_depth"]
    nodes = [
        ("cf_hem", (g, 0.0), None, None),
        ("hem_right", (W, 0.0), None, None),
        ("underarm_right", (H, yu), (H - 0.55 * (H - S), yu), (S, yu + 0.45 * t["armhole_depth"])),
        ("shoulder_right", (S, ys), None, None),
        ("neck_right", (N, L), (N, L - 0.6 * depth), (g + 0.4 * (N - g), L - depth)),
        ("cf_neck", (g, L - depth), None, None),
    ]
    outline = mirrored(ids, name, nodes) if mirror else drawn(ids, name, nodes)
    x = 0.5 * (g + H) * (-1.0 if mirror else 1.0)
    return piece(ids, name, outline, grain=((x, 50.0), (x, 150.0)))


def jacket_placements(left_front, right_front, back, layer, inset, t=JACKET, p=JACKET_PLACE):
    """The fronts and back of the shell (inset 0) or of the lining (inset inside the shell), each
    wrapped round its own vertical axis (JACKET_PLACE). The back's axis is in front of its middle;
    the left front's is placed so that its front edge lies front_gap from the centre front and its
    side edge, at the underarm, side_gap in front of the back's."""
    y = p["hem_y"] + 0.5 * t["length"]
    H, g, rb, rf = t["half_chest"], t["front_gap"], p["back_wrap"], p["front_wrap"]
    a = H / rb
    side = (rb * math.sin(a), p["back_z"] + rb * (1.0 - math.cos(a)) + p["side_gap"])
    # The front edge: on the line x = g, a chord of the front's arc from the side edge.
    chord = 2.0 * rf * math.sin(0.5 * (H - g) / rf)
    edge = (g, side[1] + math.sqrt(chord * chord - (side[0] - g) ** 2))
    e = ((side[0] - edge[0]) / chord, (side[1] - edge[1]) / chord)
    h = math.sqrt(rf * rf - 0.25 * chord * chord)  # the axis lies behind the chord's middle
    axis = (0.5 * (edge[0] + side[0]) + h * e[1], 0.5 * (edge[1] + side[1]) - h * e[0])
    (x0, _), (x1, _) = outline_bounds(left_front)
    theta = math.atan2(edge[0] - axis[0], edge[1] - axis[1]) + (0.5 * (x0 + x1) - g) / rf

    def around(piece_, centre, radius, angle, bend):
        r = radius - inset
        position = (centre[0] + r * math.sin(angle), y, centre[1] + r * math.cos(angle))
        return placement(piece_, position, (0.0, math.degrees(angle), 0.0), r, layer,
                         (bend[0] - y, bend[1] - inset))

    return [around(left_front, axis, rf, theta, p["front_bend"]),
            around(right_front, (-axis[0], axis[1]), rf, -theta, p["front_bend"]),
            around(back, (0.0, p["back_z"] + rb), rb, math.pi, p["back_bend"])]


def along_edge(piece_, ids, label, spacing):
    """Points evenly along the outline edge that starts at node `label`, at most `spacing` apart
    and half a step from its ends, each 2 mm inside the outline (which runs anticlockwise)."""
    nodes = piece_["outline"]
    i = edge_index(piece_, ids, label)
    a, b = nodes[i], nodes[(i + 1) % len(nodes)]["p"]
    pts = [a["p"], b] if a["segment"] == "line" else [
        bezier(a["p"], a["h1"], a["h2"], b, k / 200) for k in range(201)]
    lengths = [math.dist(p, q) for p, q in zip(pts, pts[1:])]
    total = sum(lengths)
    count = math.ceil(total / spacing)
    out = []
    for j in range(count):
        goal = total * (j + 0.5) / count
        for p, q, length in zip(pts, pts[1:], lengths):
            if goal <= length:
                d = ((q[0] - p[0]) / length, (q[1] - p[1]) / length)
                out.append((p[0] + goal * d[0] - 2.0 * d[1], p[1] + goal * d[1] + 2.0 * d[0]))
                break
            goal -= length
    return out


def lined_jacket():
    ids = Ids("lined-jacket")
    t, p = JACKET, JACKET_PLACE
    left_front = front_half(ids, "Left front", t, False)
    right_front = front_half(ids, "Right front", t, True)
    back = tee_bodice(ids, "Back", t["back_neck_depth"], t)
    left = tee_sleeve(ids, "Left sleeve", t)
    right = tee_sleeve(ids, "Right sleeve", t)
    lining_left = front_half(ids, "Lining left front", t, False)
    lining_right = front_half(ids, "Lining right front", t, True)
    lining_back = tee_bodice(ids, "Lining back", t["back_neck_depth"], t)
    seams = (body_seams(ids, left_front, right_front, back)
             + sleeve_seams(ids, left_front, right_front, back, left, right)
             + body_seams(ids, lining_left, lining_right, lining_back, "lining/"))
    # Lining to shell: the same edges of pieces of the same shape, running the same way. The left
    # front's hem starts at cf_hem and its front edge at cf_neck; the right front's front edge
    # starts at cf_hem and its neckline at cf_neck.
    edges = [(left_front, lining_left,
              ("cf_hem", "cf_neck", "neck_right"), ("shoulder_right", "underarm_right")),
             (right_front, lining_right,
              ("hem_left", "cf_hem", "cf_neck"), ("neck_left", "shoulder_left")),
             (back, lining_back, ("hem_left", "neck_right"),
              ("shoulder_right", "underarm_right", "neck_left", "shoulder_left"))]
    tacks = []
    for shell, lining, labels, tacked in edges:
        for label in tacked:
            for j, p_ in enumerate(along_edge(shell, ids, label, t["tack_spacing"])):
                tacks.append({"id": ids(f"tack/{lining['name']}/{label}/{j}"),
                              "a": {"piece": shell["id"], "point_mm": point(p_)},
                              "b": {"piece": lining["id"], "point_mm": point(p_)}})
        for label in labels:
            seams.append({"id": ids(f"lining/{lining['name']}/{label}"),
                          "a": [part_run(shell, ids, label)], "b": [part_run(lining, ids, label)],
                          "welded": False})
    wool = fabric(ids, "wool_suiting")
    lining_fabric = fabric(ids, "viscose_lining")
    shell_pieces = [left_front, right_front, back, left, right]
    lining_pieces = [lining_left, lining_right, lining_back]
    assignments = {q["id"]: wool["id"] for q in shell_pieces}
    assignments.update({q["id"]: lining_fabric["id"] for q in lining_pieces})
    placements = (jacket_placements(left_front, right_front, back, SHELL_LAYER, 0.0)
                  + jacket_placements(lining_left, lining_right, lining_back, LINING_LAYER,
                                      p["lining_inset"]))
    (_, y0), (_, y1) = outline_bounds(left)
    radius = TUBE_EASE * 2.0 * t["sleeve_half"] / (2.0 * math.pi)
    for sleeve, side in ((left, 1.0), (right, -1.0)):
        placements.append(arm_tube(sleeve, side, p["sleeve_drop"],
                                   t["sleeve_length"] - 0.5 * (y0 + y1), radius, SHELL_LAYER))
    # The fronts side by side as worn, seen from the front: the right one on the left.
    lay_out([right_front, left_front, back, left, right, lining_right, lining_left, lining_back],
            tacks)
    return project(shell_pieces + lining_pieces, seams, [wool, lining_fabric], assignments,
                   placements, tacks)


# --- Knife-pleated skirt -------------------------------------------------------------------------
# 24 knife pleats, all folding the same way round the body (to its right, seen from the front),
# hanging from the waist with a little flare. Laid flat, each pleat is one repeat of the pleated
# band: a face that shows, then the depth that folds under it and the depth that folds back. A
# piece can only start flat (or rolled round a cylinder), so to start with every pleat already
# folded and pressed each layer is a piece of its own: per pleat a face, an under layer and a back
# layer, sewn edge to edge into one closed band by welded seams. The seam between a face and the
# under layer of the next pleat is the pleat's outer fold and the one between that under layer and
# its back layer the inner fold; both carry a fold angle and strength (FR-SEW-06, the pressed
# crease of FR-SEW-07 across a seam). The back layer joins the next face flat. Each layer is on its
# own layer index (FR-SEW-10): faces outermost, so a pleat cannot turn inside out. The top of every
# layer is tacked to the waist line where it starts, as the stitching through a waistband holds a
# pleated skirt (FR-SEW-09).
#
# At the start the faces form a pyramid frustum round the body: their tops a polygon round the
# waist (24 sides, each a pleat's outer fold to the next), their hems the same sides moved out by
# the flare, so every layer is a flat trapezoid. The under and back layers lie inside the face
# they fold under, parallel to it.
PLEAT = {
    "count": 24,
    "waist_y": 340.0,          # the body's waist (as SKIRT)
    "centre_z": 49.0,
    "waist_offset": 10.0,      # the faces' tops lie this far outside the waist outline
    "back_bridge": 30.0,       # and up to this much more at the back, across the small of the back
    "drop": 360.0,             # the waist to the hem, straight down
    "depth_ratio": 0.5,        # each fold's depth, as a share of the face's width at that height
    "layer_gap": 1.5,          # between stacked layers at the start
    "lap": 5.0,                # the back layer runs this far past the outer fold before the face
    # The pressed folds' rest angle, degrees: 180 folds the cloth flat back on itself, as pressing
    # a pleat does, and contact keeps the layers the layer gap apart. (A smaller angle asks every
    # fold to open, and the pleats push out like an accordion.)
    "fold_angle": 180.0,
    "fold_strength": 2.0,
    # How far out from its waist side every side of the hem lies, mm: enough to clear the seat,
    # hips and thighs of the built-in body down to the hem (measured from its rest-pose mesh, with
    # about 7 mm to spare inside the innermost layer). The same for every side: where the waist is
    # nearly straight, as across the front, neighbouring sides are nearly parallel, and different
    # flares would put the hem corner where their hem lines meet far along the side.
    "flare": 100.0,
}


def interpolate(table, angle):
    angle %= 360.0
    for (a0, v0), (a1, v1) in zip(table, table[1:]):
        if a0 <= angle <= a1:
            return v0 + (v1 - v0) * (angle - a0) / (a1 - a0)
    return table[-1][1]


def pleat_waist():
    """The polygon the faces' tops start on: count points evenly round the waist outline pushed
    out by the offset (more at the back), going round with the pleats (from +X towards -Z), mm."""
    pl = PLEAT
    pts = []
    for k in range(361):
        t = math.radians(k)
        d = (interpolate(WAIST, k) + pl["waist_offset"] +
             pl["back_bridge"] * max(0.0, -math.sin(t)) ** 2)
        pts.append((d * math.cos(t), pl["centre_z"] + d * math.sin(t)))
    pts.reverse()  # decreasing angle: the direction the pleats run
    lengths = [math.dist(p, q) for p, q in zip(pts, pts[1:])]
    total = sum(lengths)
    out = []
    for i in range(pl["count"]):
        goal = total * i / pl["count"]
        for (p, q), length in zip(zip(pts, pts[1:]), lengths):
            if goal <= length:
                out.append(tuple(p[j] + (q[j] - p[j]) * goal / length for j in range(2)))
                break
            goal -= length
    return out


def trapezoid(ids, name, top, bottom, height, grain_x):
    """A strip with its hem along y = 0 and its top at y = height: x from bottom[0] to bottom[1]
    along the hem and from top[0] to top[1] along the top, anticlockwise from the hem's left end.
    Edges: 0 hem, 1 right, 2 top, 3 left."""
    outline = [
        line(ids, f"{name}/hem", (bottom[0], 0.0)),
        line(ids, f"{name}/right", (bottom[1], 0.0)),
        line(ids, f"{name}/top", (top[1], height)),
        line(ids, f"{name}/left", (top[0], height)),
    ]
    return piece(ids, name, outline, grain=((grain_x, 0.25 * height), (grain_x, 0.75 * height)))


def pleated_skirt():
    ids = Ids("pleated-skirt")
    pl = PLEAT
    n, rho, gap, lap = pl["count"], pl["depth_ratio"], pl["layer_gap"], pl["lap"]
    top = [(x, pl["waist_y"], z) for x, z in pleat_waist()]
    # Side i runs from top[i] to top[i + 1] along t, its outward normal (t x up) horizontal.
    sides = []
    for i in range(n):
        a, b = top[i], top[(i + 1) % n]
        length = math.dist(a, b)
        t = tuple((b[k] - a[k]) / length for k in range(3))
        out = (-t[2], 0.0, t[0])
        sides.append({"a": a, "t": t, "out": out, "width": length, "flare": pl["flare"]})
    # The hem's corners: where the hem lines of neighbouring sides meet, as the hem's distance
    # along each side's own direction from its top-left corner.
    def hem_corner(i):  # between side i - 1 and side i
        s0, s1 = sides[(i - 1) % n], sides[i]
        # Points p (horizontal) with (p - a) . out = flare on both lines.
        a0 = (s0["a"][0] + s0["flare"] * s0["out"][0], s0["a"][2] + s0["flare"] * s0["out"][2])
        a1 = (s1["a"][0] + s1["flare"] * s1["out"][0], s1["a"][2] + s1["flare"] * s1["out"][2])
        d0, d1 = (s0["t"][0], s0["t"][2]), (s1["t"][0], s1["t"][2])
        det = d0[0] * (-d1[1]) - d0[1] * (-d1[0])
        rx, rz = a1[0] - a0[0], a1[1] - a0[1]
        u = (rx * (-d1[1]) - rz * (-d1[0])) / det
        return (a0[0] + u * d0[0], a0[1] + u * d0[1])

    corners = [hem_corner(i) for i in range(n)]
    for i, s in enumerate(sides):
        def along(p, s=s):
            return (p[0] - s["a"][0]) * s["t"][0] + (p[1] - s["a"][2]) * s["t"][2]
        s["hem"] = (along(corners[i]), along(corners[(i + 1) % n]))
        s["slant"] = math.hypot(pl["drop"], s["flare"])
        # Down the face from its top to its hem, and the face's outer normal.
        s["down"] = tuple((s["flare"] * s["out"][k] - (pl["drop"] if k == 1 else 0.0)) / s["slant"]
                          for k in range(3))
        s["normal"] = tuple((s["flare"] * (1.0 if k == 1 else 0.0) + pl["drop"] * s["out"][k]) /
                            s["slant"] for k in range(3))

    pieces, placements, tacks, layout = [], [], [], [0.0, 0.0]

    def strip(name, i, top_span, hem_span, depth, reverse, layer):
        """A layer lying on side i, `depth` inside its face: from top_span along the top and
        hem_span along the hem (distances along the side from its top-left corner). `reverse`
        draws it with its x running against the side, its right side towards the body."""
        s = sides[i]
        sign = -1.0 if reverse else 1.0
        tx = sorted(sign * u for u in top_span)
        hx = sorted(sign * u for u in hem_span)
        # Placed in the 2D layout: rows of six pleats, each strip beside the last.
        shift = layout[0] - min(tx[0], hx[0])
        p = trapezoid(ids, name, [x + shift for x in tx], [x + shift for x in hx], s["slant"],
                      shift + 0.25 * (tx[0] + tx[1] + hx[0] + hx[1]))
        for node in p["outline"]:
            node["p"][1] = num(node["p"][1] + layout[1])
        p["grainline"]["start"][1] = num(p["grainline"]["start"][1] + layout[1])
        p["grainline"]["end"][1] = num(p["grainline"]["end"][1] + layout[1])
        layout[0] += max(tx[1], hx[1]) - min(tx[0], hx[0]) + 10.0
        (x0, y0), (x1, y1) = outline_bounds(p)

        def world(x, y):  # a point of the strip's pattern, mm
            u = sign * (x - shift)
            h = y - layout[1]
            return tuple(s["a"][k] + u * s["t"][k] + (s["slant"] - h) * s["down"][k] -
                         depth * s["normal"][k] for k in range(3))

        x_axis = tuple(sign * c for c in s["t"])
        y_axis = tuple(-c for c in s["down"])
        placements.append(dict(placement(p, world(0.5 * (x0 + x1), 0.5 * (y0 + y1)),
                                         euler_xyz(x_axis, y_axis, cross(x_axis, y_axis))),
                               layer=layer))
        # The top is held where it starts, 2 mm below the edge: one tack on a narrow strip, two
        # on a wider one.
        top_y = y1 - 2.0
        lo, hi = min(n_["p"][0] for n_ in p["outline"][2:]), max(n_["p"][0] for n_ in p["outline"][2:])
        count = 2 if hi - lo > 30.0 else 1
        for j in range(count):
            x = lo + (hi - lo) * (j + 0.5) / count
            tacks.append({"id": ids(f"tack/{name}/{j}"),
                          "a": {"piece": p["id"], "point_mm": point((x, top_y))},
                          "b": {"body_mm": lifted(world(x, top_y))}})
        pieces.append(p)
        return p

    # Pleat k: its back layer (under side k - 1, from its fold depth past the outer fold by the
    # lap), its face (side k, from the lap to the next outer fold) and the next pleat's under
    # layer (under side k, folded back from that fold). Laid out in that order, the strips are the
    # pleated band unfolded.
    band = []
    for k in range(n):
        prev, s = sides[(k - 1) % n], sides[k]
        if k % 6 == 0 and k > 0:
            layout[0], layout[1] = 0.0, layout[1] - 500.0
        dp_top, dp_hem = rho * prev["width"], rho * (prev["hem"][1] - prev["hem"][0])
        back = strip(f"Pleat {k + 1} back", (k - 1) % n,
                     (prev["width"] - dp_top, prev["width"] + lap),
                     (prev["hem"][1] - dp_hem, prev["hem"][1] + lap), 2.0 * gap, False, 0)
        face = strip(f"Pleat {k + 1} face", k, (lap, s["width"]), (s["hem"][0] + lap, s["hem"][1]),
                     0.0, False, 2)
        ds_top, ds_hem = rho * s["width"], rho * (s["hem"][1] - s["hem"][0])
        under = strip(f"Pleat {(k + 1) % n + 1} under", k, (s["width"] - ds_top, s["width"]),
                      (s["hem"][1] - ds_hem, s["hem"][1]), gap, True, 1)
        band += [back, face, under]
    # Each strip is sewn to the next; the band closes, the last under layer to the first back.
    seams = []
    for j in range(len(band)):
        a, b = band[j], band[(j + 1) % len(band)]
        sm = seam(ids, f"{a['name']}/{b['name']}", [run(a, 1, 1)], [run(b, 3, 3, True)])
        if a["name"].endswith("face"):  # the outer fold, towards the face's wrong side
            sm.update(fold_angle_deg=pl["fold_angle"], fold_strength=pl["fold_strength"])
        elif a["name"].endswith("under"):  # the inner fold, back the other way
            sm.update(fold_angle_deg=-pl["fold_angle"], fold_strength=pl["fold_strength"])
        seams.append(sm)
    wool = fabric(ids, "wool_suiting")
    return project(pieces, seams, [wool], {p["id"]: wool["id"] for p in pieces}, placements, tacks)


def write_container(path, text):
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED) as z:
        info = zipfile.ZipInfo("project.json", date_time=(1980, 1, 1, 0, 0, 0))
        info.compress_type = zipfile.ZIP_DEFLATED
        z.writestr(info, text.encode("utf-8"))


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--fuail", type=Path, help="also write each sample as <dir>/<name>.fuail")
    args = parser.parse_args()
    for name, make in (("t_shirt", t_shirt), ("circle_skirt", circle_skirt), ("shirt", shirt),
                       ("lined_jacket", lined_jacket), ("pleated_skirt", pleated_skirt)):
        text = json.dumps(make(), sort_keys=True, indent=2, ensure_ascii=False) + "\n"
        out = SAMPLES / name / "project.json"
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(text, encoding="utf-8", newline="\n")
        print(f"wrote {out.relative_to(REPO_ROOT).as_posix()}")
        if args.fuail:
            args.fuail.mkdir(parents=True, exist_ok=True)
            write_container(args.fuail / f"{name}.fuail", text)


if __name__ == "__main__":
    main()
