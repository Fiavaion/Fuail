# Import corpus

Files that the SVG and DXF importers are tested against (M1 criterion A1, FR-IMP-01, FR-IMP-02,
NFR-QUAL-06). Each `<name>.svg` or `<name>.dxf` has a sidecar `<name>.expect.json`:

```json
{"source": "...", "synthetic": false,
 "pieces": [{"width": 100, "height": 200, "perimeter": 600, "area": 20000, "name": "Rectangle",
             "holes": 0}]}
```

`width` and `height` are the piece's bounding box, `perimeter` the length of its outline (the
stitch line) and `area` the area it encloses, in millimetres and square millimetres. `name`,
`holes`, `internals` and `notches` are optional: the piece's name and how many holes, internal
lines and notches it has, given only where the file is known to hold them. The tests in
`tests/unit/svg_test.cpp` and `tests/unit/dxf_test.cpp` (through `tests/unit/corpus_check.hpp`)
import every file, which must have a sidecar, and match each expected piece to a different
imported piece: by name when the sidecar gives one, else by the nearest area. They fail when a
length is more than 0.5 mm out, the area more than 0.5 mm times the perimeter, or a count
differs. A missing corpus directory is a failure.

`"synthetic": true` marks a hand-written file that copies a program's layout. `false` marks a
file written by the program named in `source`.

## How the exported files were made

Every exported file comes from a test piece drafted for this project. The pieces are defined
once, as exact geometry in millimetres, in `sources/make_corpus.py`. That script writes the
drafting sources in `sources/` and the sidecars; the sidecar values are computed from the
geometry with mpmath at 40 digits (cubic lengths by numerical quadrature, cubic bounding boxes
from the roots of the derivative), never read back from Fuáil's importers.

| Piece | Geometry (mm) | Width × height, perimeter |
|---|---|---|
| Rectangle | 100 × 200 | 100 × 200, 600 |
| Triangle | right triangle, legs 120 and 90 | 120 × 90, 360 |
| Bodice | polygon (0,60) (70,0) (190,30) (200,180) (190,420) (140,420) (120,300) (100,420) (0,420): a bodice front with a waist dart | 200 × 420, 1359.740321 |
| Curve | (0,0)–(200,0)–(200,150), cubic Bézier (200,150) (150,230) (50,70) (0,150), back to (0,0) | 200 × 173.094011, 726.951954 |
| Circle | radius 75 | 150 × 150, 471.238898 |
| Hole | rectangle 200 × 150 with a 60 × 40 cut-out at (70,55) | 200 × 150, 700 |

Files rotated or scaled by an SVG transform have the transformed bounding box in their sidecar.
Names are given only for the SVG exports, where Seamly2D writes them as group ids; the DXF
exports do not carry them. `seamly2d_hole_cm_aama_2004.dxf` has no hole count (see below).

The programs, run on Windows 11 x64:

- **Inkscape 1.4.4** (dcaf3e7). Each `sources/inkscape_*.svg` is opened and saved by Inkscape's
  command line, as plain SVG (`--export-plain-svg`), as Inkscape SVG, or as plain SVG after
  Object to Path (`--actions=select-all:all;object-to-path`). The mode of each file is in its
  sidecar's `source`. The documents vary the unit (mm, cm, in, px at 96 per inch, a viewBox
  user unit of 0.5 mm), use layers, and move pieces with nested group transforms
  (translate, rotate, scale).
- **Seamly2D 2026.12.7.131**, the Windows release from
  github.com/FashionFreedom/Seamly2D (archive SHA-256 as published on the release). Each
  `sources/seamly2d_*.sm2d` is exported with
  `seamly2d -b export -d <folder> -f <format> --exportOnlyDetails <file.sm2d>`: format 19
  (DXF-AAMA R10), 20 (AAMA R11/12), 21 (AAMA R13), 22 (AAMA R14), 23 (AAMA 2000), 24 (AAMA 2004)
  or 0 (SVG). This build has no ASTM flavour: formats 28 to 36 are refused.
- **Valentina 0.7.53**, the free Windows 10 portable build from github.com/dismine/valentina
  (no checksum published). Each `sources/valentina_*.val` is exported with
  `valentina -b export -d <folder> -f <format> --exportOnlyDetails <file.val>`: format 16
  (DXF-AAMA) or 25 (DXF-ASTM). Valentina 1.x is distributed to subscribers only and was not used.

