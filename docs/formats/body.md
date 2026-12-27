# Body preset (`.fubody`), schema 1, and size chart (CSV)

A body preset saves the built-in body's shape so it can be shared and reused (PRD FR-AVA-04;
ADR 0007). A size chart is a table of measurements, one row per size, that can be fitted into a
preset per row. Both are read and written by `fuail::pattern::to_fubody`, `from_fubody` and
`read_size_chart`, and a row is fitted by `fit_builtin_body`
(`fuail-core/include/fuail/core/body_file.hpp`).

## Body preset

### Conventions

As `project.json` ([project.md](project.md)):
- UTF-8 JSON with sorted keys, two-space indent, shortest exact numbers and a final newline, so
  an unchanged preset saves to the same bytes.
- Readers reject unknown keys, missing keys, wrong types, numbers that are not finite and values
  out of range, and never load part of a file.

### Top level

A preset is the `scene.body` object of a `default` body, without `source`, plus a name.

| Key | Type | Notes |
|---|---|---|
| `schema` | integer | `1` |
| `name` | string | shown to the user |
| `parameters` | object | each of the built-in body's parameter names to its value, within that parameter's range (0 to 1 for the macros, −1 to 1 for the measurement modifiers); an absent name takes the parameter's default |
| `measurements` | object, optional | each measurement name ([measurements.md](measurements.md)) to the length entered for the fit, 1 to 3000 mm. Written only when there is at least one |
| `pose` | `"a"`, `"t"` or `"relaxed"` | |

### Errors

Every error is a string-table key with a `path` argument naming the key, as in `project.json`.

| Key | When |
|---|---|
| `body.error.not_json` | the text is not JSON |
| `body.error.wrong_type` | a value of the wrong JSON type |
| `body.error.missing` | a required key is absent |
| `body.error.unknown_field` | a key the schema does not have |
| `body.error.schema` | a schema other than 1 (argument `version`) |
| `body.error.bad_value` | an unknown parameter or measurement name, a pose not listed, or a number out of range |

## Size chart

A CSV file (RFC 4180: a quoted cell may hold separators, line breaks and `""` for a quote).

- **Encoding:** UTF-8, with or without a byte-order mark.
- **Separator:** a comma, or a semicolon when the header holds more semicolons than commas. With
  semicolons, a decimal comma is read as a point (`72,5`).
- **Header:** the first row. Its first cell names the size column and is not read. Every other
  cell is a measurement name and a unit in brackets, such as `Waist (cm)` or `High hip (in)`.
  Names ignore case, and spaces read as underscores. Units are `mm`, `cm` or `in`.
- **Rows:** one per size. The first cell is the size name; each other cell is a number in its
  column's unit, or empty when that size has no value for it. Wholly empty rows are skipped.

Every value is converted to millimetres and must be 1 to 3000 mm.

Each row becomes a preset named after its size: its measurements are the fit's targets, and its
parameters are what the fit finds for them from the default body ([measurements.md](measurements.md),
The fit), in the A pose. Targets the fit cannot meet are reported as `body.fit` reports them, and
the preset is still made.

### Problems

Reading never stops at the first problem. Each one is reported with its row and column, both
counted from 1 with the header as row 1, and a string-table key. Its arguments are `row`,
`column` and, where there is one, the cell's text as `value`. A bad header cell drops its column;
a bad value cell drops that value and keeps the rest of the row.

| Key | When |
|---|---|
| `size_chart.error.encoding` | the file is not UTF-8 (row and column 0) |
| `size_chart.error.empty` | the file holds no rows (row and column 0) |
| `size_chart.error.unknown_column` | a header cell whose name is not a measurement |
| `size_chart.error.unknown_unit` | a header cell with no unit in brackets, or a unit not listed |
| `size_chart.error.duplicate_column` | a measurement named by two header cells |
| `size_chart.error.bad_cell` | an empty size name, a value that is not a number, or a value past the last header cell |
| `size_chart.error.out_of_range` | a value outside 1 to 3000 mm once converted |
