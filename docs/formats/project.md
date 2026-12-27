# Project file (`project.json`), schema 6

A Fuáil project's pattern, seams, fabrics, construction and drape set-up (PRD D13, §6.4; ADRs
0002, 0003, 0005, 0007 and 0009). In a saved project it sits
inside the `.fuail` zip container beside the images it refers to. Read and written by
`fuail::pattern::to_json` and `from_json` (`fuail-core/include/fuail/core/project_json.hpp`).

## Conventions

- UTF-8 JSON. Writers sort object keys, indent by two spaces, write numbers in the shortest
  form that reads back exactly, and end the file with a newline. So an unchanged project
  saves to the same bytes.
- **Lengths are millimetres** (D10) in one 2D layout space shared by all pieces, with y up.
- A point is a two-element array `[x, y]`. A 3D point or angle triple is `[x, y, z]`, in the
  world axes of the avatar runtime: +Y up, +Z the body's front, +X the body's left.
- Identifiers are UUIDs (version 4) in the 8-4-4-4-12 form, written in lower case; readers also accept upper case, and ids compare by value. Each is unique in the
  file and never changes while its object exists.
- Readers reject:
  - unknown keys and missing keys;
  - values of the wrong type, and numbers that are not finite;
  - broken references;
  - geometry that breaks the rules below.
  They never load part of a file.

## Top level

| Key | Type | Notes |
|---|---|---|
| `schema` | integer | `6` |
| `units` | string | always `"mm"` |
| `pieces` | array of piece | |
| `backgrounds` | array of background | raster layers for tracing (FR-IMP-07) |
| `seams` | array of seam | FR-SEW-01 to 03 |
| `fabrics` | array of fabric | the project's own copies of its fabrics (FR-FAB-02) |
| `assignments` | object | piece UUID → fabric UUID. A piece with no entry is cut from the default fabric, the calico preset |
| `pins` | array of pin | FR-SEW-09 |
| `tacks` | array of tack | FR-SEW-09 |
| `elastics` | array of elastic | FR-SEW-08 |
| `maps` | array of map | painted properties, FR-PNT-03 |
| `interfacing` | array of interfacing | FR-PNT-05 |
| `prints` | array of prints | FR-VIS-02 |
| `scene` | scene | where pieces start, the body, the simulation settings and frozen pieces |
| `motion` | motion | what the body walks in, FR-MOT-01 to 07 |

PRD §6.4 lists further top-level keys (`export_presets`). The milestones that need
them add them, with a schema bump and a migration in the reader.

Older schemas still load, and save as schema 6:

- **Schema 5** (ADR 0009) had no `motion`. It reads with no recordings or steps, a fade of 0.4 s and 30
  frames a second.
- **Schema 4** (ADR 0007) had no `maps` or `interfacing`, and its fabrics one `provenance` each in
  place of `measured` (see [fabric.md](fabric.md)). It reads with neither maps nor interfacing.
- **Schema 3** (ADR 0005) also had no `elastics`, no seam `stiffness` or fold, no fold angle or
  strength on fold lines, no placement `arrangement`, `layer` or `bend`, and a `default` body
  with no other keys and a `mesh` body with no `transform`. It reads with no elastics, seams of
  stiffness 1 without a fold, fold lines without an angle or strength, every placement on layer 0
  with no arrangement point or bend, the built-in body at its default parameters with no measurements in the A
  pose, and an imported body untransformed. Schema 4 also moves the built-in body's origin to the
  floor (ADR 0006), so when the body is `default` every y given in the body's frame gains
  818.36 mm, the depth of the default body's lowest point below the old origin: each placement's
  `position_mm`, each pin's `world_mm` and each tack's `body_mm`. A `mesh` body keeps its own
  frame and nothing moves.
- **Schema 2** (ADR 0003) had no `pins`, `tacks` or `scene`, and its seams no `welded`. It reads
  as a project with no pins or tacks, seams not welded, and the default scene: no placements, the
  built-in body, `normal` quality, `auto` solver, no overrides, nothing frozen.
- **Schema 1** (M1) had only `schema`, `units`, `pieces` and `backgrounds`. It reads as schema 2
  does, and with no seams, fabrics or assignments.

Each schema accepts only its own keys: a schema 2 file with `pins`, a schema 3 seam with
`stiffness`, or a later seam without `welded`, is refused.

