# Drapes to photograph (FR-AI-01, M5 C15)

One file per preset fabric: the 300 mm swatch settled on its round support, simulated on a 6 mm mesh.
`tests/scenes/fabric_photo_test.cpp` photographs each with a made-up camera and estimates the bending
stiffness from the photo. The estimate simulates on meshes of its own, 8 to 14 mm, so it never sees the
drape it is asked to match.

## Format (`fuail-drape-golden`, version 1)

| Key | Meaning |
|---|---|
| `preset` | the fabric's id |
| `support_mm` | the support's diameter |
| `mesh_mm` | the particle distance |
| `positions_mm` | the settled positions, +Y up, the support's top at 0, to 0.1 mm, one vertex a line, in the mesh's order |

## Regenerating

They follow the solver, the mesher and the presets, and take about three minutes:

    build/windows/tests/scenes/Release/fuail-scene-tests -tc="*write the drapes to photograph*" --no-skip
