"""Write the fit report's test garments (FR-AI-02, tests/golden/fit/) as project.json files.

Development-time only, authored here and released CC0. A fitted dress for the built-in body, and
the same dress with one thing wrong at a time.

    python -I tools/samples/make_fit_garments.py
"""

import copy
import json
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_samples as ms  # noqa: E402

OUT = ms.REPO_ROOT / "tests" / "golden" / "fit"

# Heights in the body's old frame (make_samples.py), mm, and a quarter of the dress round there.
# The body measures 963 mm at the bust, 787 at the waist, 845 at the high hip and 993 at the hip.
DRESS = {
    "hem": (-50.0, 272.0),
    "hip": (156.0, 268.0),
    "high_hip": (270.0, 254.0),
    "waist": (377.0, 242.0),
    "bust": (529.0, 268.0),
    "underarm": (560.0, 268.0),
}
LEVELS = ("hem", "hip", "high_hip", "waist", "bust", "underarm")
SHOULDER_Y, NECK_Y, SHOULDER_HALF, NECK_HALF = 708.0, 760.0, 185.0, 95.0
FRONT_NECK, BACK_NECK = 90.0, 25.0
DART = 25.0
SLEEVE = {"half": 200.0, "length": 150.0, "bicep_half": 190.0, "hem_half": 185.0}


def panel(ids, name, neck_half, neck_depth, quarters, extra_hem=0.0, longer=0.0, dart=0.0, grain_lean=0.0):
    """Front or back, seen from outside, its nodes labelled right/<level>, shoulder_right,
    neck_right, neck_left, shoulder_left and left/<level>. `longer` lengthens it between the waist
    and the bust; `dart` does too, and takes the same out of the side seams again with a dart
    towards each bust point."""
    up = longer + dart

    def y(level):
        return (quarters[level][0] + (up if level in ("bust", "underarm") else 0.0) -
                (extra_hem if level == "hem" else 0.0))

    under, sy, ny = y("underarm"), SHOULDER_Y + up, NECK_Y + up
    H, S, N = quarters["underarm"][1], SHOULDER_HALF, neck_half
    k = 4.0 * neck_depth / 3.0
    rise = 0.45 * (sy - under)
    side = [(lv, quarters[lv][1], y(lv)) for lv in LEVELS[:-1]]
    if dart > 0.0:
        w, top = quarters["bust"][1], y("bust") - 5.0
        side[4:4] = [("dart_low", w, top - dart), ("dart_apex", w - 130.0, top - 0.5 * dart),
                     ("dart_high", w, top)]
    outline = [ms.line(ids, f"{name}/right/{label}", (x, h)) for label, x, h in side]
    outline += [
        ms.cubic(ids, f"{name}/right/underarm", (H, under), (H - 0.55 * (H - S), under),
                 (S, under + rise)),
        ms.line(ids, f"{name}/shoulder_right", (S, sy)),
        ms.cubic(ids, f"{name}/neck_right", (N, ny), (N, ny - k), (-N, ny - k)),
        ms.line(ids, f"{name}/neck_left", (-N, ny)),
        ms.cubic(ids, f"{name}/shoulder_left", (-S, sy), (-S, under + rise),
                 (-H + 0.55 * (H - S), under)),
        ms.line(ids, f"{name}/left/underarm", (-H, under)),
    ]
    outline += [ms.line(ids, f"{name}/left/{label}", (-x, h)) for label, x, h in reversed(side)]
    p = ms.piece(ids, name, outline, grain=((0.0, 100.0), (100.0 * grain_lean, 200.0)))
    if dart > 0.0:
        for hand, first, last in (("right", "low", "high"), ("left", "high", "low")):
            p["darts"].append({"id": ids(f"{name}/{hand}/dart"),
                               "leg_a": ids(f"{name}/{hand}/dart_{first}"),
                               "apex": ids(f"{name}/{hand}/dart_apex"),
                               "leg_b": ids(f"{name}/{hand}/dart_{last}")})
    return p


def node(piece_, ids, label):
    return piece_["outline"][ms.edge_index(piece_, ids, label)]


def stretch(piece_, ids, first, last, reversed_=False):
    """A run from the node with one label to the node with another, anticlockwise."""
    index = [ms.edge_index(piece_, ids, label) for label in (first, last)]
    return ms.run(piece_, index[0], index[1] - 1, reversed_)