## Node

A point on an outline, hole or internal path, and the segment that starts at it. On a closed
loop the last node's segment returns to the first.

| Key | Type | Notes |
|---|---|---|
| `id` | UUID | |
| `p` | point | the node's position |
| `segment` | `"line"` or `"cubic"` | the segment from this node to the next |
| `h1`, `h2` | point | present exactly when `segment` is `"cubic"`: the control points after this node and before the next |
| `seam_allowance` | number | **outline nodes only, always present**: allowance of the segment from this node, 0 to 100 mm (FR-PAT-06) |

An outline **edge** is named by the UUID of the node it starts at. Positions along an edge
are arc-length fractions in [0, 1], not Bézier parameters.

## Piece

| Key | Type | Notes |
|---|---|---|
| `id` | UUID | |
| `name` | string | |
| `quantity` | integer | pieces to cut, 1 to 1000 |
| `outline` | array of node | the stitch line: closed, **anticlockwise**, at least 2 nodes, area above 10⁻⁶ mm² |
| `holes` | array of `{id, nodes}` | closed, **clockwise**, at least 2 nodes, non-zero area |
| `internals` | array of `{id, kind, closed, nodes, fold_angle_deg?, fold_strength?}` | internal lines and shapes (FR-PAT-03). `kind` is `mark`, `fold`, `pleat`, `placement` or `region`. A path is `closed` exactly when its kind is `region`. At least 2 nodes. Only a `fold` path may have `fold_angle_deg` (−180 to 180), the rest angle of the hinges along it (above 0 the cloth turns towards its wrong side, as a pressed hem does; the right side faces the viewer as the pattern is drawn), and `fold_strength` (0.05 to 20), a multiplier on their bending (FR-SEW-07); each is optional |
| `points` | array of `{id, kind, p}` | internal points; `kind` is `drill` or `mark` |
| `notches` | array of `{id, edge, fraction, kind}` | `edge`: an outline node UUID; `fraction` in [0, 1]; `kind` is `slit` or `v` |
| `darts` | array of `{id, leg_a, apex, leg_b}` | three consecutive outline nodes in outline order (FR-PAT-04) |
| `grainline` | `{start, end}`, optional | the warp direction, from start to end; the two points differ (FR-PAT-08) |
| `fold_edge` | UUID, optional | a straight outline edge cut on the fold |
| `symmetry` | `{partner, axis}`, optional | a linked symmetric pair (FR-PAT-05): `partner` is the other piece's UUID, `axis` the mirror line as two distinct points. The partner names this piece back with the same axis. The partner is the mirror image of this piece, and every UUID in it is this piece's UUID XOR-ed with one mask (the two pieces' ids XOR-ed together, version and variant bits zero), so a node and its mirror can be found from each other. An edit to either piece rebuilds the other |

## Background

| Key | Type | Notes |
|---|---|---|
| `id` | UUID | |
| `image` | string | the image's path inside the container |
| `origin` | point | where the image's bottom-left corner sits |
| `mm_per_pixel` | number | greater than 0 |
| `rotation_degrees` | number | anticlockwise about `origin` |
| `opacity` | number | 0 to 1 |
| `locked` | boolean | locked layers cannot be selected or moved |
| `visible` | boolean | |

## Seam

Two sides sewn together (ADR 0003). Each side is a list of runs, sewn one after the other; the
two sides are matched by arc length, so unequal lengths gather or ease (FR-SEW-03).

| Key | Type | Notes |
|---|---|---|
| `id` | UUID | |
| `a`, `b` | array of run | at least one run each |
| `welded` | boolean | the seam keeps bending continuous across it while draping (FR-SEW-05) |
| `stiffness` | number, optional | 0.05 to 20, default 1: multiplies the membrane stiffness of the triangles and the bending of the hinges that touch the seam line (FR-SEW-06) |
| `fold_angle_deg` | number, optional | welded seams only: −180 to 180, the rest angle of the hinges across the seam, 0 being side `b` continuing side `a`'s plane; above 0 the cloth turns towards side `a`'s wrong side |
| `fold_strength` | number, optional | welded seams only: 0.05 to 20, a multiplier on the bending of the hinges across the seam |

A **run** is a stretch of one track of one piece: its outline, a hole or an internal path.

| Key | Type | Notes |
|---|---|---|
| `piece` | UUID | |
| `from` | edge point | where the stretch starts; `fraction` in [0, 1) |
| `to` | edge point | where it ends; `fraction` in (0, 1] |
| `reversed` | boolean | sew the stretch from `to` back to `from` |

An **edge point** is `{edge, fraction}`: the UUID of the node that starts a segment, and an
arc-length fraction along that segment. Both ends of a run lie on the same track.

- The run covers the track from `from` to `to` in the track's direction (outlines
  anticlockwise, holes clockwise, internal paths from first node to last). On a closed track it
  may pass node 0, and a `to` at the same place as `from` covers the whole loop. On an open path
  `to` comes after `from`.
