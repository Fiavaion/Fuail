# USD export

What `fuail::cloth::export_usda` (`fuail-core/include/fuail/core/usd.hpp`) writes (FR-EXP-03, D20), from
`fuail-cli simulate --export-usd` and from the Present panel: the garment and the body as one USD text file
(`.usda`), still or moving. The same input always gives the same text.

## Units and axes for each program (FR-EXP-07)

| For | USD | OBJ |
|---|---|---|
| Blender | m, +Z up, front -Y | m, +Y up, front +Z |
| Maya | cm, +Y up, front +Z | the same |
| Unreal Engine | cm, +Z up, front -Y | the same |
| Unity | m, +Y up, front +Z | the same |

All are right-handed, with +X the body's left. A USD file says its unit and its up axis (`metersPerUnit`,
`upAxis`), and a program that reads them brings any of these in upright and life-size. An OBJ file cannot say it,
so it has to be in what the program expects with its import settings as installed. glTF files are always in metres
with +Y up; every program that reads them knows that, so they need no choice.

## What is written

```
/Garment                 the default prim
  /Pieces/<piece>        a mesh for each pattern piece
  /Body                  the body, one mesh
  /Seams/Seam_<n>        which points each seam joins
  /Materials/<fabric>    its right side; <fabric>_back its wrong side
```

- **Names** of prims have only letters, digits and `_`, so `Barr na muinchille` becomes `Barr_na_muinchille`. The
  name as the student wrote it is in `fuail:name`.
- **Thin:** the mesh is one surface, `doubleSided`. **Thick:** the right side's points, then the wrong side's, in the
  same order, then faces that close the free edges. The two `GeomSubset`s give each side its material. As in the glTF
  file, points sewn together are at one place and seams leave no crack.
- **Points** are to 0.01 mm, normals to three decimals.
- `primvars:st` places the print, along the grain at its real size, and runs past 0 to 1. `primvars:pattern` is each
  point's place on the flat pattern, in mm.
- **Each piece** has `fuail:name`, `fuail:piece` (its UUID in the project) and `fuail:fabric`.
- **Each seam** has `fuail:meshes`, the pieces it joins, and four lists of equal length: point `pointA[i]` of mesh
  number `meshA[i]` is sewn to point `pointB[i]` of mesh number `meshB[i]`. They count the right side's points.
- **Materials** are `UsdPreviewSurface`: colour, print, roughness, opacity and normal map. It has no sheen, so that
  is in `fuail:sheenColor` and `fuail:sheenRoughness`, for whoever sets the material up by hand.
- **Images** go in a folder beside the file, named after it: `dress.usda` and `dress_images/`. They must stay together.

## A walk

With a walk, `points`, `normals` and `extent` have a time sample for each frame, from 1, at the walk's frame rate.
Frame 1 is the drape pose; the body then goes over into the walk. Garment and body are where they are in the room, so
they move along the floor. The mesh itself does not change from frame to frame.

A walk takes about 1 MB of text a frame for a garment of 5,000 points with the body.

**Blender** plays a file's frames one by one at the scene's own frame rate, 24 in a new file: set it to the walk's
(Output properties, Frame Rate) or the body walks slowly. Checked with Blender 5.1's importer, for the Blender and
the Maya variant: every point within 0.001 mm, upright, life-size, with its materials and prints.

## When it fails

The keys are `usd.error.*`: no garment, a frame that cannot be read, a point that is not a number, a missing image, a
file that cannot be written, or an export that was stopped. What was written is then removed, and a file
that was there before stays as it was.
