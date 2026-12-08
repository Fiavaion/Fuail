# Project file (`project.json`), schema 2

A Fuáil project's pattern, seams and fabrics (PRD D13, §6.4; ADRs 0002 and 0003). In a saved project it sits
inside the `.fuail` zip container beside the images it refers to. Read and written by
`fuail::pattern::to_json` and `from_json` (`fuail-core/include/fuail/core/project_json.hpp`).

## Conventions

- UTF-8 JSON. Writers sort object keys, indent by two spaces, write numbers in the shortest
  form that reads back exactly, and end the file with a newline. So an unchanged project
  saves to the same bytes.
- **Lengths are millimetres** (D10) in one 2D layout space shared by all pieces, with y up.
- A point is a two-element array `[x, y]`.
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
| `schema` | integer | `2` |
| `units` | string | always `"mm"` |
| `pieces` | array of piece | |
| `backgrounds` | array of background | raster layers for tracing (FR-IMP-07) |
| `seams` | array of seam | FR-SEW-01 to 03 |
| `fabrics` | array of fabric | the project's own copies of its fabrics (FR-FAB-02) |
| `assignments` | object | piece UUID → fabric UUID. A piece with no entry is cut from the default fabric, the calico preset |

PRD §6.4 lists further top-level keys (avatar, motion and others). The milestones that need
them add them, with a schema bump and a migration in the reader.

**Schema 1** (M1) had only `schema`, `units`, `pieces` and `backgrounds`. Readers accept it as a
project with no seams, fabrics or assignments; writers always write schema 2.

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
| `internals` | array of `{id, kind, closed, nodes}` | internal lines and shapes (FR-PAT-03). `kind` is `mark`, `fold`, `pleat`, `placement` or `region`. A path is `closed` exactly when its kind is `region`. At least 2 nodes |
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
  different seams may.

## Fabric

The keys of a `.fufab` file except `schema` (see [fabric.md](fabric.md)), plus:

| Key | Type | Notes |
|---|---|---|
| `id` | UUID | the UUID `assignments` refers to |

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
| `project.error.bad_reference` | a UUID that names nothing, or the wrong kind of thing |
| `project.error.winding` | an outline running clockwise, or a hole anticlockwise |
| `project.error.degenerate` | too few nodes, or no area |
| `project.error.seam` | a seam side with no runs, or a run sewing less than 0.01 mm |

## The `.fuail` container

A saved project is a zip archive (D13), read and written by `read_container` and
`write_container` (`fuail-core/include/fuail/core/container.hpp`).

- `project.json` is the first entry; the other entries follow in name order. Entries are
  deflated and every timestamp is zero, so saving the same project gives the same bytes.
- Entry names are relative paths of 1 to 255 bytes in UTF-8, with `/` between segments. No
  segment is empty, `.` or `..`, and names contain no `\`, `:` or control characters. Folder
  entries are ignored when reading.
- Every background's `image` must name an entry. Entries nobody refers to are kept as they are.
- Limits: 4096 entries, 256 MiB per entry, 1 GiB in all, and no entry may claim to inflate to
  more than 1032 times its compressed size (deflate's maximum). Encrypted entries and
  compression methods other than stored and deflate are refused.
- Simulation caches live beside the project, not inside it (D13).

| Key | Meaning |
|---|---|
| `container.error.not_zip` | not a zip archive |
| `container.error.no_project` | a zip with no `project.json` |
| `container.error.bad_name` | an entry name that breaks the rules above (`{name}`) |
| `container.error.duplicate` | two entries with the same name (`{name}`) |
| `container.error.missing_file` | a background image that is not in the archive (`{name}`) |
| `container.error.too_large` | a limit exceeded, or a size that cannot be true |
| `container.error.unsupported` | an encrypted entry or an unknown compression method (`{name}`) |
| `container.error.damaged` | an entry that fails to inflate or its CRC check (`{name}`) |
| `container.error.write` | the archive could not be assembled |

`project.json` problems inside a container are reported with the `project.error.*` keys above.
