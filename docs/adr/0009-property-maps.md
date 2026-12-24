# ADR 0009: Painted property maps and interfacing (schema 5)

- **Status:** accepted (2026-12-23)
- **Relates to:** D6, D7, D8, D9, D13, FR-PNT-01 to 08, FR-FAB-05, NFR-PERF-05, ADR 0002, ADR 0005

## Context

A student paints stiffness, weight or friction onto a piece. What is painted has to survive
remeshing and pattern edits (D8), undo as one step (FR-PAT-11), be a command with JSON arguments
(FR-APP-10) and reach a running simulation within a frame.

## Decision

**A map** is one channel of one piece: a grid of 16-bit texels in the piece's pattern space, 2 mm
apart. A piece without a map for a channel has 1× everywhere.

- **Values.** Texel `v` in 1 to 65535 means the multiplier `20^((v - 32768) / 32767)`: 0.05× to
  20×, 32768 exactly 1×, in steps of 0.01%. Between texels the *exponent* is interpolated
  bilinearly. Beyond the grid the nearest edge value holds.
- **Placement.** The grid has an origin, an angle and a mirrored flag. Moving, turning or
  mirroring a piece changes those and never resamples, so no number of moves blurs a map.
- **Reshaping** a piece leaves its maps alone. Painting beyond a grid first extends it by whole
  texels with the edge values, which changes no sampled value. Unfolding a piece adds the
  mirrored half.
- **Storage.** In memory the texels are immutable and shared, so an undo step costs only the maps it
  changed. In the container each map is a 16-bit greyscale PNG named
  `maps/<piece>-<channel>.png`. `project.json` holds the placement and names the image.
- A linked symmetric pair keeps separate maps: a button stand is often stiffened on one side
  only. A stroke can be asked to paint both.

**Channels:** `stretch_warp`, `stretch_weft`, `shear`, `bending_warp`, `bending_weft`, `density`,
`thickness`, `friction`, `damping`, `shrink`, `pin_weight`. The convenience channel `stiffness`
names the first five in commands and is never stored.

- `friction` multiplies both friction coefficients.
- `shrink` scales rest lengths in both directions; the cloth keeps its mass.
- `pin_weight` has no fabric value to multiply. At 1× or below the cloth is free. Above, each
  vertex is held to where it starts by a spring of `(m - 1) × 500 N/m` per square metre of its
  cloth: at 20×, 5 N/m² of melton moves about half a millimetre.
- An explicit bias bending value is multiplied by the geometric mean of the warp and weft
  multipliers.

**Brushes.** A stroke is a polyline with a radius, a hardness `h` and a strength `s`. A texel at
distance `d` from the polyline has the weight `w = s · f(d / radius)`, with `f = 1` up to `h` and a
smoothstep to 0 at 1. The distance is to the whole line, so the result does not depend on how
many points the mouse gave. In exponents `e`:

| Operation | Result |
|---|---|
| `add` | `e + w · log20(value)` |
| `subtract` | `e - w · log20(value)` |
| `set` | `e + w · (log20(value) - e)` |
| `smooth` | `e + w · (mean of e over a square of half-width radius / 4 - e)` |

`map.fill` sets a whole piece or one closed region. `map.gradient` sets a value running between two
points, constant beyond them, interpolated in the exponent. `map.clear` removes a map.

**Interfacing** (FR-PNT-05) is a list entry, not paint: a piece, optionally one closed `region`
path, a name, five stiffness multipliers (1 to 1000), added g/m² and added mm. It holds copies of
its preset's values, as fabrics do. The mesh conforms to region lines, so a triangle is wholly in
or out. Layers on the same cloth multiply their stiffness and add their weight and thickness.

**Sampling.** Each triangle gets its own fabric parameters:
`base × map × interfacing + added`, the map's exponent averaged over the centroid and the three edge
midpoints. A hinge uses the mean of its two triangles' bending. Thickness and friction are
sampled at vertices; a vertex takes the largest interfacing thickness of its triangles. A piece
with no maps and no interfacing gives the same bits as before.

## Consequences

- Schema 5 adds `maps` and `interfacing`. Schemas 1 to 4 load with neither.
- A 700 × 900 mm piece has 315 KB per channel in memory, so the 512 MiB history holds over 1500
  single-channel strokes on it before the oldest are forgotten.
- `project.json` alone does not carry the painted values. `from_json` reports maps whose texels
  are not loaded, and the container reader fills them in.

## Rejected

- **Vertex paint:** lost at every remesh (D8).
- **Storing strokes and replaying them:** exact at any resolution, but every sample would cost the
  whole history of the piece, and smoothing has no closed form.
- **Linear 16-bit values:** 0.05× would have 60 times coarser relative steps than 3×.
