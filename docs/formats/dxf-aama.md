# DXF-AAMA / ASTM D6673 import and export

What `fuail::pattern::import_dxf` (`fuail-core/include/fuail/core/dxf.hpp`) reads from a
pattern DXF file (FR-IMP-02). Fuáil has its own reader: DXF is plain text, and pattern files use
a small part of it.

## Sources

The ASTM D6673 text is paywalled, so the layer meanings below come from public sources. Each
row of the layer table says which one it was checked against.

- **[P]** Patro's notes on the DXF-ASTM format, which reproduce the ASTM D6673 layer table:
  <https://fabricesalvaire.github.io/Patro/resources/file-format/dxf-astm.html>
- **[S]** Seamly2D's layer constants, `src/libs/vdxf/dxfdef.cpp`, and its writer
  `src/libs/vdxf/vdxfengine.cpp`: <https://github.com/FashionFreedom/Seamly2D>
- **[V]** Valentina's writer `src/libs/vdxf/vdxfengine.cpp` and its libdxfrw fork
  (`DRW_ASTMNotch`, a POINT with an angle in group 50): <https://gitlab.com/smart-pattern/valentina>
- **[A]** The Autodesk DXF reference, for header variables and entities:
  <https://help.autodesk.com/cloudhelp/2017/ENU/AutoCAD-DXF/files/index.htm>

## File structure

- ASCII DXF only: group code and value pairs on alternate lines. R12 (AC1009) is the AAMA norm.
  R2000 and later files are read too: handles, owner references and subclass markers are
  ignored. Binary DXF is refused with `dxf.error.binary`. A file that does not start with a
  `SECTION` is refused with `dxf.error.not_dxf`.
- **One piece per INSERT** of a block, as ASTM D6673 groups each piece into one block [P] and
  Seamly2D and Valentina write one block and one INSERT per piece [S, V]. The INSERT's position,
  X and Y scale (41, 42) and rotation (50) and the block's base point are applied. Blocks
  inside blocks are not expanded (`dxf.warning.unsupported_entity`).
- A file **without INSERTs** is read as loose geometry: one piece per closed boundary (the cut
  lines on layer 1, or the sew lines on layer 14 if there are none). Every other line, point
  and text goes to the boundary that contains it, or the nearest one.
- Entities read: `LINE`, `POLYLINE`/`VERTEX`/`SEQEND`, `LWPOLYLINE` (bulges become circular
  arcs, written as cubics within 0.01 mm), `ARC`, `CIRCLE`, `POINT`, `TEXT`, `MTEXT`, `INSERT`.
  `ATTDEF`, `ATTRIB` and `VIEWPORT` are skipped silently; any other entity type is skipped with
  `dxf.warning.unsupported_entity` (for example `SPLINE`, `ELLIPSE`, `HATCH`).
- Boundaries drawn as separate lines are joined end to end, and an open polyline whose ends
  meet is closed (layers 1, 11 and 14).

## Layers

| Layer | ASTM meaning [P] | Checked in | Fuáil reads it as |
|---|---|---|---|
| 1 | Piece boundary (cut line), style and piece text | P, S, V | The outline when the piece has no sew line. Otherwise it gives each edge's seam allowance: the distance straight out from the middle of the stitch-line edge to the cut line, to 0.01 mm |
| 2 | Turn points of layers 1, 8, 11, 14 | P, V (POINTs) | Corners: a vertex here stays a sharp corner |
| 3 | Curve points of layers 1, 8, 11, 14 | P, V (POINTs) | A vertex here (and not on layer 2) becomes a smooth node: the segments beside it become cubics through every point, with chord-length Catmull-Rom tangents |
| 4 | Notches | P, S, V | A notch on the nearest outline edge at its arc-length fraction. A POINT (Valentina, with an angle) or a LINE (Seamly2D), whose end nearer the outline is used |
| 5 | Grade reference lines | P | Internal mark line |
| 6 | Mirror line | P, S | `fold_edge` if it lies on a straight outline edge; otherwise an internal fold line and `dxf.warning.mirror_not_edge` |
| 7 | Grain line | P, S, V | The grainline: the longest straight segment on the layer (arrow heads are shorter) |
| 8 | Internal lines | P, S, V | Internal mark lines; closed ones become `region` shapes |
| 9, 10 | Stripe and plaid reference lines | P | Internal mark lines |
| 11 | Internal cutouts | P, S, V | Holes (stored clockwise) |
| 12 | Unused | P | Ignored |
| 13 | Drill holes | P, S, V | Drill points. A CIRCLE here gives a drill at its centre |
| 14 | Sew lines | P, S, V | **The outline** when present: the simulation uses the stitch line (FR-PAT-06) |
| 15 | Annotation text | P, V | Text. Seamly2D also writes drill points here [S], so POINTs on 15 are drills |
| 19 | Global text | S, V | Text only (units) |
| 80 to 83 | T, castle, check and U notches | P, V | Notches, as layer 4 (stored as slits) |
| 84 to 87 | Quality validation curves | P | Ignored: they repeat layers 1, 8, 11 and 14 |
| any other | not AAMA | — | Lines become internal marks, points mark points, with `dxf.warning.unknown_layer` once per layer |

