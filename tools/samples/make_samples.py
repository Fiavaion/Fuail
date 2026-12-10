"""Write the sample projects (FR-APP-06) as plain project.json files (docs/formats/project.md).

Development-time only. The samples are drafted here for this project and released CC0: a basic
T-shirt and a circle skirt, sized to the built-in body and arranged round it (ADR 0005).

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


def placement(piece_, position, rotation, wrap=None):
    p = {"piece": piece_["id"], "position_mm": lifted(position),
         "rotation_deg": [num(c) for c in rotation]}
    if wrap is not None:
        p["wrap_radius_mm"] = num(wrap)
    return p


def project(pieces, seams, fabrics, assignments, placements, tacks=()):
    return {"schema": 4, "units": "mm", "pieces": pieces, "backgrounds": [], "seams": seams,
            "fabrics": fabrics, "assignments": assignments, "pins": [], "tacks": list(tacks),
            "elastics": [],
            "scene": {"placements": placements,
                      "body": {"source": "default", "parameters": {}, "pose": "a"},
                      "simulation": {"quality": "normal", "solver": "auto", "overrides": {}},
                      "frozen": []}}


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


def tee_bodice(ids, name, neck_depth):
    t = TEE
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


def tee_sleeve(ids, name):
    """A drop-shoulder sleeve with a nearly flat cap: it has to be wide enough to start round the
    built-in body's A-pose arm, so each half of the cap is about 5 mm longer than the armhole it
    is sewn into and is eased in (FR-SEW-03)."""
    t = TEE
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
    for sleeve, side in ((left, 1.0), (right, -1.0)):
        d = normalise((side * ARM_DIR[0], ARM_DIR[1], ARM_DIR[2]))
        up = normalise(cross(cross(d, (0.0, 1.0, 0.0)), d))  # the arm's top, square to it
        if up[1] < 0.0:
            up = tuple(-c for c in up)
        y_axis = tuple(-c for c in d)  # the sleeve's length runs up the arm
        x_axis = cross(y_axis, up)
        # The point of the arm's axis level with the cap's underarm corners.
        a = ARM_POINT if side > 0 else (-ARM_POINT[0], ARM_POINT[1], ARM_POINT[2])
        s = p["sleeve_drop"]
        under = tuple(a[i] + s * d[i] for i in range(3))
        k = t["sleeve_length"] - 0.5 * (y0 + y1)  # the underarm line in the sleeve's own frame
        pos = tuple(under[i] + k * d[i] + radius * up[i] for i in range(3))
        out.append(placement(sleeve, pos, euler_xyz(x_axis, y_axis, up), radius))
    return out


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
    return project(pieces, seams, [satin], {p["id"]: satin["id"] for p in pieces}, placements,
                   tacks)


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
    "drop": 380.0,             # the waist to the hem, straight down
    "depth_ratio": 0.5,        # each fold's depth, as a share of the face's width at that height
    "layer_gap": 1.5,          # between stacked layers at the start
    "lap": 5.0,                # the back layer runs this far past the outer fold before the face
    # The pressed folds' rest angle, degrees (180 lies flat). Contact holds the layers flat on
    # each other; the rest angle only presses them together. Nearer 180 the hinge angle, which the
    # solver reads in (-180, 180], flips past 180 when contact presses a fold flat, and the folds
    # never settle (at 150 and 170 the fastest point still moved at 280 to 520 mm/s after 10 s).
    "fold_angle": 120.0,
    "fold_strength": 2.0,
}
# How far out from its waist side each side of the hem lies, by the direction the side faces
# (degrees from +X towards +Z, as WAIST), mm: enough to clear the hips, seat and thighs of the
# built-in body down to the hem, measured from its rest-pose mesh, with about 7 mm to spare inside
# the innermost layer.
FLARE = [(0, 95), (30, 75), (60, 40), (90, 35), (120, 40), (150, 75), (180, 95), (210, 110),
         (240, 110), (270, 105), (300, 110), (330, 110), (360, 95)]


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
        mid = math.degrees(math.atan2(0.5 * (a[2] + b[2]) - pl["centre_z"], 0.5 * (a[0] + b[0])))
        sides.append({"a": a, "t": t, "out": out, "width": length,
                      "flare": interpolate(FLARE, mid)})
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
    for name, make in (("t_shirt", t_shirt), ("circle_skirt", circle_skirt),
                       ("pleated_skirt", pleated_skirt)):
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
