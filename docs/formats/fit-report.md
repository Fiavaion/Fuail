# The fit report

What the Fit panel says about a draped garment (FR-AI-02 stage 1), and the numbers behind it. The
second stage, which explains it with a language model, is in [fit-tutor.md](fit-tutor.md). This one is
geometry only: no model is involved, and the same positions always give the same report. The code is
`fuail-core/src/fit/report.cpp`; its interface is `fuail/core/fit.hpp`.

The report is read from a garment at rest. While the cloth still moves, the panel shows the reading
with a note that it may change.

## Ease

At each closed tape of the body (neck, bust, underbust, waist, high hip, hip, bicep, wrist, thigh,
calf) the report measures round the garment **as it was cut**, whatever the cloth is stretched or
folded to now. Ease is that length less the body's. The least ease a woven garment needs:

| Tape | mm | Tape | mm |
|---|---|---|---|
| Neck | 5 | Hip | 25 |
| Bust | 40 | Bicep | 20 |
| Underbust | 25 | Wrist | 10 |
| Waist | 15 | Thigh | 25 |
| High hip | 20 | Calf | 20 |

A fabric whose strain limit is above 25% is a knit. A knit may be cut smaller than the body, by up
to a quarter of its strain limit.

Cloth painted to shrink counts at its shrunk length. An imported body has no tapes, so ease is not
read there, the panel says so, and a place is named only by its side.

## Findings

Every finding has a severity; 1 is the threshold for reporting it, and the list runs from the most
severe down. Regions smaller than 40 cm² count for less.

| Finding | What is measured | Severity 1 |
|---|---|---|
| Too tight | Ease short of what the tape needs | any shortfall; each 15 mm more adds 1 |
| Stretched | Strain along the warp or the weft | 35% of the fabric's strain limit |
| Presses hard | Contact pressure on the body | 4 kPa |
| Drag lines | Curvature that goes in and out over 60 mm, its folds running one way at 25° to 65° from the vertical | 20 per metre: folds 60 mm apart, 2.5 mm deep to each side |
| Extra length | How much of the length cut is taken up by folds across the grain, over cloth 160 mm wide and 80 mm long | 12% |
| Side seam | The lean of a side seam to the front or back on its way down | 4° |
| Centre line | The lean of the warp at the centre front or back | 4° |
| Hem | How much lower one quarter of the hem hangs than the quarter opposite, so flutes do not count. The hem is the lowest edge round the body, or on trousers the lowest round each leg | 20 mm |
| Collapse | How far the free edge of a piece that was set standing above its seam has dropped against that seam | 15 mm |

Two rules keep one fault from filling the list:

- Stretch, pressure, drag lines and extra length within 160 mm of a tight tape follow from it, and
  are left out: in height for a tape round the torso, in any direction for one round a limb.
- Drag lines on cloth that is too long are the same fault, and are left out.

Drag lines that meet near one point (within 50 mm of it, and at most 300 mm away) are reported at
that point, since it is where the cloth is caught.

On a body without tapes the report cannot tell a leg from a sleeve, so a garment that has a tube
lower than its lowest edge round the body gets no hem finding.

## Where the numbers come from

The ease needed is ordinary pattern-cutting practice for a close-fitting woven garment. The other
thresholds were set on the garments in `tests/golden/fit/`, so that each planted fault comes first
and the garment that fits reports nothing. They have not been judged by a fashion tutor.