Layer names are compared as text after trimming, so `"1"` matches and `"01"` does not; ASTM
requires numbered layers [P].

## Text

- **Piece name:** the first text in the block starting `Piece Name:` (case ignored), else the
  block name. Valentina checks for this label when it reads text [V].
- **Units:** a text starting `Units:` anywhere in the file: `METRIC` or `MM` is millimetres,
  `CM` centimetres, `ENGLISH`, `IN` or `INCH` inches. *Not verified against the standard*: the
  `METRIC`/`ENGLISH` spelling is the common AAMA convention, not confirmed from a primary source.

- **Quantity:** the whole number, 1 to 1000, at the start of a text starting `Quantity:`; else 1.
- Text that is not UTF-8 is read as Windows-1252, and AutoCAD's `\U+XXXX` escapes are decoded in
  names.

## Units

The first of these that is present decides (`units_from_file = true`):

1. the AAMA `Units:` text;
2. `$INSUNITS` [A]: 1 inch, 2 foot, 4 mm, 5 cm, 6 m (0, unitless, falls through; other values
   warn with `dxf.warning.units_unknown`);
3. `$MEASUREMENT` [A]: 0 imperial (inches), 1 metric (mm).

With none of them the file is read as millimetres and `units_from_file` is false, so the app can
ask the user to confirm.

## Result

Every returned piece passes `pattern::validate`: outline anticlockwise, holes clockwise, y up as
in DXF. A piece that cannot be made valid is left out with `dxf.warning.invalid_piece`; one
without a closed outline with `dxf.warning.no_boundary`. A file with no usable piece is refused
with `dxf.error.no_pieces`.

## Errors and warnings

| Key | Meaning |
|---|---|
| `dxf.error.binary` | binary DXF |
| `dxf.error.not_dxf` | not DXF at all |
| `dxf.error.syntax` | a group code that is not an integer, or a code with no value (`{line}`) |
| `dxf.error.bad_number` | a coordinate or flag that is not a finite number (`{line}`) |
| `dxf.error.no_pieces` | no usable piece |
| `dxf.warning.unknown_layer` | a layer that is not AAMA (`{layer}`) |
| `dxf.warning.unsupported_entity` | an entity type that is skipped (`{entity}`) |
| `dxf.warning.missing_block` | an INSERT of an undefined block (`{block}`) |
| `dxf.warning.no_boundary` | a piece without a closed outline (`{piece}`) |
| `dxf.warning.invalid_piece` | a piece left out because its geometry is impossible (`{piece}`) |
| `dxf.warning.extra_boundary` | more than one outline; the largest is used (`{piece}`) |
| `dxf.warning.mirror_not_edge` | a mirror line that is not on the outline (`{piece}`) |
| `dxf.warning.degenerate_shape` | a line or hole with no length or area, left out (`{piece}`) |
| `dxf.warning.units_unknown` | a units value that is not recognised (`{units}`) |

## Not read yet

`SPLINE` and `ELLIPSE` entities, nested blocks, INSERT arrays (columns and rows), extrusion
directions other than +Z, grading (layer 5 is kept only as lines), notch kinds (all notches are
stored as slits), and the `Size:` and other style text fields.

## Export

`fuail::pattern::export_dxf` (FR-EXP-06; `fuail-cli export-dxf`) writes R12 (AC1009) text in
millimetres, with the units stated in all three ways above. Each piece is a block `PIECE1`,
`PIECE2`, … inserted once where it lies in the pattern window, holding:

| Layer | Holds |
|---|---|
| 1 | The cut line, from the seam allowances; `Piece Name:` and `Quantity:` texts |
| 14 | The stitch line |
| 2, 3 | A POINT at every corner (2) and at every point along a curve (3) of layers 8, 11 and 14 |
| 4 | A POINT for each notch, on the stitch line |
| 6 | The edge cut on the fold |
| 7 | The grainline, from start to end |
| 8 | Internal lines and shapes |
| 11 | Holes |
| 13 | Drill holes and marked points |

Curves are written as points within 0.02 mm of them. Reading the file back gives the outline
within 0.1 mm, with a node at each of those points. The kinds of internal lines, notches and
points, darts as such, symmetric pairs, seams and fabrics have no place in the format and are not
kept. Text is Windows-1252, with `\U+XXXX` for any other character.
