# Sample projects (FR-APP-06)

Garments drafted for Fuáil and released under CC0 1.0: nothing here is copied from another
pattern source. Each folder holds a plain `project.json` (schema 4, `docs/formats/project.md`), the
form the app saves inside a `.fuail` container, sized to the built-in body and arranged round it.

| Sample | Pieces | Sewing and hold | Fabric |
|---|---|---|---|
| `t_shirt` | front, back, two drop-shoulder sleeves | shoulders, sides, sleeve caps (each about 10 mm longer than its armhole, eased in), sleeve underarms, all welded; hangs from the shoulders | the cotton jersey preset |
| `circle_skirt` | four quarter-circle gores (left, front, right, back) | four seams, welded; 16 tacks hold the waist edge 5 mm outside the body's waist | the satin preset |
| `shirt` | front (placket marked), back, two short sleeves, two cuffs, one-piece collar | as the T-shirt; each cuff sewn into a tube and 1:1 to its sleeve hem; the collar's neck edge to the neckline, its fall turned out over the stand along a fold line (FR-SEW-07); all welded; layer 0 | the poplin preset |
| `lined_jacket` | left and right fronts, back, two elbow-length sleeves; lining fronts and back | shell and lining each sewn as the T-shirt; the lining sewn to the shell, not welded, round the front edges, neckline and hem, open at the armholes; shell layer 2 over lining layer 1 (FR-SEW-10), so it goes over the shirt | the wool suiting preset; lining from the satin preset (no viscose lining preset yet) |
| `pleated_skirt` | 24 knife pleats, all folding the same way, each cut as three layers (face, under and back) so it starts folded and pressed | the 72 layers sewn edge to edge into one band, welded; the outer and inner folds carry a 120° fold rest angle at twice the bending; layers 2, 1 and 0 keep face, under and back in order; 96 tacks hold every layer's top at the waist, as a waistband does | the wool suiting preset |

Each sample is also a regression scene: `tests/scenes/samples_test.cpp` drapes it and compares the
result with `tests/golden/garments/`; `tests/scenes/layer_test.cpp` dresses the body in the shirt
under the jacket and moves its arms (M3 C9).

The files are written by `tools/samples/make_samples.py`, which holds the measurements and the
arrangement. To change a sample, change the script and rerun it:

    python -I tools/samples/make_samples.py

The projects carry copies of their fabric presets (FR-FAB-02), so rerun it after a preset in
`fuail-core/fabrics/` changes, then regenerate the goldens (`tests/golden/garments/README.md`).
With `--fuail <folder>` it also writes each sample as a `.fuail` container that the app and
`fuail-cli` open.
