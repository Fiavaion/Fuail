# ADR 0007: Avatar and construction data in the project (schema 4)

- **Status:** accepted (2026-12-10)
- **Relates to:** D8, D10, D13, FR-AVA-01 to 07, FR-SEW-06, 07, 08, 10, FR-PAT-04, FR-SIM-05,
  ADR 0005, ADR 0006

## Context

M3 adds a shaped and posed avatar, imported avatars, arrangement points, layers, seam properties,
fold lines and elastic. Each has to survive pattern edits and remeshing (D8), undo (FR-PAT-11)
and the command registry (FR-APP-10).

## Decision

`project.json` becomes schema 4. Schemas 1 to 3 still load and save as schema 4.

On migration from 3, the body's frame moves to the floor (ADR 0006), so the y values that are
given in the body frame (each placement's `position_mm`, each pin's `world_mm`, each body tack's
`body_mm`) gain the height of the default body's lowest vertex below Spike C's origin.

**`scene.body`:**
- `{source: "default", parameters, measurements?, pose}`:
  - `parameters` maps each parameter name of the built-in body to its value. A name that is
    absent takes the default; an unknown name is an error.
  - `measurements` maps each measurement name (`docs/formats/measurements.md`) to the length the
    user entered, mm. These are the fit's targets, kept so the fit can be shown and rerun. The
    parameters are its result.
  - `pose` is `"a"`, `"t"` or `"relaxed"`.
- `{source: "mesh", file, scale, transform?}` for an imported avatar (FR-AVA-07):
  - `file` is a container member, read by its extension as OBJ, glTF (`.gltf`/`.glb`) or FBX.
  - `transform` is `{position_mm, rotation_deg, scale}`, the manual placement gizmo's result,
    applied after `scale` (rotation as in placements, extrinsic X, Y, Z).
  - A skinned import is used in its bind pose. Its skeleton is kept for M6.

**`scene.placements[]`** gain three optional keys:
- `arrangement`, the name of an arrangement point (FR-AVA-06). When it is set, `position_mm` and
  `rotation_deg` are offsets in that point's frame:
  - its origin is on the body surface, pushed out by the point's clearance;
  - +Z points out of the body along the surface normal;
  - +Y points up.

  The point's own wrap radius applies when `wrap_radius_mm` is absent. The frame follows body
  shape changes, so a placed piece moves with the body.
- `layer`, an integer 0 to 9, default 0 (FR-SEW-10). A higher layer starts and stays outside a
  lower one wherever they overlap (ADR 0008).
- `bend`, `{height_mm, radius_mm}` (FR-AVA-06), added 2026-12-12: after the wrap, the part of
  the piece above `height_mm` in its own frame turns back over a horizontal axis onto a cylinder
  of `radius_mm`, keeping lengths along y (formula: `docs/formats/project.md`). The lined jacket
  needed it. Its shell and lining fronts and backs started flat or wrapped round a vertical
  cylinder, stacked front to back, so the lining's shoulders lay between the shell's front and
  back shoulder edges, which started about 400 mm apart. The sewing pull, capped at 3 N, could not
  drag them through the lining against about 5 N of layer contact, and the shoulder seams stayed
  290 to 385 mm open. Tilting the pieces only traded shoulder gap for side-seam gap, or started
  them inside the chest. A bend lets each front and back start folded over the shoulder, shell
  outside lining: the jacket's shoulder seams now start about 180 mm apart. It is general: any
  piece that hangs over a ledge of the body can start that way.

**Seams** gain:
- `stiffness`, a multiplier 0.05 to 20, default 1 (FR-SEW-06). It multiplies the membrane
  stiffness of triangles and the bending of hinges that touch the seam line.
- `fold_angle_deg` (−180 to 180) and `fold_strength` (a multiplier 0.05 to 20, default 1),
  optional. They set the rest angle and the bending multiplier of the hinges across a welded
  seam. They are an error on a seam that is not welded, since only a welded seam has hinges
  across it.

**Internal paths** of kind `fold` gain `fold_angle_deg` and `fold_strength`, with the same
meaning, for the hinges along the path (FR-SEW-07). The mesher already conforms to internal
lines.

**`elastics[]`** (new, top level; FR-SEW-08) are
`{id, run, ratio, strength_n}`:
- `run` is a seam run (ADR 0003: a stretch of an outline, a hole or an internal path);
- `ratio`, 0.3 to 1, is the elastic's rest length as a share of the run's pattern length;
- `strength_n`, default 20, is its stiffness: the force in newtons at 100% stretch.

**Body presets** are `.fubody` files (FR-AVA-04, `docs/formats/body.md`):
`{schema: 1, name, parameters, measurements?, pose}`. They are the `scene.body` object of a
default body plus a name. A size chart is a CSV file:
- one row per size, with the size name in the first column;
- one column per measurement, the header naming the measurement and its unit
  (`waist (cm)`, `hip (in)`);
- importing it fits a body for each row and writes one `.fubody` per row.

**New commands**, each undoable and in the registry:
- `body.set_parameters`;
- `body.fit` (stores measurements and the fitted parameters as one step);
- `body.set_pose`;
- `body.import`;
- `body.set_transform`;
- `seam.set_properties`;
- `path.set_fold`;
- `elastic.add`, `elastic.delete`, `elastic.set`;
- `dart.set_width` (FR-PAT-04; it moves the leg nodes symmetrically about the dart's axis and
  keeps the apex).

`piece.place` gains the arrangement, layer, `bend_height_mm` and `bend_radius_mm` arguments
(the last two given together or not at all).

## Consequences

- An elastic or fold whose piece or path is deleted goes with it in the same command, like pins.
- Arrangement points exist only for the built-in body. An imported avatar uses absolute
  placements and the gizmo. `body.import` turns each arranged placement into the plain one that
  leaves the piece where it was, in the same undo step.
