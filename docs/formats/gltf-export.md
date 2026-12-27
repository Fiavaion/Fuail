# glTF export

What `fuail::cloth::export_glb` (`fuail-core/include/fuail/core/cloth.hpp`) writes (FR-EXP-02),
from `fuail-cli simulate --export-glb` and from the Present panel: the draped garment as one binary
glTF 2.0 file (`.glb`). The same input always gives the same bytes. The body is not in it.

## What is written

- **Units and axes** are glTF's own and need no setting: metres, +Y up, the garment's front towards
  +Z.
- **Nodes:** one per pattern piece, in the project's order, named after the piece.
- **Thick** (the app's default): each piece has three primitives: its right side and its wrong
  side, moved apart by the cloth's thickness along the vertex normals, and a rim closing its free
  edges. The thickness is the simulated one, with any painting and interfacing. Each side is in its
  own material and faces outwards, so nothing needs to be drawn from both sides.
- **Thin:** one primitive per piece, in the right side's material, which is marked `doubleSided`.
- **Seams** leave no crack: vertices sewn together are written at their mean position, with one
  normal and one thickness. They stay separate vertices, because each piece has its own texture
  coordinates.
- **Texture coordinates** (`TEXCOORD_0`) place the print as the windows show it: the fabric's
  print width, along the piece's grain, with the piece's own shift, turn and scale
  (`fabric.md`, ADR 0011). They run past 0 to 1, and the sampler repeats. They are written
  for a fabric without a print too, so one can be added later at real size.

## Materials

Two for each fabric used, its right side and its wrong side (` (back)` after the name). Colours in a
project are sRGB and are written as linear factors, as glTF asks.

| Fabric | glTF |
|---|---|
| Colour of the side | `pbrMetallicRoughness.baseColorFactor` |
| Opacity | its alpha; `alphaMode` is `BLEND` below 1, or when the print has see-through pixels |
| Texture | `baseColorTexture`, multiplied by the colour |
| Roughness | `roughnessFactor`; `metallicFactor` is 0 |
| Normal map | `normalTexture` (+Y up the image) |
| Sheen | the `KHR_materials_sheen` extension, left out when the sheen is black |

Images are the project's own PNG files, embedded unchanged.

## When it fails

The keys are `gltf.export.*`: no garment, a point that is not a number, an image that is missing
from the project or is not a PNG this program reads, or a file past the format's 4 GB.
