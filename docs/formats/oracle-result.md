# Oracle result format (`fuail-oracle-result`, version 2)

Reference results for the solver's oracle scenes (PRD D21, M2 criterion C3). One UTF-8 JSON file
per scene, `<scene>.json`, readable with nlohmann_json. Two development-only tools write it:

- `tools/oracle/minimise.py`, the **static energy minimiser**: the references committed in
  `tests/golden/oracle/`, read by `tests/scenes/oracle/oracle_test.cpp`;
- `tools/oracle/run.py`, the Newton runs of Spike B (`docs/spikes/spike-b-oracle.md`), kept for
  scenes that need Newton's contact. Its files are not committed.

Version 2 adds to version 1 the frame as a choice (version 1 was always +Z up), the scene
definition keys of `mesh` and `parameters` below, and `oracle` and `tolerance`.

## Units and frame

- SI throughout: metres, kilograms, seconds, newtons. This is the solver side of the D10
  boundary. The exceptions are named in the key: pattern coordinates in mm (`pattern_mm`) and the
  fabric's values in its own display units, as in a `.fufab` file (`docs/formats/fabric.md`).
- Right-handed. `frame.up_axis` says which way is up: `+Y` for the minimiser (Fuáil's world
  frame, gravity `[0, -9.81, 0]`), `+Z` for Newton. A reader checks it.
- Positions are written to 1e-10 m (minimiser) or to 9 significant digits, which round-trips
  Newton's float32 (Newton).

## Top-level keys

| Key | Type | Meaning |
|---|---|---|
| `format` | string | always `"fuail-oracle-result"` |
| `format_version` | int | `2`. Any change that a reader could misread bumps it |
| `scene` | string | the scene's name, for example `cantilever_strip_calico` |
| `description` | string | one-line scene description |
| `units` | object | `{"length": "m", "mass": "kg", "time": "s", "force": "N"}` |
| `frame` | object | `up_axis`, `gravity_m_per_s2`, `handedness` |
| `seed` | null | the scenes use no random numbers; kept so a later scene can record one |
| `parameters` | object | see below |
| `mesh` | object | see below |
| `result` | object | `positions`: the reference positions, flat `[x0, y0, z0, x1, ...]`, world, m |
| `oracle` | object | minimiser only: how the minimum was found and how close it is (below) |
| `tolerance` | object | minimiser only: what the solver's rest shape must meet (below) |
| `environment` | object | tool and library versions, OS |
| `solver`, `rest_criterion`, `run`, `analytic` | object | Newton only, as in version 1 (Spike B) |

## `parameters` (minimiser)

| Key | Meaning |
|---|---|
| `particle_distance_mm` | the mesher's target edge length |
| `sewing_stiffness_N_per_m`, `closed_stiffness_N_per_m`, `pin_stiffness_N_per_m` | the constraint stiffnesses (`docs/formats/simulation.md`); welded pairs are taken as closed |
| `contact_stiffness_N_per_m` | k_c, the solver's `StepSettings::contact_stiffness` at Fine (10 000 N/m); the minimiser's contact energy uses it |
| `spheres` | `[{"centre_m": [x, y, z], "radius_m": r}]`, analytic colliders; contact energy ½ k_c (t − φ)² for φ = \|x − c\| − r < t, t the vertex's thickness. Friction dissipates and has no static energy, so a scene with spheres cuts its cloth with cloth–body friction 0 |

## `mesh` (minimiser)

The scene definition, written by the scene tests' skipped case "D21: write the oracle scene
definitions" from Fuáil's mesher and the pattern project. Everything else (grain frames, rest
shapes, stiffnesses, bending, masses, pin binding) the minimiser computes itself.

| Key | Meaning |
|---|---|
| `vertex_count`, `triangle_count` | counts |
| `pieces` | per piece: `name`, `vertex_offset`, `vertex_count`, `frozen`, `grainline_mm` (`[x0, y0, x1, y1]` or null: the warp is pattern +x), `fabric` (every `.fufab` parameter, `bending_bias_un_m` null when interpolated) |
| `pattern_mm` | flat `[u0, v0, ...]`, each vertex's place in its pattern piece, mm |
| `triangles` | flat vertex indices, three per triangle, anticlockwise in the pattern |
| `initial_positions` | flat world positions at the start, m; the minimiser starts here |
| `seams` | per seam or dart: `welded` and `pairs`, flat `[a0, b0, a1, b1, ...]` vertex indices in sewing order |
| `pins` | `piece` (index), `point_mm` (pattern point), `target_m` (world) |

A scene definition may also carry `minimiser_start`: `from` (text) and `positions` (flat world
positions, m), where the scene tests' own solver comes to rest at the Fine step settings. The
minimiser then starts there instead of at `initial_positions`. It is used where the energy has
more than one minimum, so that the minimiser converges to the one the solver reaches; the check
is then that the solver's rest is a minimum of the independent energy. The key is not copied into
the reference.

A reader rebuilds the scene from its own project, checks that its mesh has the same triangles,
pattern coordinates and starting positions, and only then compares positions with
`result.positions`.

Newton's files (version 1 layout) instead carry `rest_uv`, `pinned_vertices` and a +Z frame.

## `oracle`

`method`; `gradient_tolerance_N`, the largest gradient component allowed on a free vertex;
`step_tolerance_m`, the remaining Newton step that also counts as converged (a yarn at its rest
length can make Newton cycle just above the gradient tolerance);
`newton_iterations`; `final_energy_J`; `max_free_gradient_N` and `gradient_norm_N` at the result;
`remaining_newton_step_max_m`, the largest move one more Newton step would make, an estimate of
how far the result is from the exact minimum; `max_vertex_weight_N` for scale; `wall_time_s`;
`start`, where the minimiser started (`mesh.initial_positions` or `minimiser_start.from`), and
`moved_from_start_mean_m` and `moved_from_start_max_m`, how far it moved from there.

`energy_cross_check`: before minimising, the tool evaluates its energy at the random
configurations the scene tests wrote with Fuáil's own element functions and parameters, term by
term (`membrane` with the strain limit, `bending`, `constraints`, `gravity`, `contact`), and records
the largest relative difference in energy and in gradient. A scene with spheres adds a
configuration lowered 8 mm into them, so that the contact term is exercised. It refuses to write a
reference above 1e-5; the solver's per-element parameters are float32, so about 1e-7 to 1e-6 is
expected (a pin's float32 barycentric weights add about 1e-9 m per 0.1 m from the origin, so
pinned scenes keep their pins near it).

## `tolerance`

`mean_vertex_distance_m` and `max_vertex_distance_m`: the solver, run to rest at the Fine step
settings on the same mesh, must be within both of `result.positions`. `justification` says how
they follow from the minimiser's residual and the solver's settle criterion.