def sleeve(ids, name, s, half):
    """A drop-shoulder sleeve, its cap nearly flat; `half` is half the cap's width. Outline: 0 hem
    left, 1 hem right, 2 bicep right, 3 underarm right, 4 cap top, 5 underarm left, 6 bicep left."""
    L = s["length"]
    outline = [
        ms.line(ids, f"{name}/hem_left", (-s["hem_half"], 0.0)),
        ms.line(ids, f"{name}/hem_right", (s["hem_half"], 0.0)),
        ms.line(ids, f"{name}/bicep_right", (s["bicep_half"], L - 70.0)),
        ms.cubic(ids, f"{name}/underarm_right", (half, L), (0.75 * half, L + 0.3),
                 (0.45 * half, L + 1.0)),
        ms.cubic(ids, f"{name}/cap_top", (0.0, L + 1.0), (-0.45 * half, L + 1.0),
                 (-0.75 * half, L + 0.3)),
        ms.line(ids, f"{name}/underarm_left", (-half, L)),
        ms.line(ids, f"{name}/bicep_left", (-s["bicep_half"], L - 70.0)),
    ]
    return ms.piece(ids, name, outline)


def seam_up(ids, label, one, other, a0, a1, b0, b1):
    return ms.seam(ids, label, [stretch(one, ids, a0, a1)], [stretch(other, ids, b0, b1, True)])


def sew_sleeves(ids, f, b, change, seams, pieces, placements):
    s = dict(SLEEVE, **change)
    arm = node(f, ids, "right/underarm")
    half = ms.cap_width(ms.cubic_length(arm["p"], arm["h1"], arm["h2"],
                                        node(f, ids, "shoulder_right")["p"]))
    for name, side, first, last in (("Left sleeve", 1.0, f, b), ("Right sleeve", -1.0, b, f)):
        p = sleeve(ids, name, s, half)
        seams += [ms.seam(ids, f"{name}/cap", [stretch(first, ids, "right/underarm", "shoulder_right"),
                                                 stretch(last, ids, "shoulder_left", "left/underarm")],
                          [ms.run(p, 3, 4, True)]),
                  ms.seam(ids, f"{name}/underarm", [ms.run(p, 1, 2)], [ms.run(p, 5, 6, True)])]
        (_, y0), (_, y1) = ms.outline_bounds(p)
        placements.append(ms.arm_tube(p, side, ms.TEE_PLACE["sleeve_drop"],
                                      s["length"] - 0.5 * (y0 + y1), half / math.pi))
        pieces.append(p)


