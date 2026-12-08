# M2 prep: sewing, fabrics and OBJ export

Written 2026-12-08, before building (CLAUDE.md: acceptance criteria up front). The product owner
decided on 2026-12-08 to accept M1 with two DXF exporters and to start the parts of M2 that do
not depend on the solver decision (D5, which waits for T1 timings). The PRD's M2 scope and
acceptance list (§7) still govern; this file covers the subset built now, with numeric
tolerances. Where this file and the PRD disagree, the PRD wins.

**Deliver:**
- sewing: FR-SEW-01 to 04 (data, commands, measurement, twisted-seam check, 2D window);
- meshing matched along seams: the rest of FR-SIM-01 ("matched along sewn edges");
- fabrics: FR-FAB-01, 02, 06, and FR-FAB-03 for the first six presets (calico, poplin, denim,
  wool suiting, satin, cotton jersey);
- OBJ export: FR-EXP-01, from the flat pattern layout until the solver supplies draped positions.

**Not now:** the solvers, FR-SEW-05 welding in the solver, FR-SEW-09 pins, body collision, the
lit 3D viewport. They follow the D5 decision.

Design: ADR 0003. Formats: `docs/formats/project.md` (schema 2) and `docs/formats/fabric.md`.

## Acceptance criteria and how each is checked

| # | Criterion | Check |
|---|---|---|
| P1 | `project.json` schema 2 holds seams, fabrics and assignments; schema 1 files load and save as schema 2; round trip byte-identical; the reader rejects bad seams, fabrics and assignments with a string-table key | Unit tests; the project fuzz test (10,000 cases) runs on a sample that includes seams and fabrics |
| P2 | Seam commands: segment sewing (whole edge to whole edge), free sewing (sub-ranges of outline, hole or internal line), 1:N and M:N, reverse, delete; each undoable | Unit tests; the M1 A3 random sequence (200 commands, 200 undos, 200 redos, byte-identical) draws from the seam and fabric commands too |
| P3 | Edits keep seams on their stretch: after splitting a sewn segment, run ends stay within 1e-6 mm of where they were; after merging, within 0.5 mm and on the merged curve; deleting a piece, hole or line removes its runs and any seam left with an empty side | Unit tests over node insert, node delete, piece, hole and internal-line delete, and symmetric partners |
| P4 | Measurement: each seam's sewn length per side (darts excluded) and mismatch in mm, within 0.01 mm of the analytic value; twisted seams reported correctly | A table of cases: straight, curved, across a dart, 1:N, wrapped past node 0, holes, internal lines, both directions |
| P5 | Mesh matching: both sides of every seam get the same number of vertices, with a vertex at every run end of both sides, paired one to one in sewing order; the M1 mesh quality (99% of triangles at 25° or more) and NFR-PERF-04 (20 pieces at 10 mm in under 1 s) still hold | Mesh tests over a sewn T-shirt-like garment and the corpus, at 3, 10 and 30 mm; a gathered seam of 300 mm sewn to 150 mm |
| P6 | Fabrics: the six presets carry the PRD §4.5.1 values, tagged provisional; `.fufab` round-trips byte-identical; a library folder lists its valid `.fufab` files and reports invalid ones without failing; fabric commands add, edit, delete and assign, each undoable; unassigned pieces use calico | Unit tests; CLI test |
| P7 | Fabric editor (FR-FAB-01): every parameter with its unit, range and a plain-language tooltip in `en` and `ga`; provenance shown; edits are commands (undo works); keyboard only; 100% and 200% scale | App test driving the panel; screenshots looked at |
| P8 | Sewing in the 2D window (FR-SEW-04): create segment and free seams by mouse and by keyboard; seam lines drawn between the paired stretches; mismatch shown in mm; twisted seams marked by shape or text, not colour alone (NFR-UX-03); reverse and delete | App test; screenshots looked at |
| P9 | OBJ export (FR-EXP-01): welded or unwelded at seams, thin or thick (offset by the fabric's thickness), UVs from the pattern layout in a 0–1 atlas with the real scale recorded, units mm, cm or m | Unit tests (vertex counts, no duplicate vertices along welded seams, closed shell when thick); opened in Blender: a 100 mm square exported in metres measures 0.1 m and its UVs match the layout |
| P10 | Every criterion passes on Windows and macOS (D19) | CI on both from the same commit |

## Slices

| # | Slice | Requirements |
|---|---|---|
| 1 | Foundation: seam and fabric types, schema 2, validation, `.fufab`, ADR 0003, formats | P1 |
| 2 | Sewing core: commands, re-anchoring, measurement, twisted seams, mesh spans and vertex pairs, CLI | P2 to P5 |
| 3 | Fabric core: presets, library folder, commands, CLI | P6 |
| 4 | App: sewing tool and fabric editor | P7, P8 |
| 5 | OBJ export | P9 |
| 6 | Review and gate | P10 |

Slices 2 and 3 depend only on slice 1 and run in parallel; slices 4 and 5 follow them, also
in parallel. Each merges when Windows and macOS CI pass and a fresh-context review has passed
(owner decision 2026-12-07).

## Provisional fabric values

PRD §4.5.1 gives weight, thickness and bending. The rest start from class defaults, to be set
against the hang test once the solver exists, and every preset stays `provisional` until
measured with the FR-FAB-04 wizard:

| Class | Fabrics | Stretch warp / weft N/m | Shear N/m | Strain limit % |
|---|---|---|---|---|
| Firm woven | calico, poplin, denim | 5000 / 4000 | 60 | 10 |
| Slight-give woven | wool suiting | 2500 / 2000 | 40 | 15 |
| Firm on grain, mobile on the bias | satin | 4000 / 3500 | 15 | 10 |
| Knit | cotton jersey | 600 / 150 | 20 | 60 |

Shared starting values: compression ratio 0.1, bend stiffening 0, damping 0.1, air drag 0.02;
friction against body and cloth 0.4 and 0.3 (satin 0.2 and 0.15). Shear starts from typical
Kawabata shear rigidity, about 0.5 to 2 gf/(cm·degree), which is 28 to 110 N/m.
