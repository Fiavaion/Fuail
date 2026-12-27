# ADR 0003: Seams and fabrics in the project

- **Status:** accepted (2026-12-08)
- **Relates to:** D6, D7 (fabric parameters in physical units), D8 (the pattern is the source of
  truth), D10, D13, FR-SEW-01 to 04, FR-SIM-01, FR-FAB-01 to 03 and 06, ADR 0002, PRD §6.4

## Context

M2 sews pieces together and gives them fabrics. Both go into `project.json`, a public format
(NFR-ENG-03), so the representation must survive pattern edits (D8) and stay stable. The
mesher must put matching vertices on the two sides of every seam so that sewing and welding
(FR-SEW-05) pair vertex to vertex. Fabrics are measured by students and shared between machines
(FR-FAB-06).

## Decision

**Seams.**
- A seam has two sides, `a` and `b`. Each side is a list of **runs**, sewn one after the other.
  One run on each side is segment or free sewing (FR-SEW-01, 02); more runs on a side give 1:N
  and M:N sewing (FR-SEW-03).
- A run is a stretch of one track of one piece: the outline, a hole, or an internal path. It is
  given by two **edge points**, `from` and `to`, each an edge (the UUID of the node that starts
  the segment, as in ADR 0002) and an arc-length fraction. The run covers the track from `from` to
  `to` in the track's own direction. `from.fraction` is in [0, 1) and `to.fraction` in (0, 1],
  so on a closed loop `to` at the same place as `from` means the whole loop, and no run has zero
  length. A run's `reversed` flag sews it from `to` back to `from`.
- The two sides are matched by arc length along their runs in order. Unequal lengths gather or
  ease the longer side (FR-SEW-03); the mismatch is side a's sewn length minus side b's, in mm.
- **Darts are closed before sewing.** A run that spans a dart skips both dart legs: they are
  sewn to each other by the dart itself, and the seam length excludes them, as a pattern cutter
  measures a waist seam. A run may not end on a dart leg or touch the fold edge (a fold is not a
  cut edge). No two runs of one seam may overlap; runs of different seams may (layers).
- **Twisted seams.** Pieces are laid out face up with outlines anticlockwise and holes
  clockwise, so the cloth is on the left of a track's direction. Two paired stretches of outline
  or hole join properly when the cloth is on opposite sides of their sewing directions, as the
  two faces of an edge in a consistently oriented surface. When the cloth is on the same side,
  the seam is twisted: it would join the outside of one piece to the inside of the other. This
  is reported, not refused, and "reverse seam direction" (FR-SEW-04) fixes it. Internal lines
  have cloth on both sides and are never twisted. Nor is a seam between pieces on different
  layers (FR-SEW-10): with the cloth on the same side it lays one piece over the other, as a
  lining or a facing on its shell.
- **Edits keep seams on their stretch.** Runs are stored against pattern geometry, never mesh
  vertices (D8). After every command, a run whose end lies on a segment that was split or merged
  is re-anchored on the same place of the curve; a run whose piece, hole or path was deleted is
  removed, and a seam left with an empty side is removed. Notches keep their own exact remapping
  inside the split and merge commands (ADR 0002), because they belong to a piece and are mirrored
  with it.
- **Meshing.** For each seam the mesher gets one segment count for the whole seam, from the
  two sides' lengths (the M1 `match_counts` rule), and a vertex at every run end of both sides
  mapped onto the other side. So both sides get the same vertex sequence, paired one to one in
  sewing order.

**Fabrics.**
- A fabric is the D6 parameter set in the units of PRD §4.5, with unit-suffixed keys
  (`density_g_m2`, `bending_warp_un_m`, ...) so a file reads unambiguously without the
  documentation, plus a name and a provenance tag: `provisional`, or `measured` with a date and a
  swatch reference (FR-FAB-03; since ADR 0010, one tag per value). Ranges are fixed in
  `docs/formats/fabric.md`.
- A fabric file (`.fufab`, schema 1) holds one fabric. A project carries **copies** of its
  fabrics, each with a UUID, so it opens the same on a machine without the shared library.
- `assignments` maps a piece UUID to a fabric UUID (FR-FAB-02). A piece without an assignment
  is cut from the **default fabric, the calico preset**: the toile cloth, and so what an
  unassigned piece most likely is. New pieces need no fabric decision.
- Appearance (FR-FAB-07, M4) and photo provenance (FR-AI-01, M5) arrive with a schema bump.

**Project file.** Schema 2 adds the top-level keys `seams`, `fabrics` and `assignments`, all
required. Schema 1 files read as projects with none, and save as schema 2.

## Options considered

1. **Runs between edge points on any track (chosen).** One representation covers segment and
   free sewing, 1:N and M:N, internal lines and holes, and reuses ADR 0002's edge naming.
2. **Seams as pairs of whole edges.** Simple, but free sewing and gathering onto part of an edge
   need sub-ranges anyway, and 1:N needs lists; it would be replaced within a milestone.
3. **Darts as ordinary seams stored in the file.** Explicit, but every dart edit would have to
   keep a second record in step, and a user could unsew half a dart. The dart record already
   says the legs are sewn.
4. **Fabrics by reference to library files.** Smaller projects, but a project handed in would
   change or break when the library changed, against D13's goal of a self-contained file.
5. **Each piece holds its fabric UUID.** Workable, but PRD §6.4 names `assignments`, and keeping
   assignments outside pieces means a fabric change does not alter piece snapshots in the undo
   history.

## Consequences

- Commands that split, merge or delete nodes, holes, paths or pieces must leave seams valid; the
  registry's post-command step does it for every command at once.
- The mesher's forced edge counts (M1) are replaced by per-seam spans.
- A project with no fabrics simulates in calico, and the fabric editor shows that default.
