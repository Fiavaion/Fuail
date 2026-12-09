# Simulation set-up and solver conventions

How `fuail::sim` (`fuail-core/include/fuail/core/sim.hpp`) turns a project and its mesh into
solver input, and the conventions the CPU solver follows (D5, D6, D10; ADR 0004, ADR 0005). This is an
in-memory interface, not a file format; it is written down here because the simulation cache, the
GPU solver and the virtual swatch tests all depend on the same conventions.

## Units and frames

- `build_simulation(project, mesh, error)` reads everything from the project (ADR 0005): each
  piece's fabric through `assignments` (the default fabric, calico, when it has none), its warp
  from its grainline, its placement, the frozen pieces, which seams are welded, the pins and the
  tacks. The project is in pattern units: millimetres, degrees, and the fabric's own units (g/m²,
  N/m, µN·m, mm). `build_simulation` is the only place they are converted to SI (D10). The result
  is a `sim::Model`: the mesh, element parameters and constraints that `ISolver::build` takes.
- The mesh must be `mesh_project`'s for the same project, one piece mesh per piece in project
  order; otherwise the build fails with `sim.error.unknown_piece`. A piece assigned a fabric the
  project does not hold fails with `sim.error.unknown_fabric`.
- World frame: metres, +Y up, +Z the body's front.
- The solver works in a **garment-local frame**: `SimMesh::origin` (double, world) is the centre
  of the garment's starting bounding box, and every position is relative to it, so precision does
  not depend on where the garment is in the world. `readPositions` and `writePositions` take and
  give world positions. The CPU solver keeps its state in double precision: in float32, position
  rounding alone kept a settled cantilever moving at 0.1 mm/s.

## Placement (ADR 0005)

Every mesh vertex starts where `pattern::place_point` puts its pattern point, about the piece's
`outline_centre` (the bounding box of the curved outline): (u, v) relative to the centre becomes
(u, v, 0), right side facing +Z; with a wrap radius R it is first rolled round a vertical
cylinder, x = R sin(u / R), z = R cos(u / R) - R; then it is rotated about the fixed X, then Y,
then Z axes (degrees) and translated (mm). A piece with no placement starts flat at the origin.

## Material model (D6)

Per triangle, in the grain frame given by the piece's grainline (warp along it; weft at +90°;
without a grainline the warp is pattern +x):

- **Membrane**: area × (½ k_warp (|f_u| - 1)² + ½ k_weft (|f_v| - 1)² + ½ k_shear (f_u · f_v)²),
  with f_u and f_v the deformed warp and weft directions. A yarn shorter than at rest keeps the
  fabric's compression ratio of its stiffness, small for every preset (`fabric.md`), so cloth in
  compression buckles into folds rather than shortening in its plane. Buckling needs a force out
  of the plane: a flat sheet that starts in the plane gravity acts in (hanging straight down)
  gets none and stays flat however compressed, as real cloth, which is never quite flat, does not.
  Scenes that test folding start tilted, so gravity has a component across the cloth.
- **Strain limit** (FR-SIM-09): area × ½ k_limit (σ - (1 + limit))² while the largest principal
  stretch σ is past the limit; k_limit is 100 times the stiffer yarn. A vertex's Hessian block
  for it is exact: with u, u₂ and n the stretched direction, the other principal direction and
  the normal (deformed), σ₂ the other principal stretch, β and β₂ the vertex's shares of the two
  rest principal directions and o = σ − (1 + limit),
  k_limit A [β² u uᵀ + o ((β₂ u + β u₂)(β₂ u + β u₂)ᵀ / (2 max(σ − σ₂, 0.01 σ))
  + (β₂ u − β u₂)(β₂ u − β u₂)ᵀ / (2 (σ + σ₂)) + β² n nᵀ / σ)].
  Every term is positive past the limit. The cap on 1 / (σ − σ₂) is where the largest stretch
  has its kink, as the two stretches meet. Keeping only the first term, a strip loaded to twice
  its limit fluttered sideways at 4 to 7 mm/s once the yarns gave in compression, and a sheet
  pinned wider than itself never came to rest.
- **Bending** per interior edge: ½ k (d² + ½ s d⁴), d the dihedral angle less its rest angle, s
  the fabric's bend stiffening, k = 3 |e|² / (A₁ + A₂) × β(ψ). β interpolates the warp, weft and
  (optional) bias rigidities by the angle ψ of the edge's normal from the warp, chosen so the
  discrete energy converges to the plate energy under refinement (unit tests on 3 to 20 mm meshes).
  On a grain-aligned lattice the explicit bias value has no effect; it acts on irregular regions.
