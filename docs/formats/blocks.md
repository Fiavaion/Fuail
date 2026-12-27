# Starter blocks (FR-PAT-10)

`block.add` drafts a close-fitting pattern from the built-in body as it is now, sews it up and places it
round the body ready to drape. The drafts were written for this project and are released CC0. The code
is `fuail-core/src/avatar/blocks.cpp`; keep this file in step with it.

| Field | Type | Notes |
|---|---|---|
| `kind` | `bodice`, `bodice_sleeves`, `skirt` or `trousers` | |
| `id` | new UUID, optional | every id in the block is made from it, so a repeated command gives the same block |
| `front`, `back`, `sleeve` | text, optional | the pieces' names; `Front`, `Back` and `Sleeve` if absent |

The pieces go to the right of the pattern already there, level with its foot, and use the project's
default fabric until one is assigned. The command refuses an imported body, which has no landmarks.

All lengths below are millimetres. "Front" and "back" lengths of a tape are the parts of it before and
behind the side seams, which lie in one upright plane through the middle of the body, so that they hang
plumb.

## Bodice

A whole front and a whole back, to the waist.

- **Length** at the neck point: from the side of the neck over the bust point (at the back, over the same
  place behind) and down to the waist, and a little over.
- **Width** at the armhole: a quarter share of the bust tape, front or back, with 12% of the bust as ease
  over the whole (16.5% with sleeves), and never less than the shoulder needs.
- **Bust dart** in the side seam: the front is longer than the back by what the bust takes up; the dart
  takes that out again. A body whose back is the longer gets none, and panels of equal length.
- **Waist**: 60 of ease. The side seam takes up to 25 of the shaping and one dart the rest, up to 45.
- **Armhole**: from the shoulder point to 25 below the armpit (35 with sleeves).
- **Start**: front and back are bent over the shoulders, so that the shoulder seams close before the cloth
  can slide down.
- **Sleeves** are set in, a linked pair, and end above the elbow. The cap's height is solved so that the
  cap is 3% longer than the armhole. Longer sleeves need a start that bends with the arm (TD-004).

## Skirt

A whole front and a whole back, to the knee. Hip ease 60, waist ease 24. The side seam takes up to 30 of
the shaping from hip to waist, one or two darts the rest. An elastic along the waist, the body's own
waist long, holds it up as a waistband would.

## Trousers

A front and a back for each leg, linked pairs, ending 90 above the ankle.

- **Legs** follow the body's own, which stands with its feet apart, so they slope outwards. The hem is the
  calf plus 200 round. The back hem lies further back than the front's, because the calf stands behind the
  hip, so that the side seam hangs plumb.
- **Hip** ease 80. **Crotch**: 10 below the body's; the fork is 5% of the hip at the front and 11% at the
  back, whose centre seam slants 20 in at the waist and rises 10 over the seat. The back's fork sits lower
  by enough to make the two inside legs equally long.
- **Waist** ease 24, held by an elastic as the skirt's is. The side seam takes up to 25 of the shaping,
  one or two darts the rest.

## Checks

`tests/unit/blocks_test.cpp` drafts every block on five bodies, small to large, and checks that it is a
valid pattern whose seams match. `tests/scenes/blocks_test.cpp` drapes every block on three bodies in
calico and reads it with the [fit report](fit-report.md), which must find no fault. Trousers may keep
a slight one (TD-009).