- Dart legs inside a run are not sewn: the dart is closed first, and the run's length excludes
  them. A run does not end on a dart leg and does not cover any part of the piece's
  `fold_edge`.
- Each run sews at least 0.01 mm. No two runs of one seam overlap (they may touch); runs of
  different seams may, and the cloth of both is then sewn there (ADR 0014).

## Elastic

A stretch of cloth held shorter than it was cut (FR-SEW-08, ADR 0007).

| Key | Type | Notes |
|---|---|---|
| `id` | UUID | |
| `run` | run | the stretch, by the seam-run rules above: on an outline, a hole or an internal path; `reversed` has no effect |
| `ratio` | number | 0.3 to 1: the elastic's rest length as a share of the run's pattern length |
| `strength_n` | number, optional | above 0, at most 1000, default 20: the force in newtons at 100% stretch |

## Map

One painted property of one piece (FR-PNT-01 to 03, ADR 0009). At most one per piece and channel;
where there is none the property is 1×.

| Key | Type | Notes |
|---|---|---|
| `piece` | UUID | |
| `channel` | string | `stretch_warp`, `stretch_weft`, `shear`, `bending_warp`, `bending_weft`, `density`, `thickness`, `friction`, `damping`, `shrink` or `pin_weight` |
| `image` | string | the container entry with the values, always `maps/<piece>-<channel>.png` |
| `origin` | point | the grid's corner, in pattern space |
| `rotation_degrees` | number | -360 to 360: the grid's x axis, anticlockwise from the page's |
| `mirrored` | boolean | the grid's y axis is its x axis turned 90° clockwise, not anticlockwise |
| `mm_per_texel` | number | 0.1 to 1000; new maps use 2 |

The image is a 16-bit greyscale PNG without interlacing, 1 to 8192 texels a side. Its **bottom**
left texel lies at the origin, so an unturned map looks as the piece does on the page. A value `v`
of 1 to 65535 is the multiplier `20^((v - 32768) / 32767)`: 0.05× to 20×, and 32768 is 1×. The
exponent is interpolated between texel centres.

## Print

Where a piece's fabric print lies on it (FR-VIS-02, ADR 0011). The print starts at the start of the
piece's grainline (without one, at the middle of its outline's bounding box) and runs with the
grain. At most one per piece; a piece without one has the print as it starts.

| Key | Type | Notes |
|---|---|---|
| `piece` | UUID | |
| `offset_mm` | `[x, y]` | across the grain and along it |
| `rotation_degrees` | number | anticlockwise, seen on the right side |
| `scale` | number | 0.01 to 100, times the fabric's `print_width_mm` |

## Interfacing

A second layer on a whole piece or one of its regions (FR-PNT-05, ADR 0009). It holds copies of
its preset's values.

| Key | Type | Notes |
|---|---|---|
| `id` | UUID | |
| `piece` | UUID | |
| `region` | UUID, optional | an internal path of the piece of kind `region`; absent, the whole piece |
| `name` | string | not empty |
| `stretch_warp`, `stretch_weft`, `shear`, `bending_warp`, `bending_weft` | number | 1 to 1000: multipliers on the cloth's stiffness |
| `added_g_m2` | number | 0 to 2000 |
| `added_mm` | number | 0 to 10: added thickness |

## Fabric

The keys of a `.fufab` file except `schema` (see [fabric.md](fabric.md)), plus:

| Key | Type | Notes |
|---|---|---|
| `id` | UUID | the UUID `assignments` refers to |

## Cloth point

A place on the cloth (ADR 0005, D8): a pattern-space point of a piece, never a mesh vertex.