The pattern files are written in the 0.6 pattern format each program reads (Seamly2D 0.6.8,
Valentina 0.6.0); both programs convert them on load. Pieces have no seam allowance, except
`seamly2d_bodice_sa_mm_aama_r12.dxf` and `seamly2d_bodice_sa_mm.svg`, which have 10 mm: the
DXF has the cut line on layer 1 and the sew line on layer 14, the SVG draws both as separate
paths.

To regenerate, with the three programs installed:

```sh
python tests/corpus/sources/make_corpus.py          # sources and sidecars only
SEAMLY2D=<path to seamly2d.exe> VALENTINA=<path to valentina.exe> INKSCAPE=<path to inkscape.com> \
  python tests/corpus/sources/make_corpus.py export # also runs the programs
```

The export step works on copies of the sources (Valentina upgrades an old pattern file in
place) and removes from the output the temporary folder path and Inkscape's
`sodipodi:docname` and `inkscape:export-filename` attributes. The repository stores text with
LF line endings, so the DXF files' CRLF line ends become LF. Nothing else is changed.

## Known limits of the exported files

- `seamly2d_hole_cm_aama_2004.dxf`: Seamly2D does not write the internal cut-out path to the
  DXF, so this file holds the outline only. Valentina writes it on layer 11
  (`valentina_hole_mm_aama.dxf`).
- `valentina_circle_cm_aama.dxf` and `valentina_multi_inch_astm.dxf` are the least accurate
  files (0.18 mm): Valentina writes the circle as a polyline with fewer points than Seamly2D.

## Not included

- Valentina's SVG export (format 0). Valentina 0.7.53 writes the page `width` and `height` in mm
  from the page size in whole pixels at 96 per inch, but the `viewBox` in fractional pixels, so
  the two disagree by up to one pixel. For the three-piece test layout the height says
  220.398 mm for 833.591 px (220.554 mm at 96 per inch): a 0.07% scale error and 0.52 mm on a
  727 mm outline. The scale confirmation step (FR-IMP-01) is where a user corrects this.
- Illustrator, Affinity and CLO exports: those programs are commercial and were not available.
  The synthetic files copy their documented layout. `illustrator_px_switch.svg` is in the form
  Illustrator writes with "Preserve Illustrator Editing Capabilities" (px at 72 per inch, the
  drawing in a `switch` after a `foreignObject`, the `i:` namespace); its sidecar is computed by
  hand from the geometry in millimetres. `synthetic_pt_groups.svg` is a pt document with group
  transforms, not in any one program's form.

## Licence

`garmentcode/` keeps its own licence (above). The files in `tests/corpus/` written for this project (the drafting sources, the exported
files, the sidecars and `sources/make_corpus.py`) are dedicated to the public domain under
CC0 1.0 Universal (https://creativecommons.org/publicdomain/zero/1.0/). Inkscape, Seamly2D and
Valentina were used as tools only; none of their code or data is in this repository.

## garmentcode/

Four pattern files from GarmentCode (<https://github.com/maria-korosteleva/GarmentCode>), copied
unchanged under its MIT licence, `garmentcode/LICENSE`: a pencil dress, a hooded top, a jumpsuit
and a shirt (FR-IMP-06). `sources/measure_garmentcode.py` works out each `<name>.expect.json` from the
file without Fuáil: the measurements of the pieces as above, the number of darts, and for each
seam which ends of its two edges are sewn together, told from where the file places the panels
round the body. `clear` is false for the 17 seams of 94 whose placement does not say.

## pdf/

Nine PDFs (FR-IMP-04). Each `inkscape_<name>.pdf` is `sources/<name>.svg` exported by Inkscape 1.4.4, and its
sidecar is that SVG's. The `valentina_*.pdf` are drafts from `sources/` exported by Valentina 0.7.53, two as a
single sheet and two as 25 tiled A4 pages. Valentina draws them up to 0.13% small, or 0.07% large, so their
sidecars were measured in the PDFs with PyMuPDF rather than taken from the drafts: they test the reader,
not Valentina.

## photos/

`scan_50dpi.png` is made for this project: a "scan" at 50 dots per inch of a piece of paper
100 × 60 mm on a dark table (FR-IMP-05). The photos the digitiser is tested with are rendered by the
tests themselves (`tests/unit/synthetic_camera.hpp`).
