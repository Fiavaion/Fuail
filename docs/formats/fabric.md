# Fabric file (`.fufab`), schema 1

One fabric's physical parameters (PRD D6, D7, §4.5; FR-FAB-03, FR-FAB-06; ADR 0003). Read and
written by `fuail::fabric::to_fufab` and `from_fufab`
(`fuail-core/include/fuail/core/fabric.hpp`). A project holds copies of its fabrics in the same
form (see [project.md](project.md)).

## Conventions

As `project.json`:
- UTF-8 JSON with sorted keys, two-space indent, shortest exact numbers and a final newline, so
  an unchanged fabric saves to the same bytes.
- Readers reject unknown keys, missing keys, wrong types, numbers that are not finite and values
  out of range, and never load part of a file.

Values are in the units students measure (D7). Keys name their unit; the solver converts to SI
(D10).

## Top level

| Key | Type | Notes |
|---|---|---|
| `schema` | integer | `1` |
| `name` | string | non-empty |
| `provenance` | object | where the values came from (FR-FAB-03), below |
| `parameters` | object | below |

**Provenance** is `{"status": "provisional"}` for values not yet measured, or
`{"status": "measured", "date": "YYYY-MM-DD", "swatch": "<reference>"}` once a real swatch has
been tested; `swatch` is non-empty. A provisional fabric has neither `date` nor `swatch`.

## Parameters

Every key is required except `bending_bias_un_m`. Ranges are inclusive.

| Key | Unit | Range | Meaning |
|---|---|---|---|
| `density_g_m2` | g/m² | 5 to 2000 | areal density (weight) |
| `thickness_mm` | mm | 0.01 to 20 | collision offset and render thickness |
| `stretch_warp_n_m` | N/m | 1 to 10⁶ | stretch stiffness along the grain |
| `stretch_weft_n_m` | N/m | 1 to 10⁶ | stretch stiffness across the grain |
| `shear_n_m` | N/m | 0.1 to 10⁶ | shear stiffness |
| `compression_ratio` | | 0 to 1 | share of the stretch stiffness kept in compression |
| `bending_warp_un_m` | µN·m | 0.01 to 10⁵ | bending stiffness along the warp |
| `bending_weft_un_m` | µN·m | 0.01 to 10⁵ | bending stiffness along the weft |
| `bending_bias_un_m` | µN·m | 0.01 to 10⁵ | optional: explicit bias bending stiffness; without it the bias is interpolated |
| `bend_stiffening` | | 0 to 1 | how much stiffer bending gets as the fold angle grows |
| `strain_limit_percent` | % | 0.5 to 1000 | the most the cloth may stretch |
| `damping` | | 0 to 1 | internal damping |
| `friction_body` | µ | 0 to 2 | Coulomb friction against the body |
| `friction_cloth` | µ | 0 to 2 | Coulomb friction against cloth |
| `air_drag` | | 0 to 1 | air drag |

Bending stiffness is the rigidity per unit width. Kawabata (KES-F) bending rigidity converts
as 1 gf·cm²/cm ≈ 98 µN·m (PRD §4.5.1).

## Errors

Every rejection names a string-table key; `{path}` is a location such as
`fabric.parameters.damping`.

| Key | Meaning |
|---|---|
| `fabric.error.not_json` | not JSON at all |
| `fabric.error.schema` | another schema version (`{version}`) |
| `fabric.error.missing` | a required key is absent |
| `fabric.error.unknown_field` | a key this schema does not define |
| `fabric.error.wrong_type` | a value of the wrong JSON type |
| `fabric.error.bad_value` | a value outside its range, an empty name, or a bad provenance |

Fabrics inside `project.json` report the same problems with the `project.error.*` keys.

## Presets

The built-in fabrics (FR-FAB-03) are the files in `fuail-core/fabrics/`, compiled into the
program so they load from a read-only install: `fuail::fabric::presets()`. Each has a stable id,
which is also its file name; its display name is the string `fabric.preset.<id>`. They are, in
PRD §4.5.1 order: `calico`, `poplin`, `linen`, `denim`, `wool_suiting`, `wool_coating`, `satin`,
`chiffon`, `organza`, `viscose_lining`, `cotton_jersey`, `scuba`. Weight, thickness and bending come from PRD §4.5.1, the rest from the class
defaults in `docs/milestones/m2-prep.md`; all are `provisional`. Viscose lining is a firm woven
with satin's low friction (0.2 against the body, 0.15 against cloth): it is the slippery inner
layer of a lined garment. Chiffon and organza, both of smooth filament yarn, take friction between
the two (0.3 and 0.2). Chiffon's open weave has a class of its own: less stretch stiffness than the
firm wovens (2000 and 1500 N/m) and little shear stiffness (20 N/m). At 8 N/m its cantilever strip
never came to rest: it fluttered at 60 to 100 mm/s at a particle distance of 20 mm, and at 15 N/m
it still crept; from 20 N/m it settles at 5, 10 and 20 mm. Scuba is a double knit:
closer to even in its two directions (500 and 400 N/m) and firmer in shear (50 N/m) than jersey.

