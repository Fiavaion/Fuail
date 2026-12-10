# Sample projects (FR-APP-06)

Garments drafted for Fuáil and released under CC0 1.0: nothing here is copied from another
pattern source. Each folder holds a plain `project.json` (schema 3, `docs/formats/project.md`), the
form the app saves inside a `.fuail` container, sized to the built-in body and arranged round it.

| Sample | Pieces | Sewing and hold | Fabric |
|---|---|---|---|
| `t_shirt` | front, back, two drop-shoulder sleeves | shoulders, sides, sleeve caps (each about 10 mm longer than its armhole, eased in), sleeve underarms, all welded; hangs from the shoulders | the cotton jersey preset |
| `circle_skirt` | four quarter-circle gores (left, front, right, back) | four seams, welded; 16 tacks hold the waist edge 5 mm outside the body's waist | the satin preset |
| `pleated_skirt` | 24 knife pleats, all folding the same way, each cut as three layers (face, under and back) so it starts folded and pressed | the 72 layers sewn edge to edge into one band, welded; the outer and inner folds carry a 120° fold rest angle at twice the bending; layers 2, 1 and 0 keep face, under and back in order; 96 tacks hold every layer's top at the waist, as a waistband does | the wool suiting preset |

Each sample is also a regression scene: `tests/scenes/samples_test.cpp` drapes it and compares the
result with `tests/golden/garments/`.

The files are written by `tools/samples/make_samples.py`, which holds the measurements and the
arrangement. To change a sample, change the script and rerun it:

    python -I tools/samples/make_samples.py

The projects carry copies of their fabric presets (FR-FAB-02), so rerun it after a preset in
`fuail-core/fabrics/` changes, then regenerate the goldens (`tests/golden/garments/README.md`).
With `--fuail <folder>` it also writes each sample as a `.fuail` container that the app and
`fuail-cli` open.
