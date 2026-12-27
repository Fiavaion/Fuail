# Sample projects (FR-APP-06)

Garments drafted for Fuáil and released under CC0 1.0: nothing here is copied from another
pattern source. Each folder holds a plain `project.json` (schema 3, `docs/formats/project.md`), the
form the app saves inside a `.fuail` container, sized to the built-in body and arranged round it.

| Sample | Pieces | Sewing and hold | Fabric |
|---|---|---|---|
| `t_shirt` | front, back, two drop-shoulder sleeves | shoulders, sides, sleeve caps (each about 10 mm longer than its armhole, eased in), sleeve underarms, all welded; hangs from the shoulders | the cotton jersey preset |
| `circle_skirt` | four quarter-circle gores (left, front, right, back) | four seams, welded; 16 tacks hold the waist edge 5 mm outside the body's waist | the satin preset |

Each sample is also a regression scene: `tests/scenes/samples_test.cpp` drapes it and compares the
result with `tests/golden/garments/`.

The files are written by `tools/samples/make_samples.py`, which holds the measurements and the
arrangement. To change a sample, change the script and rerun it:

    python -I tools/samples/make_samples.py

The projects carry copies of their fabric presets (FR-FAB-02), so rerun it after a preset in
`fuail-core/fabrics/` changes, then regenerate the goldens (`tests/golden/garments/README.md`).
With `--fuail <folder>` it also writes each sample as a `.fuail` container that the app and
`fuail-cli` open.