**Compression ratio, per class** (provisional, M2 round 4). Real woven and knit cloth gives
almost nothing in compression: the yarns crimp and the sheet buckles. The rule is that a yarn in
compression is no stiffer than the fabric is in shear, the other mode in which cloth gives
easily: the ratio is the shear stiffness over the stiffer yarn's stretch stiffness, rounded down,
but never below 0.01. Below that the jump in stiffness at the rest length (100 to 1 at 0.01)
stalls Newton-type solvers: at satin's 0.004 the static minimiser of `tools/oracle/` could not
converge the hanging sheet in 500 iterations, so satin, whose shear rule gives 0.004, takes 0.01.

| Class | Fabrics | Compression ratio | Compressed warp / weft N/m |
|---|---|---|---|
| Firm woven | calico, poplin, linen, denim, organza, viscose lining | 0.01 | 50 / 40 |
| Slight-give woven | wool suiting, wool coating | 0.015 | 37.5 / 30 |
| Firm on grain, mobile on the bias | satin | 0.01 (floor) | 40 / 35 |
| Open weave | chiffon | 0.01 (floor) | 20 / 15 |
| Knit | cotton jersey | 0.03 | 18 / 4.5 |
| Double knit | scuba | 0.1 | 50 / 40 |

The earlier shared value, 0.1 (400 to 500 N/m for the firm wovens), held cloth in its own
plane and kept it moving: a 300 mm calico edge gathered onto 150 mm still moved at 104 mm/s after
5 s, against the 50 mm/s that criterion C11 allows, and a calico sheet hung from inward pins was
still moving at 8 mm/s at 10 s, where at 0.01 it has settled into folds
(`tests/scenes/analytic/gather_test.cpp`, `buckle_test.cpp`). A piece with no fabric assigned is cut from
`calico` (`fuail::fabric::default_fabric()`, ADR 0003). Ids use underscores because string-table
keys allow no hyphens.

## Library folders

A library folder (FR-FAB-06) is any folder of `.fufab` files, for example a shared folder on a
lab's network. `fuail::fabric::read_library` lists the files directly inside it (not in
subfolders) whose name ends in `.fufab` in any letter case, sorted by the UTF-8 bytes of the file
name. A file that cannot be used is listed with its problem and never stops the others loading.
Files larger than 1 MiB are refused unread. Nothing is ever written, so a read-only share works
(NFR-PLAT-05). `fuail-cli fabric-check <file | folder>` reports the same problems.

| Key | Meaning |
|---|---|
| `fabric.library.error.missing` | the folder does not exist |
| `fabric.library.error.not_folder` | the path is not a folder |
| `fabric.library.error.unreadable` | the folder cannot be listed |
| `fabric.library.error.read` | a file cannot be read |
| `fabric.library.error.too_large` | a file is larger than 1 MiB |

## Commands

A project's fabrics are edited with these commands (FR-FAB-02, FR-APP-10); `fuail-cli commands`
lists their schemas. Each is one undo step. A command that would leave a value out of range, or a
fabric without a name, is refused and changes nothing.

| Command | Arguments | Effect |
|---|---|---|
| `fabric.add` | `id` (new), `fabric` | adds a copy of a fabric given as its JSON object (this file's keys without `schema`), for example one read from a library |
| `fabric.add_preset` | `id` (new), `preset`, optional `name` | adds a copy of a preset; `name` replaces the English name, so a shell can pass the name in the user's language |
| `fabric.set` | `fabric`, `parameter`, `value` | sets one parameter, named by its key in the table above (including `bending_bias_un_m`) |
| `fabric.clear_bias` | `fabric` | removes the explicit bias bending stiffness, so the bias is interpolated again |
| `fabric.rename` | `fabric`, `name` | renames the fabric |
| `fabric.delete` | `fabric` | removes the fabric and its assignments; those pieces are cut from the default fabric again |
| `fabric.assign` | `pieces`, `fabric` | cuts the pieces from the fabric |
| `fabric.unassign` | `pieces` | returns the pieces to the default fabric |

**Editing a measured fabric by hand makes it provisional again.** When `fabric.set` changes a
value, or `fabric.clear_bias` removes one, of a fabric tagged `measured`, its provenance becomes
`provisional` and its date and swatch are cleared, because the values are no longer the ones
measured. Setting a parameter to the value it already has, and renaming, keep the tag.