| Key | Type | Notes |
|---|---|---|
| `piece` | UUID | |
| `point_mm` | point | inside the piece's outline and outside its holes, or within 0.01 mm of the outline or a hole |

## Pin

Holds a cloth point to the world (FR-SEW-09).

| Key | Type | Notes |
|---|---|---|
| `id` | UUID | |
| `at` | cloth point | |
| `world_mm` | 3D point, optional | where the point is held; absent, it is held where it starts |

## Tack

Joins a cloth point to another, or to the body (FR-SEW-09).

| Key | Type | Notes |
|---|---|---|
| `id` | UUID | |
| `a` | cloth point | |
| `b` | cloth point, or `{body_mm}` | a body point is a 3D point in the body's own frame, mm |

## Scene

| Key | Type | Notes |
|---|---|---|
| `placements` | array of placement | at most one per piece. A piece with no placement starts flat at the origin, in front of the body |
| `body` | body | |
| `simulation` | simulation | |
| `frozen` | array of UUID | pieces held still while draping (FR-SIM-06); each piece at most once |

A **placement** says where a piece starts in 3D, in the piece's own frame, so moving a piece in
the 2D layout does not move it in 3D. `place_point` (`fuail-core/include/fuail/core/geometry.hpp`)
is the one implementation:

1. **Local frame.** A pattern point less the centre of the bounding box of the piece's outline
   (of the curves, not their handles) is (x, y), placed at (x, y, 0): the right side (outer face)
   of the cloth faces +Z.
2. **Wrap.** With `wrap_radius_mm` R, the point moves onto a vertical cylinder (axis parallel to
   +Y): x' = R sin(x / R), z' = R cos(x / R) − R, y unchanged. The centre stays at the origin and
   the sides curve back towards −Z, round a body behind the piece; lengths along x are kept.
3. **Bend.** With `bend` {h, R}, the part of the piece above local height h turns back over a
   horizontal axis (parallel to x) onto a cylinder of radius R: for y > h, with s = y − h,
   y' = h + R sin(s / R) and z' = z − R (1 − cos(s / R)), x unchanged. Below h nothing moves; the
   bend is continuous at h, curves towards −Z (over the top of a body behind the piece, as a
   front or back folds over the shoulder) and keeps lengths along y. A point πR/2 above h lies R
   above h and R behind where it started.
4. **Rotation.** By `rotation_deg` [a, b, c] as extrinsic rotations about the fixed world axes:
   first a about X, then b about Y, then c about Z (the matrix Rz(c) · Ry(b) · Rx(a)), each
   anticlockwise looking down its positive axis towards the origin.
5. **Translation** by `position_mm`.

A piece with no placement is placed as if by the identity: no wrap, no bend, no rotation, no
translation.
The simulation build (`sim::build_simulation`, `simulation.md`) places pieces this way. A tack
to a body point holds its cloth point to that point of the body in its rest pose, whose frame is
the world frame.

| Key | Type | Notes |
|---|---|---|
| `piece` | UUID | |
| `position_mm` | 3D point | |
| `rotation_deg` | 3D triple | XYZ Euler angles, each −360 to 360 |
| `wrap_radius_mm` | number, optional | above 0, at most 10,000 |
| `bend` | object, optional | `{height_mm, radius_mm}`: `height_mm` −10,000 to 10,000 in the piece's own frame, `radius_mm` above 0, at most 10,000. An arrangement aid (FR-AVA-06): see step 3 above |
| `arrangement` | string, optional | built-in body only: an arrangement point (FR-AVA-06), one of `front_bodice`, `back_bodice`, `side_l`, `side_r`, `upper_arm_l`, `upper_arm_r`, `forearm_l`, `forearm_r`, `collar`, `waist_front`, `waist_back`, `thigh_l`, `thigh_r`. `position_mm` and `rotation_deg` are then offsets in that point's frame: its origin on the body surface pushed out by the point's clearance, +Z out of the body along the surface normal, +Y up. The point's own wrap radius applies when `wrap_radius_mm` is absent, and the frame follows the body's shape. How each point is found: [measurements.md](measurements.md), Arrangement points |
| `layer` | integer, optional | 0 to 9, default 0 (FR-SEW-10): where pieces overlap, a higher layer starts and stays outside a lower one |

The **body** the garment drapes on (FR-SIM-03):

