# ADR 0011: Fabric appearance, prints and the presentation view

- **Status:** accepted (2026-12-24)
- **Relates to:** D3, D8, D11, D14, D18, D20, FR-FAB-07, FR-VIS-01, 02, 04, 05, FR-EXP-02, ADR 0009

## Context

M4 gives cloth a look: colour, texture, normal map, sheen, roughness and opacity, front and back
(FR-FAB-07), prints placed in millimetres (FR-VIS-02), lighting environments (FR-VIS-04), and
stills, turntables and glTF. The look has to agree between the pattern window, the garment window
and the exports.

## Decision

**A look belongs to the fabric.** `Fabric::appearance` holds the colours, the numbers and the names
of its image files. A `.fufab` file carries the colours and numbers, so a shared fabric looks the
same everywhere; it carries no images, because it is one small JSON file. A project holds the
images in its container. The key is left out when the look is the default, so older files still
read. Colours are sRGB from 0 to 1, as a colour picker shows them; the renderer works in linear
light.

**A print is placed by the cloth, not the mesh** (D8). It starts at the piece's grainline and runs
with the grain, so moving or turning a piece in the layout, or remeshing it, does not move the
print on it. Its size is `print_width_mm`, the width of one image on the cloth. A piece may shift,
turn or scale it (`prints` in the project). `fabric::print_frame` is the only place that turns this
into texture coordinates; both windows and the exports call it.

**Environments are computed, not photographed.** Each preset is a small set of soft lights over a
gradient, written for this project and evaluated in code. FR-VIS-04 asks for CC0 images; these are
ours, so there is no licence to track, no download and nothing to bundle. The renderer builds from
one function the diffuse light (nine spherical harmonics) and the reflections (a prefiltered map by
roughness). The visible background is separate: two colours the user chooses, top and bottom, so
that a still can have a plain or a graded backdrop under any light.

**Shading** is the metallic-roughness model of glTF 2.0 with metalness 0 and the Charlie sheen of
`KHR_materials_sheen`, so that what the window shows is what the `.glb` describes. One light casts
a shadow through a depth map.

**Thickness** is drawn by moving the right side out and the wrong side in by half the cloth's
thickness along the vertex normals, and closing the free edges with a strip. The simulation mesh
stays a single layer.

## Consequences

- Schema 5 gains `prints`, and a fabric's optional `appearance`. No released version has written
  schema 5, so it is not bumped.
- Imported environment images are not supported. Adding them later needs an image reader for HDR
  files and changes nothing else.
- Cloth more transparent than opaque is blended back faces first. Two transparent layers of the
  same garment can still blend in the wrong order.
