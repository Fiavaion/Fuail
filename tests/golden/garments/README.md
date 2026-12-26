# Sample garment goldens (FR-APP-06, M2 criterion C10)

One file per sample in `fuail-core/samples/`: where the CPU solver settled it on the built-in body at
the Normal setting. `tests/scenes/samples_test.cpp` drapes each sample again and compares.

## Format (`fuail-garment-golden`, version 1)

| Key | Meaning |
|---|---|
| `sample` | the sample's folder name |
| `frames` | frames of 1/30 s from the arranged start to settled (no vertex faster than 5 mm/s over 10 frames) |
| `vertices` | mesh vertices, in the mesh's order |
| `tolerance_mean_mm` | the test passes when the mean distance between its settled vertices and these is at most this |
| `tolerance_silhouette_mm` | and when, seen from the front, the garment's least and greatest x in every 20 mm band of height are each within this of these |
| `positions_mm` | the settled positions, world axes (+Y up, +Z the body's front), mm to 0.1 mm, one vertex a line |

## Regenerating

The goldens follow the solver, the mesher and the fabric presets. After a deliberate change to
any of them (and after rerunning `tools/samples/make_samples.py` if a preset changed), build and
run, from the repository root on Windows:

    build/windows/tests/scenes/Release/fuail-scene-tests -tc="*write the sample garment goldens*" --no-skip

(on macOS, `build/macos/tests/scenes/fuail-scene-tests`). Then look at the drapes before
committing the new files: export them with `fuail-cli simulate --export-obj`.