| Key | Type | Notes |
|---|---|---|
| `source` | `"default"` or `"mesh"` | `default` is the built-in body (compiled into the app); `mesh` an imported avatar (FR-AVA-07) |
| `parameters` | object | `default` only: each of the built-in body's parameter names (its runtime file names them) to its value, within that parameter's anchor range: 0 to 1 for the macros, −1 to 1 for the measurement modifiers (FR-AVA-01). A name that is absent takes the parameter's default; an unknown name is an error |
| `measurements` | object, optional | `default` only: each measurement name ([measurements.md](measurements.md)) to the length the user entered, 1 to 3000 mm (FR-AVA-02). These are the fit's targets, kept so the fit can be shown and rerun; `parameters` are its result |
| `pose` | `"a"`, `"t"` or `"relaxed"` | `default` only (FR-AVA-05) |
| `file` | string | `mesh` only: an entry of the `.fuail` container, named by the container's entry-name rules (and not `project.json`), ending in `.obj`, `.gltf`, `.glb` or `.fbx` (any case), read by that extension; the entry must be present. Every mesh in the file is merged into one body, each placed by its node transforms. A `.gltf` file's buffers are data URIs or entries named by their relative URIs from the `.gltf` entry's folder (a `.glb` holds its own). glTF is metres and +Y up by its specification; an FBX file is converted from the units and axes it declares to metres, +Y up. A skinned file is used in its bind pose: no skin, morph target or animation is applied |
| `scale` | number | `mesh` only: multiplies the file's coordinates into metres, above 0 and at most 1000; 0.001 for an OBJ file in millimetres, 1 for glTF and FBX, which are read in metres (`body.import` sets these by the file's extension when it is given no scale) |
| `transform` | object, optional | `mesh` only: `{position_mm, rotation_deg, scale}`, the placement gizmo's result, applied after `scale`: scaled by `scale` (0.001 to 1000) about the file's origin, rotated by `rotation_deg` as placements are (extrinsic X, Y, Z, each −360 to 360), then moved by `position_mm` |

Either body's own frame is the world frame; the built-in body's origin is on the floor, between
its feet (ADR 0006). `sim::scene_colliders` turns the body into the
solver's colliders (`simulation.md`, "Body contact").

The **simulation** settings (FR-SIM-02, 08, 11):

| Key | Type | Notes |
|---|---|---|
| `quality` | `"draft"`, `"normal"` or `"fine"` | the preset (ADR 0004); Fine is the accurate setting the virtual swatch tests use |
| `solver` | `"auto"` or `"cpu"` | `auto` uses the GPU solver where it can and falls back to the CPU; `cpu` always uses the CPU solver |
| `overrides` | object | any of the keys below; a key that is absent takes the preset's value |

| Override | Type | Range |
|---|---|---|
| `particle_distance_mm` | number | 3 to 30 (FR-SIM-01) |
| `substeps` | integer | 1 to 100 |
| `iterations` | integer | 1 to 1000 |
| `gravity_m_s2` | number | 0 to 100 |
| `air_damping` | number | 0 to 10: a dimensionless multiplier on each fabric's `air_drag`; the presets use 1 |
| `global_damping` | number | 0 to 100, per second (1/s): mass-proportional damping (ADR 0004) |

**Pattern edits and the drape set-up.** Pins, tacks, placements, frozen entries and elastics go
with their piece, and an elastic on an internal path or hole goes with the path or hole: deleting
one removes them in the same undoable command. Elastics otherwise follow edits to their stretch as
seam runs do (ADR 0003), and go if their stretch collapses. Moving or rotating a piece
carries its pins' and tacks' cloth points with it, and those of its linked symmetric partner by
the mirrored motion. Any other edit that would leave a cloth point off its piece (a node moved
inwards, a hole or dart cut through a pin) is refused with `project.error.outside_piece`, naming
the point; the project and its undo history are unchanged. Delete or move the pin or tack
first. Cloth points never refer to the mesh, so remeshing does not touch them (D8).

Maps and interfacing also go with their piece, and interfacing with its region. A map moves with
its piece by its `origin`, `rotation_degrees` and `mirrored`, without resampling. No other edit
changes a map: a piece that outgrows it takes the nearest edge value, and the next brush stroke
extends it.

## Motion