- **Mass**: areal density × area, a third of each triangle to each corner.
- **Damping**: strain-rate Rayleigh damping, β = damping × 0.01 s, on the membrane and the hinges
  (rigid motion is not damped); mass-proportional global damping in 1/s (`StepSettings`); and
  quadratic air drag ½ ρ C A |vₙ| vₙ with ρ = 1.2 kg/m³, C the fabric's air drag times
  `StepSettings::air_damping`.

## Constraints

- **Sewing**: each pair of matched seam vertices is a zero-length spring, 1000 N/m while open.
  A pair on a welded seam (and every dart) latches closed below 0.1 mm and then holds at
  100 000 N/m; the bending hinges across a welded seam act only once their pairs have closed.
- **Pins** (100 000 N/m) hold a pattern point to a world point, by default where it starts.
  **Tacks** (10 000 N/m) join two pattern points. Both are bound to a triangle by barycentric
  weights, never by vertex index (D8). A tack to a body point (FR-SEW-09) holds its pattern point
  to that point, mm in the body's frame and so in the world frame, as a pin (100 000 N/m): the
  body is static in its rest pose, and the solver's tacks join two cloth points only.
- **Frozen** pieces do not move at all.

## Body contact (FR-SIM-03)

Colliders (`ColliderSet`) are planes, spheres and one static body distance grid, all in world
metres. Each gives a signed distance φ and unit gradient g at a vertex x:

- **Plane** (n unit, offset d): φ = n·x − d, g = n.
- **Sphere** (centre c, radius r): φ = |x − c| − r, g = (x − c)/|x − c|.
- **Body grid** (`DistanceGrid`, from `build_distance_grid` on a triangle mesh): samples at 5 mm
  (`default_grid_spacing_m`) over the mesh bounds plus 3 samples, x fastest. Within 2.5 samples of
  the surface each sample holds the exact distance to the nearest triangle; beyond that a
  26-neighbour chamfer transform. The sign is the generalised winding number (inside when ≥ ½), so
  a mesh with holes or flipped triangles still has a sensible inside. φ is the trilinear
  interpolant and g its exact gradient, not normalised (|g| is close to 1). Outside the grid, φ
  is the value at the point clamped into the grid plus the distance to it, and g is the unit
  vector from the clamped point to x.
  `body_colliders(mesh)` builds a `ColliderSet` from a mesh; `rest_body_mesh(model)` gives the
  default body (the avatar at default parameters, rest pose), body frame = world frame.

**The project's body** (`scene.body`, `project.md`) becomes colliders through one function,
`scene_colliders(body, files)`, which the CLI and the app both call; the app draws the same mesh
from `scene_body_mesh(body, files)`, which `scene_colliders` builds its grid from:

- `default`: the built-in body, `assets/avatar/body.fuavatar`, compiled into `fuail-core` at build
  time (`avatar::BodyModel::builtin`), so an installed app needs no path to it and it loads from a
  read-only install (NFR-PLAT-05); evaluated at its default parameters in its rest pose. Its frame
  (+Y up, +Z its front, +X its left, origin at the hips, neck at about y = 0.76 m) is the world
  frame (ADR 0005).
- `mesh`: the container entry named by `file`, read by `io::import_obj_mesh` with every
  coordinate times `scale`; its own frame is the world frame too.

The grid is built once per simulation: about 1.4 s for the built-in body (244 × 375 × 103
samples) on the development PC. Errors: `sim.error.body_builtin` (the compiled-in body cannot be
read), `container.error.missing_file`, the importer's `obj.error.*`, and the grid's
`sim.error.body_*`.

With t the vertex's thickness (`VertexParams::thickness`, the fabric's thickness) and
k_c = `StepSettings::contact_stiffness` (default 10 000 N/m per vertex), each collider adds

  E_c = ½ k_c (t − φ)²  for φ < t, else 0,

gradient −k_c (t − φ) g and the Gauss-Newton Hessian k_c g gᵀ (the curvature of φ is dropped).

