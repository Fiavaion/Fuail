# M1: pattern workspace, plan and acceptance criteria

Written 2026-12-07, before building (CLAUDE.md: acceptance criteria up front). The milestone's
scope and acceptance list are PRD §7 M1; this file adds numeric tolerances and the checks that
prove each criterion, and splits the work into slices. Where this file and the PRD disagree,
the PRD wins.

**Deliver (PRD §7):**
- the pattern model and 2D tools: FR-PAT-01 to 08, 11 and 12;
- import: FR-IMP-01 (SVG), 02 (DXF-AAMA) and 07 (background layer);
- meshing only: FR-SIM-01;
- the project file and the CLI: FR-APP-01 and 09;
- SVG pattern export: FR-EXP-05.

The command registry (FR-APP-10) comes in now too, because undo is built on it.

The product owner decided on 2026-12-07 that M1 starts while M0 stays open for the items only
the owner or other hardware can close (D5 after T1 timings, the §5.1 numbers, the Mac timings,
the Irish review).

## Acceptance criteria and how each is checked

| # | Criterion (PRD §7 M1) | Check |
|---|---|---|
| A1 | Import corpus: at least 10 SVGs and at least 10 DXF-AAMA files from at least 3 exporters, dimensional error 0.5 mm or less | `tests/corpus/` holds each file with a sidecar of known measurements (edge lengths, distances between named points, piece areas). A CTest test imports every file and compares. Error = the largest absolute difference over a file's measurements, in mm |
| A2 | Draw a bodice front from scratch with a dart, notches, grainline and seam allowance using only the 2D tools; save, reload, identical | Done in the app by hand (keyboard and mouse, screenshots kept), and as a CTest replay of the same command sequence: save, reload, then compare `project.json` byte for byte |
| A3 | 200 mixed edit operations then 200 undos returns a byte-identical `project.json` | A seeded random sequence of 200 commands drawn from every registered edit command; serialise before and after. Also: 200 redos return the edited file byte for byte |
| A4 | Meshing: at least 99% of triangles have a minimum angle of 25° or more; sewn edge pairs get matching vertex counts; NFR-PERF-04 met | A test over the corpus pieces and a 20-piece garment at 3, 10 and 30 mm particle distance: angle statistics, vertex counts on edge pairs given to the mesher, Release wall time for the 20-piece garment at 10 mm under 1 s on the development laptop (T1 later) |
| A5 | Fuzzed SVG and DXF inputs (10,000 cases each) cause no crash | A seeded mutation fuzzer in CTest (byte flips, truncation, splices, number replacement) over the corpus files, 10,000 cases per parser, run under AddressSanitizer on at least one CI platform where available. The `.fuail` and `project.json` readers get the same treatment: they are inputs too |
| A6 | Every criterion passes on Windows and macOS (D19) | CI on both from the same commit |

Known gap, stated now: A1 names Illustrator, Affinity and CLO exports. Those programs are
commercial and not on this machine. The corpus is made from Inkscape, Seamly2D and Valentina
exports of pieces drafted for this project, plus hand-written files that copy the documented
quirks of Illustrator and Affinity output. Every hand-written file is labelled as such. A1 stays
open for real files from those programs (and for the department's files, PRD Q3).

## Slices

Each slice is one branch and one pull request, merged when Windows and macOS CI pass and a
fresh-context review has passed (owner decision 2026-12-07).

| # | Slice | Requirements |
|---|---|---|
| 1 | Pattern model and `project.json` schema 1, documented in `docs/formats/project.md` | FR-PAT-01, 03, 08, NFR-ENG-03 |
| 2 | Command registry, undo and redo, and the pattern edit commands | FR-APP-10, FR-PAT-02, 11 |
| 3 | `.fuail` container (zip) and the CLI: open, save, info, list commands, run a command | FR-APP-01, 09, D13 |
| 4 | SVG import with the scale confirmation, and SVG export | FR-IMP-01, FR-EXP-05 (SVG) |
| 5 | DXF-AAMA import | FR-IMP-02 |
| 6 | Geometry: seam allowance outlines, darts, symmetry and unfolding, measuring, snapping | FR-PAT-04 to 07, 12 |
| 7 | Mesher | FR-SIM-01 |
| 8 | 2D pattern window in the app, background layer | FR-PAT-02 to 12 (UI), FR-IMP-07 |
| 9 | Corpus and fuzzing | A1, A5 |
| 10 | Gate: every criterion above, both platforms | A1 to A6 |

Slices 4 to 7 depend only on slices 1 and 2 and touch disjoint files, so they can run in
parallel.

## Decisions made for this milestone

- **ADR 0002** (`docs/adr/0002-pattern-model.md`): pattern geometry, identity and the shape of
  `project.json`; undo by snapshots.
- **Dependencies**, each on the D14 allowlist and recorded in `THIRD_PARTY.md` when it lands:
  - CDT (MPL-2.0, unmodified) for constrained Delaunay triangulation, already audited in Spike D;
  - pugixml (MIT) for SVG's XML. nanosvg (audited in Spike D) is not used: it flattens groups
    and layers and parses in single precision;
  - miniz (MIT) for the zip container.
  DXF is a plain text format and gets its own reader.

**A1, closed 2026-12-08:** the product owner accepted the DXF corpus with two real exporters
(Seamly2D and Valentina) instead of three. Real files from a third exporter, Illustrator and
Affinity are added when they become available.