| Key | Type | Notes |
|---|---|---|
| `recordings` | array of recording | motion files brought into the project (FR-MOT-01) |
| `steps` | array of step | what the body does, in order; at most 100. None: it stands still |
| `fade_s` | number | 0 to 2: how long one step takes to pass into the next, s |
| `fps` | integer | 24, 25, 30 or 60: simulated frames a second (FR-MOT-07) |

A **recording** is a file in the container and whose bone is whose in it:

| Key | Type | Notes |
|---|---|---|
| `id` | UUID | |
| `name` | string | shown to the user |
| `file` | string | its entry in the container, ending in `.bvh` or `.fbx` |
| `bones` | object | part of the body → the recording's name for the bone, as in a `.fubones` file ([motion.md](motion.md)). Needed parts may be missing; until they are given, a step that plays the recording cannot be simulated |

A **step** plays a clip of the walk library, or a recording:

| Key | Type | Notes |
|---|---|---|
| `id` | UUID | |
| `seconds` | number | 0.1 to 600: how long |
| `clip` | string | the library clip's id, `walk_neutral` for one. Not with `recording` |
| `recording` | UUID | one of `recordings`, in place of `clip` |
| `from_s` | number | with `recording` only: where in it to begin, 0 to 36,000 s |
| `repeats` | boolean | with `recording` only: its last frame is its first, further on, so it can go round |

## Errors

Every rejection names a string-table key from `fuail-core/i18n/*.json`. Placeholders are filled
by the reader, usually `{path}`, a location such as `pieces[0].outline[3].p`:

| Key | Meaning |
|---|---|
| `project.error.not_json` | not JSON at all |
| `project.error.schema` | another schema version (`{version}`) |
| `project.error.missing` | a required key is absent |
| `project.error.unknown_field` | a key this schema does not define |
| `project.error.wrong_type` | a value of the wrong JSON type |
| `project.error.bad_value` | a value outside its allowed range or set |
| `project.error.duplicate_id` | a UUID used twice (`{id}`) |
| `project.error.duplicate_entry` | a piece given two placements, frozen twice, or given two maps of one channel |
| `project.error.bad_reference` | a UUID that names nothing, or the wrong kind of thing |
| `project.error.winding` | an outline running clockwise, or a hole anticlockwise |
| `project.error.degenerate` | too few nodes, or no area |
| `project.error.seam` | a seam side with no runs, or a seam or elastic run covering less than 0.01 mm |
| `project.error.outside_piece` | a cloth point that is not on its piece |

## The `.fuail` container

A saved project is a zip archive (D13), read and written by `read_container` and
`write_container` (`fuail-core/include/fuail/core/container.hpp`).

- `project.json` is the first entry; the other entries follow in name order. Entries are
  deflated and every timestamp is zero, so saving the same project gives the same bytes.
- Entry names are relative paths of 1 to 255 bytes in UTF-8, with `/` between segments. No
  segment is empty, `.` or `..`, and names contain no `\`, `:` or control characters. Folder
  entries are ignored when reading.
- Every background's `image`, every recording's `file`, and the body's `file` when the body is a
  mesh, must name an entry.
  Entries nobody refers to are kept as they are.
- Each map's image is written from the project and must be there on reading.
- Limits: 4096 entries, 256 MiB per entry, 1 GiB in all, and no entry may claim to inflate to
  more than 1032 times its compressed size (deflate's maximum). Encrypted entries and
  compression methods other than stored and deflate are refused.
- Simulation caches live beside the project, not inside it (D13): the frames of a walk in a
  `.fucache` file of the same name ([motion.md](motion.md)).

| Key | Meaning |
|---|---|
| `container.error.not_zip` | not a zip archive |
| `container.error.no_project` | a zip with no `project.json` |
| `container.error.bad_name` | an entry name that breaks the rules above (`{name}`) |
| `container.error.duplicate` | two entries with the same name (`{name}`) |
| `container.error.missing_file` | a background image, recording or body mesh that is not in the archive (`{name}`) |
| `container.error.map_image` | a map's image is damaged or not a 16-bit greyscale PNG (`{name}`) |
| `container.error.too_large` | a limit exceeded, or a size that cannot be true |
| `container.error.unsupported` | an encrypted entry or an unknown compression method (`{name}`) |
| `container.error.damaged` | an entry that fails to inflate or its CRC check (`{name}`) |
| `container.error.write` | the archive could not be assembled |

`project.json` problems inside a container are reported with the `project.error.*` keys above.