def dress(name, front=None, back=None, sleeves=None, collar=False, extra_hem=0.0, back_longer=0.0,
          grain_lean=0.0, dart=DART):
    """front, back: quarter widths to change, by level."""
    ids = ms.Ids(f"fit/{name}")
    levels = {}
    for side, change in (("Front", front or {}), ("Back", back or {})):
        q = dict(DRESS)
        q.update({lv: (DRESS[lv][0], w) for lv, w in change.items()})
        levels[side] = q
    # A collar stands clear of the throat in a wider neck.
    neck_half, front_neck, back_neck = ((NECK_HALF, FRONT_NECK, BACK_NECK) if not collar else
                                        (150.0, 105.0, 45.0))
    f = panel(ids, "Front", neck_half, front_neck, levels["Front"], extra_hem=extra_hem,
              dart=dart, grain_lean=grain_lean)
    b = panel(ids, "Back", neck_half, back_neck, levels["Back"], longer=back_longer)
    seams, pieces, placements = [], [f, b], []
    if sleeves is not None:
        sew_sleeves(ids, f, b, sleeves, seams, pieces, placements)
    seams += [
        seam_up(ids, f"{name}_{hand}", one, other, *ends)
        for hand, one, other in (("left", f, b), ("right", b, f))
        for name, *ends in (("shoulder", "shoulder_right", "neck_right", "neck_left",
                             "shoulder_left"),
                            # Above and below the waist apart, so the waists meet.
                            ("side", "right/hem", "right/waist", "left/waist", "left/hem"),
                            ("side_above", "right/waist", "right/underarm", "left/underarm",
                             "left/waist"))
    ]
    wrap, axis_z = 200.0, 30.0
    for p, side, turn in ((f, 1.0, 0.0), (b, -1.0, 180.0)):
        (_, y0), (_, y1) = ms.outline_bounds(p)
        placements.append(ms.placement(p, (0.0, NECK_Y + 20.0 - 0.5 * (y1 - y0), axis_z + side * wrap),
                                       (0.0, turn, 0.0), wrap))
    if collar:
        # A straight stand collar, open 50 mm at the centre front, set standing round the neckline.
        def neck(p):
            n = node(p, ids, "neck_right")
            return ms.cubic_length(n["p"], n["h1"], n["h2"], node(p, ids, "neck_left")["p"])
        length, height = neck(f) + neck(b) - 50.0, 80.0
        c = ms.piece(ids, "Collar", [
            ms.line(ids, "Collar/neck_left", (-0.5 * length, 0.0)),
            ms.line(ids, "Collar/neck_right", (0.5 * length, 0.0)),
            ms.line(ids, "Collar/top_right", (0.5 * length, height)),
            ms.line(ids, "Collar/top_left", (-0.5 * length, height)),
        ], grain=((-50.0, 50.0), (50.0, 50.0)))
        gap = 25.0 / neck(f)
        half_front = stretch(f, ids, "neck_right", "neck_left", True)
        first = copy.deepcopy(half_front)   # the front, from the gap round its wearer's right
        first["from"]["fraction"], first["to"]["fraction"] = 0.0, 0.5 - gap
        second = copy.deepcopy(half_front)
        second["from"]["fraction"], second["to"]["fraction"] = 0.5 + gap, 1.0
        seams.append(ms.seam(ids, "neck", [ms.run(c, 0, 0)],
                             [second, stretch(b, ids, "neck_right", "neck_left", True), first]))
        radius = length / (2.0 * math.pi) + 8.0
        placements.append(ms.placement(c, (0.0, NECK_Y + 20.0 + 0.5 * height, 15.0 - radius),
                                       (0.0, 180.0, 0.0), radius))
        pieces.append(c)
    poplin = ms.fabric(ids, "poplin")
    ms.lay_out(pieces)
    out = ms.project(pieces, seams, [poplin], {p["id"]: poplin["id"] for p in pieces}, placements)
    out["scene"]["simulation"]["quality"] = "draft"
    return out


# Room for the flat-capped sleeves to sit on the A pose's arms without pulling.
LOOSE = {lv: w + 25.0 for lv, (_, w) in DRESS.items()}

GARMENTS = {
    "control": {},
    "waist_small": {"front": {"waist": 187.0}, "back": {"waist": 187.0}},
    "hip_tight": {"front": {"hip": 240.0, "high_hip": 230.0, "hem": 245.0},
                  "back": {"hip": 240.0, "high_hip": 230.0, "hem": 245.0}},
    "bust_tight": {"front": {"bust": 232.0, "underarm": 232.0},
                   "back": {"bust": 232.0, "underarm": 232.0}},
    "sleeve_tight": {"front": LOOSE, "back": LOOSE, "sleeves": {"bicep_half": 144.0, "hem_half": 144.0}},
    # A waist close enough to stay on the hips, so that the length piles up above it.
    # Eased onto a front of the right length, so the surplus stays above the waist.
    "back_long": {"back_longer": 100.0, "front": {"waist": 212.0}, "back": {"waist": 212.0}},
    "hem_off_level": {"extra_hem": 50.0},
    "side_seam_swings": {"front": {"hip": 296.0, "high_hip": 257.0, "hem": 332.0},
                         "back": {"hip": 236.0, "high_hip": 227.0, "hem": 212.0}},
    "off_grain": {"grain_lean": 0.18},
    "collar_plain": {"collar": True},
}


def main():
    for name, change in GARMENTS.items():
        text = json.dumps(dress(name, **change), sort_keys=True, indent=2,
                          ensure_ascii=False) + "\n"
        out = OUT / name / "project.json"
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(text, encoding="utf-8", newline="\n")
        print(f"wrote {out.relative_to(ms.REPO_ROOT).as_posix()}")


if __name__ == "__main__":
    main()
