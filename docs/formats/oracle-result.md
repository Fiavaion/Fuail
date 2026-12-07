# Oracle result format (`fuail-oracle-result`, version 1)

Written by `tools/oracle/run.py` (dev-only, PRD D21). Read by the oracle regression tests that
M2 adds under `tests/scenes/oracle/`. One UTF-8 JSON file per scene, `<scene>.json`, readable
with nlohmann_json.

## Units and frame

- SI throughout: metres, kilograms, seconds, newtons. This is the solver side of the D10
  boundary; the C++ test converts nothing except where it compares with pattern data in mm.
- Right-handed, +Z up, gravity `[0, 0, -9.81]` m/s² (Newton's default frame). Fuáil's own
  world frame is not fixed yet; the test maps axes if it differs.
- Positions are float32 values from the simulation, written with 9 significant digits, which
  round-trips float32 exactly.

## Top-level keys

| Key | Type | Meaning |
|---|---|---|
| `format` | string | always `"fuail-oracle-result"` |
| `format_version` | int | `1`. Any change that a reader could misread bumps it |
| `scene` | string | `hanging_sheet`, `sheet_on_sphere` or `cantilever_strip` |
| `description` | string | one-line scene description |
| `units` | object | `{"length": "m", "mass": "kg", "time": "s", "force": "N"}` |
| `frame` | object | `up_axis`, `gravity_m_per_s2`, `handedness` |
| `seed` | null | the scenes use no random numbers; kept so a later scene can record one |
| `parameters` | object | fabric (SI values, provenance, warp direction), `particle_distance_m`, scene geometry, `spheres` |
| `solver` | object | Newton solver name and every setting that affects the result (substeps, iterations, damping, contact, the per-hinge stiffness actually used) |
| `rest_criterion` | object | `max_free_vertex_speed_m_per_s`, `consecutive_frames`, `max_simulated_time_s` |
| `run` | object | `frames`, `steps`, `simulated_time_s`, `wall_time_s`, `rest_reached`, `max_free_vertex_speed_at_end_m_per_s`; with `--repeat N` also `repeat_runs` and `repeat_max_vertex_difference_m` |
| `environment` | object | Newton, Warp, NumPy and Python versions, OS, device, GPU name, CUDA driver |
| `mesh` | object | see below |
| `result` | object | `positions`: final positions, flat `[x0, y0, z0, x1, ...]`, length `3 * vertex_count` |
| `analytic` | object | cantilever only: bending length and elastica comparison (see below) |

## `mesh`

| Key | Meaning |
|---|---|
| `vertex_count`, `triangle_count` | counts |
| `triangles` | flat vertex indices, three per triangle, counter-clockwise seen from +Z of the rest plane |
| `rest_uv` | flat `[u0, v0, ...]` rest (pattern-plane) coordinates in metres; +u is the warp |
| `initial_positions` | flat world positions at the start; the rest shape is unstretched |
| `pinned_vertices` | vertex indices held fixed for the whole run |

A C++ test rebuilds the same mesh from `rest_uv`, `triangles`, `initial_positions` and
`pinned_vertices`, runs its own solver, and compares its final positions with
`result.positions` (for example by mean and maximum vertex distance, NFR-QUAL-04).

## `analytic` (cantilever)

`bending_length_analytic_m` is c = (B / (ρ_A g))^(1/3) for the warp rigidity. The reference tip
position comes from the exact inextensible elastica B θ'' = -w (L - s) cos θ with θ(0) = 0,
θ'(L) = 0 (`elastica_tip_*`). `bending_length_from_elastica_m` inverts the elastica on the
simulated tip drop; its error against the analytic value is the scene's accuracy figure.
`bending_length_peirce_*` uses Peirce's chord-angle approximation, for comparison with the
flexometer method. The elastica inversion is valid for overhang / c up to 4; a drop beyond
that range reports the bound.
