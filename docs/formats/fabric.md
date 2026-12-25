# Fabric file (`.fufab`), schema 2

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
| `schema` | integer | `2` |
| `name` | string | non-empty |
| `measured` | object | which values were measured, and on what (FR-FAB-03), below |
| `parameters` | object | below |
| `appearance` | object, optional | how it looks, below; absent, the default look |

**Provenance** is kept per value (ADR 0010), because a student rarely measures all of them.
`measured` maps the key of each measured parameter to
`{"date": "YYYY-MM-DD", "swatch": "<reference>"}`, `swatch` non-empty. A parameter not listed is
provisional: a starting value, not yet measured. `bending_bias_un_m` may be listed only when the
fabric has it.

A bending value estimated from a photo of a drape (FR-AI-01, ADR 0013) also has `photo`:

| Key | Type | Meaning |
|---|---|---|
| `low`, `high` | µN·m | the band the value is likely to lie in; it holds the value |
| `misfit_mm` | mm | how far the nearest simulated drape's outline is from the photo's |
| `image` | string, optional | the photo, an image file of the project's container. Refused in a `.fufab` file, which has no images; saving one leaves it out |

**Schema 1** still loads, and saves as schema 2. It had one `provenance` for the whole fabric in
place of `measured`: `{"status": "provisional"}` reads as nothing measured, and
`{"status": "measured", "date": …, "swatch": …}` as every required parameter measured in that
test. The fabrics of a project file up to schema 4 are in the same older form.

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

## Appearance

How the fabric looks (FR-FAB-07, ADR 0011). Every key is required except the images. Colours are
`[red, green, blue]`, each 0 to 1, as a screen shows them (sRGB).

| Key | Type | Meaning |
|---|---|---|
| `front`, `back` | colour | the right side and the wrong side; a texture is multiplied by them |
| `sheen` | colour | the glow of fibres seen at a low angle; black for none |
| `sheen_roughness` | 0 to 1 | how widely the sheen spreads |
| `roughness` | 0 to 1 | 0 shines like a mirror, 1 is matt |
| `opacity` | 0.05 to 1 | 1 hides what is behind |
| `print_width_mm` | 1 to 10 000 | how wide the image is on the cloth, across the grain |
| `texture`, `normal_map` | string, optional | image files of the project's container: PNG, 8-bit RGB or RGBA, not interlaced, at most 8192 pixels a side. Refused in a `.fufab` file, which has no images |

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
| `fabric.error.bad_value` | a value outside its range, an empty name, or a bad entry of `measured` |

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

## Estimating from a photo at the command line

`fuail-cli swatch-template --out template.pdf` writes the 300 mm circle to cut out.
`fuail-cli drape-photo setup.json --out cloth.fufab` estimates the bending stiffness from a photo
(FR-AI-01). The setup file:

```json
{
  "photo": "drape.png",
  "preset": "calico",
  "date": "2026-12-24",
  "swatch": "Shelf 3",
  "line_mm": 150,
  "swatch_weight_g": 10.6,
  "thickness_mm": 0.35,
  "support_diameter_mm": 180,
  "support_height_mm": 120,
  "grain_mark": [[1510, 1204], [2032, 1391]]
}
```

`photo` is a PNG, found from the setup file's folder. `preset` gives the values that the photo does
not. `swatch` becomes the fabric's name. `line_mm`, optional, is the measured length of the printed
sheet's 150 mm line. `grain_mark` is the two ends of the 100 mm grain line, in pixels of the photo from
its top left corner, in either order.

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
| `fabric.set_appearance` | `fabric`, and any of the appearance's keys | sets those; an empty `texture` or `normal_map` removes it |
| `fabric.set` | `fabric`, `parameter`, `value` | sets one parameter, named by its key in the table above (including `bending_bias_un_m`) |
| `fabric.measure` | `fabric`, `date`, `swatch`, `readings` | works out parameters from a student's readings (below) and marks them measured |
| `fabric.measure_by_photo` | `fabric`, `date`, `swatch`, `estimate`, `image`? | takes an estimate from a photo: `estimate` holds `warp`, `warp_low`, `warp_high`, `weft`, `weft_low`, `weft_high` (µN·m), `misfit_mm`, `swatch_weight_g` and `thickness_mm`. Sets both bending values, weight and thickness, marks them measured, and removes the bias value |
| `fabric.clear_bias` | `fabric` | removes the explicit bias bending stiffness, so the bias is interpolated again |
| `fabric.rename` | `fabric`, `name` | renames the fabric |
| `fabric.delete` | `fabric` | removes the fabric and its assignments; those pieces are cut from the default fabric again |
| `fabric.assign` | `pieces`, `fabric` | cuts the pieces from the fabric |
| `fabric.unassign` | `pieces` | returns the pieces to the default fabric |

**Editing a measured value by hand makes it provisional again.** When `fabric.set` changes a
value, or `fabric.clear_bias` removes one, that is in `measured`, its entry goes, because the value
is no longer the one measured. The other values keep theirs. Setting a parameter to the value it
already has, and renaming, change nothing.

## Measuring a fabric

`fabric.measure` (FR-FAB-04, `fuail::fabric::measure`) takes any of these readings; a test not
done is left out, and its parameters stay as they are. With ρ the areal density in kg/m² and
g = 9.81 m/s²:

| Test | Readings | Gives |
|---|---|---|
| Weigh a cut rectangle | `swatch_width_mm`, `swatch_length_mm`, `swatch_weight_g` | `density_g_m2` = weight / area |
| Thickness gauge | `thickness_mm` | `thickness_mm` |
| Cantilever: slide a strip out until its tip reaches a 41.5° slope from the edge | `overhang_warp_mm`, `overhang_weft_mm`, `overhang_bias_mm` | bending stiffness B = ρ g c³, with the bending length c half the overhang |
| Hang a strip by one end with a weight along the other | `strip_width_mm`, `strip_length_mm` (clamp to weight, flat), `load_*_g`, `hung_*_mm` (length with the weight on) for `warp`, `weft`, `bias` | stretch stiffness = pull / strain, where the pull per metre of width is that of the weight and half the strip's own; on the bias, shear stiffness from 4 strain / pull = 1/warp + 1/weft + 1/shear |
| Tilt a covered board until the cloth slides | `slide_body_deg`, `slide_cloth_deg` | friction = tan(angle) |

The factor of a half is why Peirce chose 41.5°; the exact elastica gives 2.0003 for overhang over
bending length there (`fabric::cantilever_ratio`). The errors are listed in
`fuail-core/include/fuail/core/fabric_tests.hpp`.

## Virtual swatches

`fuail::sim::SwatchTest` (FR-FAB-05) runs the cantilever, the hang test and the circular drape in
the simulation, on the CPU solver at a particle distance of 5 mm (the strips with the Fine
settings, the drape with the Normal ones), and gives the reading a student would take: the overhang at 41.5°, the length with the weight on, or the
drape coefficient. The drape is Cusick's: a 300 mm swatch on a 180 mm disc that holds its middle
flat; the coefficient is the share of the ring outside the disc that its shadow still covers. The
presets, on their provisional values, run from 25% (cotton jersey) and 30% (chiffon) through 69%
(calico) to 88% (organza), in the order of their bending lengths but for two close pairs.

A strip on the bias narrows as it stretches, except where the clamp and the weight hold its ends,
so it stretches less than the formula above expects: at 50 x 200 mm the virtual strip's stretch is
13% short. Long, narrow strips come closer.