**Friction** is lagged Coulomb friction, as in IPC. At the start of every solver iteration each
vertex with µ > 0 records, from the contact with the largest normal force λ = k_c (t − φ) |g|,
that force and the normal n = g / |g| (λ = 0 without contact). With µ = `VertexParams::friction` (the fabric's cloth–body friction), h the
substep, x_prev the vertex at the start of the substep and ε = ε_v h,
ε_v = `StepSettings::friction_speed` (default 10⁻⁴ m/s, never below 10⁻⁶):

  u = (I − n nᵀ)(x − x_prev),  y = |u|,
  E_f = µ λ f₀(y),  f₀(y) = y²/ε − y³/(3ε²) + ε/3 for y < ε, else y,

gradient µ λ f₁(y) u / y with f₁(y) = 2y/ε − y²/ε² for y < ε, else 1, and the Hessian
µ λ (f₁(y)/y)(I − n nᵀ). The sticking zone is a slip below ε_v; above it the force is µλ.
Both terms enter the per-vertex Newton step, the line search, the rigid step and the energy
that guards Chebyshev acceleration. n and λ are lagged, so they do not change within an iteration,
which keeps each vertex's energy smooth and the result independent of the thread count.

## Solver (CPU, NFR-QUAL-03)

Implicit Euler per substep, minimised by Vertex Block Descent: Gauss-Seidel over a greedy
colouring, each vertex taking one Newton step with a backtracking line search on its share of the
incremental potential. Each iteration first moves every connected piece of cloth that holds no
frozen vertex by the rigid motion (6 degrees of freedom) that best lowers the incremental
potential, which vertex by vertex is all but locked in a membrane's own plane. Vertices joined by
sewing pairs form one node: the node first moves all its vertices together, then each in turn. Each
substep starts each piece from x + h v, or from x + h v / 2, x + h v / 4 or x when x + h v has the
higher incremental potential (cloth driven against its pins or strain limit), and Chebyshev
acceleration stops for the rest of a substep once an iteration's largest move grows. Each colour is
split over the worker threads in fixed ranges; the start choice and the rigid step run on every
worker, but each of their sums (a body's energy, its mass and centre, each row of its 6 x 6 system)
is added up in one fixed order, as on one thread. So results are bit-identical run to run and for
any thread count.

**Thread count.** `CpuSolverOptions::threads` sets it; 0, the default, takes one thread per 32
vertices, at most half the machine's hardware threads (about one per core, leaving the SMT siblings
to the app and the rest of the machine) and at most 8. So the count may depend on the mesh and the
machine, never the result. On an 8-core, 16-thread laptop at the Normal setting, 114 vertices ran
as fast on 4 threads as on 8, 270 and more ran fastest on 8, and all 16 ran 1.3 to 10 times slower
than 8. The `FR-SIM-11` benchmarks in `tests/scenes/bench_test.cpp` measure it.

## Quality presets (FR-SIM-08) and overrides (FR-SIM-02)

`quality_preset(pattern::Quality)` gives a preset; `simulation_settings(pattern::Simulation)` gives
the project's preset with each override it sets in place of the preset's value
(`particle_distance_mm`, `substeps`, `iterations`, `gravity_m_s2` as gravity down -Y,
`air_damping`, `global_damping`).

| Preset | Particle distance | Substeps × iterations | Chebyshev ρ | Status |
|---|---|---|---|---|
| Draft | 20 mm | 3 × 8 | 0.9 | provisional, tuned in M2 round 4 |
| Normal | 10 mm | 5 × 10 | 0.9 | provisional, tuned in M2 round 4 |
| Fine | 5 mm | 10 × 20 | 0.9 | the virtual swatch tests' setting |

## `fuail-cli simulate` (FR-APP-09)

```
fuail-cli simulate <project.fuail> [--frames N] [--quality draft|normal|fine] [--solver cpu]
          [--export-obj <garment.obj> [--units mm|cm|m] [--weld] [--thick]] [--force]
```

Opens the project, meshes it at `simulation_settings`' particle distance, builds it and steps N
frames (default 90) of 1/30 s on the CPU solver with the project's settings, on the project's
body (`scene_colliders`, above); `--quality` replaces the project's quality for this run.
`solver: auto` also runs on the CPU until the GPU solver lands. It prints progress once per
simulated second, a summary (frames, simulated seconds, wall time, fastest vertex at the end) and
the least signed distance of any garment point to the body, mm (below 0, a point is inside the
body). `--export-obj` writes the draped garment with the OBJ exporter (`obj-export.md`) in world
axes; it refuses to replace a file without `--force`.
