# OBJ export

What `fuail::io::export_obj` (`fuail-core/include/fuail/core/obj.hpp`) writes (FR-EXP-01), and
`fuail-cli export-obj` with it. The file is plain Wavefront OBJ: `v`, `vt`, `f`, `o` and `g`
lines, with no normals and no material library. The same input always gives the same bytes.

## What is written

- **Positions** come from the caller, one 3D point in millimetres per mesh vertex.
  `fuail-cli export-obj` passes the flat pattern layout (pattern x and y, z = 0);
  `fuail-cli simulate --export-obj` passes the draped garment in world space (`simulation.md`).
- **Units**: millimetres, centimetres or metres. Positions are divided by 1, 10 or 1000.
- **Axes**: for the flat layout (`ObjAxes::pattern`, the default), x and y are the pattern's x and
  y (y up in the pattern); z is along the pattern's normal, towards the viewer of the 2D window.
  For a draped garment (`ObjAxes::world`) they are the world axes of ADR 0005: +y up, +z the
  body's front, +x the body's left, which is the OBJ convention Blender's importer expects. With
  `ObjOptions::up` at `UpAxis::z` they are turned: +z up, -y the body's front, +x its left. What each program
  expects is in [usd-export.md](usd-export.md) (FR-EXP-07); `--for` and the Present panel choose by the program.
- **Faces** are the mesh triangles, anticlockwise seen from +z in the flat layout.
- **Unwelded** (the default): one `o` per piece, holding the piece's own vertices, UVs and faces.
  Sewn edges are left as separate, coincident (once draped) vertices.
- **Welded**: every seam and dart vertex pair is merged into one vertex at the mean of the
  positions merged, so no duplicate vertices remain along sewn edges. All vertices come first,
  then one object `o garment` with one `g` group per piece. A triangle whose corners welding
  merges into one another has no area left and is left out.
- **Thick**: each vertex is moved half the fabric's thickness out along its area-weighted
  vertex normal for the front surface, and half in for the back surface (the piece's fabric
  from the project's assignments, the default fabric otherwise; a welded vertex takes the mean
  of its pieces). Back faces run the other way. Every edge used by only one triangle gets a wall
  of two triangles joining front and back, so the result is a closed, outward-facing shell:
  one per piece unwelded, one for the garment welded, as long as no edge is shared by three or
  more triangles (three pieces sewn on one edge). Thin output writes the surface once.
- **Names**: `o` and `g` names are piece names with every ASCII character other than letters,
  digits, `_`, `-` and `.` replaced by `_` (UTF-8 letters such as `á` are kept). An empty name
  becomes `piece`; a repeated name gets `_2`, `_3` and so on.

## UVs

Each piece vertex has its own `vt`, in piece order, so a welded vertex keeps a different UV on
each piece it joins. The UVs are the pattern layout as the student arranged it: shifted so the
bounding box of all mesh vertices starts at 0 0, and divided by the box's longer side, the same
factor on both axes with no rotation. The longer side of the layout spans 0 to 1; the other
spans less. Thick output uses the same UVs on the back faces and walls.

## Header comments

```
# Fuáil OBJ export (FR-EXP-01)
# units: m (1 unit = 1000 mm)
# axes: x and y are the pattern's x and y; z is along the pattern's normal
# seams: welded
# shell: thick
# uv_scale_mm: 550 (1 UV unit = this many mm of pattern)
# uv_origin_mm: 0 0 (the pattern point at UV 0 0)
```

With `ObjAxes::world` the axes line reads
`# axes: world; y up, z the body's front, x the body's left`, or
`# axes: world; z up, -y the body's front, x the body's left`.

`uv_scale_mm` and `uv_origin_mm` give the real scale: the pattern point at UV (u, v) is
(origin x + u × scale, origin y + v × scale) mm. A fabric texture that covers S mm of cloth
repeats scale / S times per UV unit.
