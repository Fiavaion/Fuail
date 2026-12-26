# Sample projects (FR-APP-06)

Garments drafted for Fuáil and released under CC0 1.0: nothing here is copied from another
pattern source. Each folder holds a plain `project.json` (schema 6, `docs/formats/project.md`), the
form the app saves inside a `.fuail` container, sized to the built-in body and arranged round it. The
program holds them all: **File > Open a sample garment** starts a project from one, and **File > Add a
sample garment** (the command `sample.add`) puts one on over what the body already wears.

| Sample | Pieces | Sewing and hold | Fabric |
|---|---|---|---|
| `t_shirt` | front, back, two drop-shoulder sleeves | shoulders, sides, sleeve caps (each about 10 mm longer than its armhole, eased in), sleeve underarms, all welded; hangs from the shoulders | the cotton jersey preset |
| `circle_skirt` | four quarter-circle gores (left, front, right, back) | four seams, welded; 16 tacks hold the waist edge 5 mm outside the body's waist | the satin preset |
| `shirt` | front (placket marked), back, two long sleeves, two cuffs, collar stand and collar | as the T-shirt; each cuff sewn into a tube and to its sleeve hem, which is 40 mm longer and eased in; the stand to the neckline and the collar to the stand, that seam pressed flat so that the collar turns down (FR-SEW-06); medium fusible interfacing in cuffs, stand and collar (FR-PNT-05); all welded; layer 0; T pose | the poplin preset |
| `lined_jacket` | left and right fronts, back, two long sleeves; lining fronts and back | shell and lining each sewn as the T-shirt; the lining sewn to the shell, not welded, round the front edges, neckline and hem, and tacked to it along the shoulders and armholes; shell layer 2 over lining layer 1 (FR-SEW-10); T pose, with room under it for the shirt | the wool suiting preset; lining from the viscose lining preset |
| `pleated_skirt` | front and back, each one piece with 12 knife pleats, and a waistband in two parts | the pleats are fold lines pressed flat (FR-SEW-07), so each panel starts folded (ADR 0014); they are cut wider towards the hem, so the closed skirt follows the hips; both layers under each pleat are sewn to its face at the waist, as the pleat tool does, and the band over them; side seams under a pleat; medium fusible interfacing in the band | the wool suiting preset |

Each sample is also a regression scene: `tests/scenes/samples_test.cpp` drapes it and compares the
result with `tests/golden/garments/`; `tests/scenes/layer_test.cpp` puts the jacket on over the shirt
and moves the arms (M3 C9).

The files are written by `tools/samples/make_samples.py`, which holds the measurements and the
arrangement. To change a sample, change the script and rerun it:

    python -I tools/samples/make_samples.py

The projects carry copies of their fabric presets (FR-FAB-02), so rerun it after a preset in
`fuail-core/fabrics/` changes, then regenerate the goldens (`tests/golden/garments/README.md`).
With `--fuail <folder>` it also writes each sample as a `.fuail` container that the app and
`fuail-cli` open.
