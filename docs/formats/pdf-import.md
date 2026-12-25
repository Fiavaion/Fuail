# PDF pattern import

What `fuail::io::pdf` (`fuail-core/include/fuail/core/pdf_import.hpp`) reads from a pattern printed to PDF
(FR-IMP-04): drawn lines at 1:1, pages of a tiled pattern joined into one sheet, and one size chosen from
several. The reader is Fuáil's own. It needs only the packing library that zip files already use, and it
keeps the layer names that tell sizes apart.

## What is read

| In the file | In Fuáil |
|---|---|
| Lines and curves drawn on the page, in forms too | Lines in mm, 72 points to the inch, `UserUnit` and page rotation applied |
| Layers (optional content) | Part of the kind of line. Layers the file switches off are listed but not chosen |
| Colour, thickness and dashes | The rest of the kind of line, for files without layers |
| Filled shapes with no line round them | A kind of their own, not chosen at first: mostly lettering |

Everything with the same layer, colour, thickness and dashes is one **kind of line**. A pattern in
several sizes gives each size its own, so choosing one kind chooses one size. `fuail-cli import` numbers the
kinds and takes them as `--kinds`; the app lists them with a sample of each.

## Pages into one sheet

Neighbouring pages of a tiled pattern print the same strip. Fuáil finds the shapes and marks two pages
share and lays the pages so that they coincide, the best-supported pairs first; a pair that disagrees with
the pages already laid is dropped. A frame, ruler or logo in the same place on most pages, and on three
at least, is ignored, and
so are pages that join no other, such as instructions (the import names them).

Where the pages show nothing in common, they are put side by side, or the user sets them out: first page to
use, number of columns, across or down first, and the overlap in mm (`--pages`).

## Lines into pieces

1. A line that two pages both show counts once.
2. Lines whose ends are within 0.3 mm of each other are joined.
3. The closed shapes are sorted into outlines, stitch lines, holes and marks in the same way as an SVG's
   ([svg.hpp](../../fuail-core/include/fuail/core/svg.hpp)). When the dashed line inside an outline is not an
   even distance from it, it comes in as a marked area; choosing only one of the two kinds avoids that.
4. Shapes less than 10 mm across are marks, not pieces, and are left out. How many lines were left out
   is reported.

On a plotter roll the 100 mm test square is a closed shape like any other and comes in as a piece.

## What is not read

- Text and pictures. Piece names are not taken from the text, and a scanned pattern has to be added as a
  picture and traced.
- Files locked with a password or with print restrictions. These are refused.
- Streams packed with LZW, or damaged beyond unpacking. What else the file draws is imported, with a
  warning.
- Clipping. A shape drawn only partly inside its page is taken whole.

## Damaged and very large files

Objects are found by searching the file, so a missing or wrong index does no harm. A file with more than
2,000 pages, 400,000 line segments, 20,000,000 drawing operations, 1,000,000 objects, 4,000,000 values in its
objects, or 256 MB of packed and unpacked drawing is refused. Every use of a stream counts, and every step of
unpacking it.
