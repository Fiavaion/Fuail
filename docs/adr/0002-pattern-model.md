# ADR 0002: Pattern model, identity, project file and undo

- **Status:** accepted (2026-12-07)
- **Relates to:** D8 (the pattern is the source of truth), D10 (millimetres), D13 (project file),
  D17 (strings), FR-PAT-01, FR-PAT-11, FR-APP-01, FR-APP-10, NFR-ENG-03, PRD §6.4

## Context

Every later milestone stores things against pattern geometry: seams, pins, painted maps,
interfacing regions and fit findings (D8). So the representation of a piece, and the way its
parts are named, decides what survives an edit. The project file is a public format
(NFR-ENG-03) that students hand in, so it must be stable and diffable. Undo must be unlimited
and exact (FR-PAT-11, M1 criterion A3), and FR-APP-10 asks for every action to be a named,
serialisable command.

## Decision

**Geometry.**
- Coordinates are millimetres in double precision, in one 2D layout space shared by all pieces.
  Moving a piece in the pattern window moves its geometry.
- A piece's outline is one closed loop of **nodes**. Each node has a position and describes the
  segment that starts at it and runs to the next node: either a straight line or a cubic Bézier
  with two absolute handle points.
- Holes and closed internal shapes are loops of the same kind; internal lines are open paths of
  the same kind. Outlines and holes are stored in a fixed winding: outlines anticlockwise, holes
  clockwise, with y pointing up.

**Identity.**
- Every piece, node, internal path, internal point, notch, dart and background layer has a
  random (version 4) UUID that never changes while the object exists.
- An outline **edge** is named by the UUID of its start node. Anything placed along an edge
  (a notch now; seams and pins later) records the edge and an **arc-length fraction** in [0, 1],
  not a Bézier parameter. So moving a node or changing a handle keeps it at the same relative
  place along the edge.
- Edits that split or merge edges update those references in the same command.

**Project file.**
- `project.json` is UTF-8 JSON, schema 1, with keys in sorted order and numbers in the shortest
  form that reads back exactly. So saving an unchanged project gives the same bytes, and a diff
  shows only what changed.
- The top level holds `schema`, `units` (always `"mm"`), `pieces` and `backgrounds`. The other
  keys of PRD §6.4 are added, with a schema bump, by the milestones that need them.
- Readers reject anything they do not understand, with a string-table key and details. They
  never throw, never crash and never half-load.
- The format is documented in `docs/formats/project.md`.

**Errors.** Core functions that can fail on user data return a message key from the string
tables (D17) and named values for its placeholders, never English text. The shell and the CLI
translate them.

**Commands and undo.**
- Every edit is a command: a name and a JSON object of arguments, run through one registry that
  also lists each command's argument schema (FR-APP-10).
- New objects get their UUIDs from the command's arguments. The caller supplies them, or the
  registry fills them in before running the command and stores the filled-in arguments. So redo
  and replay give the same UUIDs.
- Undo restores a snapshot: the history keeps, for each command, a copy of the project from
  before it. Restoring is exact by construction (criterion A3). Snapshots share every piece
  unchanged since the step before, so a step costs only the pieces it changed. Undo has no step
  limit; pieces imported from DXF can hold thousands of nodes, so if the changed-piece copies pass
  a memory budget (512 MiB by default) the oldest steps are forgotten, never the latest (amended
  at the M1 review). Raster backgrounds are kept by reference, outside the snapshots.

## Options considered

1. **Nodes with outgoing segments, UUIDs and arc-length references (chosen).** Close to how
   pattern CAD and SVG paths store outlines, and every later reference has a stable anchor.
2. **Segments as first-class objects with their own UUIDs.** One more identity per edge with
   no reader for it yet; splitting an edge still has to decide which half keeps the name.
3. **Inverse operations per command instead of snapshots.** Smaller history, but every command
   needs a hand-written inverse, and an inverse with a bug breaks exact undo silently. Revisit
   only if snapshots prove too slow for large projects; the command interface would not change.
4. **Indices instead of UUIDs.** Short, but an index changes when anything before it is inserted
   or removed, which is what D8 rules out.

## Consequences

- Symmetric pieces (FR-PAT-05) and later seams build on node and edge UUIDs.
- A command must leave the project valid or fail without changing it. The registry runs each
  command on a copy, validates the result, and only then commits it.
- Schema changes need a migration step in the reader (FR-APP-01).
