# ADR 0005: Simulation data in the project (schema 3)

- **Status:** accepted (2026-12-08)
- **Relates to:** D8, D10, D13, FR-SEW-05, 09, FR-SIM-02, 03, 06, 08, 11, PRD §6.4, ADR 0003,
  ADR 0004

## Context

Draping needs things the pattern does not have: where each piece starts round the body, what
body it drapes on, which seams are welded, pins and tacks, and the simulation settings. They go
into `project.json` (D13), so they must survive pattern edits and remeshing (D8).

## Decision

`project.json` becomes schema 3. Schema 1 and 2 files still load and save as schema 3. Every new
object has a UUID.

- **Seams** gain `welded` (boolean, default `false`; FR-SEW-05).
- **`pins[]`** (FR-SEW-09): `{id, at, world_mm?}`. A pin holds a cloth point to the world: at
  `world_mm` (x, y, z) when given, otherwise where the point starts.
- **`tacks[]`** (FR-SEW-09): `{id, a, b}`. `a` is a cloth point; `b` is a cloth point, or a body
  point `{body_mm: [x, y, z]}` given in the body's own frame.
- A **cloth point** is `{piece, point_mm: [u, v]}`, a pattern-space point inside the piece
  (D8). It is never a mesh vertex.
- **`scene`**:
  - `placements[]`: `{piece, position_mm, rotation_deg, wrap_radius_mm?}`, one per piece at most.
    It applies in the piece's own frame: pattern space less the centre of the bounding box of the
    piece's outline, mapped to 3D as (x, y, 0) with the right side (outer face) facing +Z, so
    moving a piece in the 2D layout does not move it in 3D. When `wrap_radius_mm` R is set, the
    piece is first bent round a vertical cylinder (axis parallel to +Y): x' = R sin(x / R),
    z' = R cos(x / R) − R, so the centre stays at the origin and the sides curve back towards −Z,
    round a body behind the piece. It is then rotated by `rotation_deg` as extrinsic rotations
    about the world X, then Y, then Z axes (Rz · Ry · Rx), and translated by `position_mm`. A piece
    with no placement starts flat at the origin, in front of the body. One core function,
    `pattern::place_point`, implements this for the solver build and the app (amended
    2026-12-08).
  - `body`: `{source: "default"}` for the built-in body in its rest pose, or
    `{source: "mesh", file: "<member>"}` for an OBJ held in the `.fuail` container (FR-SIM-03,
    static), with `scale` (to metres, default 0.001 for mm files).
  - `simulation`: `{quality: "draft" | "normal" | "fine", solver: "auto" | "cpu", overrides}`.
    `overrides` may set `particle_distance_mm`, `substeps`, `iterations`, `gravity_m_s2`,
    `air_damping` and `global_damping` (FR-SIM-02). A key that is absent takes the preset's value.
    `global_damping` is mass-proportional, in 1/s (0 to 100); `air_damping` is a dimensionless
    multiplier on each fabric's air drag (0 to 10; the presets use 1).
  - `frozen[]`: UUIDs of pieces held still (FR-SIM-06).
- World axes match the avatar runtime: +Y up, +Z the body's front, +X the body's left. Units are
  millimetres and degrees in the file (D10).
- A pin, tack or placement whose piece is deleted goes with it, in the same undoable command.
- New commands, each undoable and in the registry (FR-APP-10): `seam.set_welded`, `pin.add`,
  `pin.delete`, `tack.add`, `tack.delete`, `piece.place`, `piece.freeze`, `scene.set_body`,
  `scene.set_simulation`.

## Consequences

- Grabbing cloth in a running simulation (FR-SIM-06) is not project data and is not undoable. A
  pin made by the pin tool is project data.
- Arrangement points (FR-AVA-06, M3) will set placements. They need no new schema, since the
  result is a placement.
