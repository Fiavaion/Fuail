# GarmentCode pattern import

What `fuail::pattern::import_garmentcode` (`fuail-core/include/fuail/core/garmentcode.hpp`) reads
from a pattern specification written by GarmentCode or found in its dataset (FR-IMP-06). The format
is that of the MIT-licensed <https://github.com/maria-korosteleva/GarmentCode>. Such files end in
`_specification.json`.

## What is read

| In the file | In Fuáil |
|---|---|
| `properties.units_in_meter` | The scale. Without it, centimetres are assumed and the import says so |
| `pattern.panels.<name>` | One piece. Underscores in the name become spaces |
| `vertices`, `edges[].endpoints` | The outline. The edges must follow on from each other and close |
| `edges[].curvature` | Curved edges, see below |
| `pattern.stitches` | Seams between whole edges. The end of one edge meets the start of the other, or start meets start if the stitch is marked `right_wrong` |
| A stitch between two straight, equally long edges that meet at a point inside the piece | A dart |

A panel whose edges run clockwise is drawn from its wrong side (the back of a garment as seen from
the front). It is turned over, so every piece is shown from its right side, as GarmentCode does
when it prepares a pattern itself.

`curvature` is a type and its numbers. Points are shares of the edge's length, along the edge and
to its left, unless `properties.curvature_coords` is `absolute`.

- `quadratic`: one control point. The older form, a bare pair of numbers, is the same.
- `cubic`: two control points.
- `circle`: radius, whether it is the longer way round, whether it bulges to the edge's right. It
  becomes cubic curves that keep within 0.0005% of the radius of the true arc.

## What is not read

- `translation` and `rotation`, where a panel is placed round GarmentCode's own body. Fuáil's bodies
  differ, so pieces are laid out in rows and arranged in Fuáil.
- `parameters` and `parameter_order`, which only GarmentCode can use.
- Grain lines, notches and seam allowances: the format has none. The grain runs up the file's y.

## Damaged files

A panel that cannot be read (or has more than 1,000 edges), and stitches to it, are left out and the
import says so. A file of more than 2,000 panels is refused.
