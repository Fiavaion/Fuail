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

Fold lines of 180 degrees that run straight across a piece from edge to edge start folded
(ADR 0014): (u, v) is then where the point lies in the folded piece, about the folded piece's
centre, and each layer lies max(1 mm, twice the thickness) off the next. If two such lines cross,
none is folded.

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

- **Sewing**: each pair of matched seam vertices is a zero-length spring, 10 000 N/m while open,
  pulling with at most 3 N (beyond 0.3 mm apart it pulls no harder).
  A pair on a welded seam (and every dart) latches closed below 0.1 mm and then holds at
  100 000 N/m; the bending hinges across a welded seam act only once their pairs have closed.
- **Pins** (10 000 N/m) hold a pattern point to a world point, by default where it starts.
  **Tacks** (10 000 N/m) join two pattern points. Both are bound to a triangle by barycentric
  weights, never by vertex index (D8). A tack to a body point (FR-SEW-09) holds its pattern point
  to that point, mm in the body's frame and so in the world frame, as a pin (10 000 N/m): the
  body is static in its rest pose, and the solver's tacks join two cloth points only.
- **Frozen** pieces do not move at all.
- **Painted pin weight** m above 1 holds each vertex to its start with (m - 1) × 500 N/m per m² of
  the cloth it carries (ADR 0009).

## Painted maps and interfacing (FR-PNT)

Every triangle has its own values: the fabric's, times its painted maps (the exponent averaged over
the centroid and the three edge midpoints), times its interfacing's multipliers, plus the
interfacing's weight. A hinge takes the mean bending of its two triangles. Thickness and friction
are sampled at vertices. Painted shrink s scales the rest shape by s and keeps the mass (ADR 0009).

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

## Solver (GPU, NFR-QUAL-04, FR-SIM-11)

`make_gpu_solver(wgpu::Device)` (library `fuail-sim-gpu`, `fuail-core/src/sim/gpu_vbd/`) runs the
same algorithm in WGSL compute, in float32 and in the same garment-local frame; it shares the CPU
solver's colouring, nodes and pieces (`topology.hpp`). Each frame is one compute pass: per
substep a start-energy and a start-choice dispatch, then per iteration the rigid step (gather,
which also lags friction; solve; energy; the choice of scale per piece; the move, one thread per
vertex), one dispatch per colour and the Chebyshev update, then finish and the sewing latch.
Finish also takes the last iteration's Chebyshev update and the next substep's predict, so one
predict runs before the first substep. Sums over a piece are fixed tree reductions,
so results are the same run to run on one device. Line searches compare energy differences summed
term by term: in float32 the difference of two large sums is lost in their rounding.

**Two-part positions.** Friction's λ is lagged from the contact depth t − φ, which at the default
k_c = 10 000 N/m is 10 to 50 nm under one vertex's weight: less than a float32 step of a position
0.5 m from the origin (60 nm). With float32 positions λ was quantised and kinetic friction wrong
(a calico strip 2° past its friction angle at µ = 0.5 slid 584 mm in 2.5 s on the GPU, 389 mm on
the CPU). So every position the solver keeps (x, x at the substep start, the two Chebyshev
positions) is two float32 parts, h on a 2⁻²⁰ m grid and the rest l, updated by exact operations
only. Plane and sphere distances are summed exactly from 12-bit halves of their factors, which
resolves the depth to about 10⁻¹² m; the body grid's offset within its cell comes from whole grid
steps, about 5 × 10⁻¹⁰ m. Elastic energies read h + l rounded to float32, as before.

A softer contact both solvers share was the alternative: at k_c = 100 N/m the depth under a
vertex's weight is resolved in float32 and the old GPU solver agreed (391 against 389 mm). It was
rejected on a tight load: a 40 mm calico strip pulled over a 150 mm sphere with 0.9 N at each end
(CPU, Normal) sinks 0.30 mm into it at 10 mm particle distance and 0.16 mm at 5 mm at k_c = 100,
against 0.03 and 0.02 mm at k_c = 1 000 and 0.008 mm (5 mm) at the default; 0.30 mm is most of
calico's 0.35 mm thickness. Two-part positions keep the default k_c and the CPU's results.

Where the GPU solver differs from the CPU solver:

- Tacks across two pieces of cloth are processed by both pieces' threads in the same colour
  dispatch rather than one after the other.
- One solver per device thread: two GPU solvers stepped from different threads on one device
  crashed in Dawn, so callers use a device from one thread.

`select_solver(choice, device, model)` gives the GPU solver for `SolverChoice::automatic` when a
device is given and the solver compiles and builds on it; otherwise the CPU solver, with
`sim.solver.no_gpu` (no device) or `sim.solver.gpu_failed` (with the reason) as the notice.

**Compiling the shaders.** On D3D12 Dawn compiles them with FXC, which inlines every call and whose
time grows much faster than the code: with self-collision the solver took 4 minutes to compile, every
time one was made. Now it takes 38 s the first time on a machine and about 1 s after that (RTX 3080
Laptop, 8 cores):

- `render::Gpu` skips FXC's optimiser, two thirds of the time. The graphics driver optimises the
  result again, and a 31,052-vertex frame takes as long either way (328 ms).
- The entry points compile side by side (`compile_gpu_shaders`). `colour_solve` is the slowest, so
  nothing else decides the wait. A function that evaluates a contact pair should be called from one
  place in an entry point, in a loop if need be: each call is another copy.
- `render::GpuOptions::shader_cache` names a folder that keeps them between runs, about 5 MB:
  `%LOCALAPPDATA%\fuail\shaders`, `~/Library/Caches/fuail/shaders` on macOS. Nothing in it is needed;
  deleting it costs one slow start.
- The app starts compiling with its first frame and never waits for it. Until the shaders are ready
  it drapes on the CPU solver, with `sim.solver.gpu_preparing` as the notice; a drape moves to the
  GPU solver between two frames once they are. `fuail-cli` waits.

**Parity scenes** (`tests/scenes/gpu_parity_test.cpp`, CTest labels `scene` and `gpu`) settle each
scene on both solvers and on a CPU solver started one float32 step away (every x moved by one
ulp). The nudged run is the yardstick: draping is chaotic, and rounding alone moves its folds by
centimetres, so the drape tolerances bound that spread rather than float32 error. Measured on an
RTX 3080 Laptop GPU (D3D12):

| Scene | Vertices | GPU − CPU mean / max | Nudged CPU − CPU mean / max | Mean height GPU − CPU | Tolerance mean / max / height |
|---|---|---|---|---|---|
| Sheet on a sphere | 509 | 16.6 / 100.4 mm | 12.6 / 49.0 mm | −0.6 mm | 25 / 130 / 6 mm |
| Calico cantilever, Fine | 48 | 0.000 / 0.001 mm | 0.002 / 0.008 mm | −0.000 mm | 0.1 / 0.5 / 0.1 mm |
| Poncho on the body | 931 | 27.1 / 131.3 mm | 26.4 / 101.6 mm | +6.9 mm | 30 / 150 / 11 mm |

The sheet on a sphere folded more once calico's compression ratio fell to 0.01 (fabric.md). Six
one-ulp nudges of its CPU start (each of x, y and z, up and down) then moved the settled sheet by
8.8 to 19.8 mm on average, 62 to 104 mm at most, and its mean height by −4.3 to +1.7 mm; its
tolerances bound that spread with about a quarter to spare. The poncho never rests (the test
compares it after 12 s), and over a dozen starts a float32 step or two apart its mean height varied
by up to 10 mm on either solver, by which way the folds fell: hence its 11 mm.

The strain limit (FR-SIM-09) is compared directly too: a calico strip loaded to twice its limit,
10 s at Fine, agrees to under 0.1 µm, and the GPU strip rests (0.002 mm/s). Before the GPU's
strain-limit block took the curvature terms of `strain_limit_block` it fluttered at 6.4 mm/s.

The friction slope (C7, `friction_test.cpp`) is compared directly, 2 s at Normal: 2° past the
friction angle the strip slid 267.37 mm on the GPU and 267.31 mm on the CPU at µ = 0.2 (rigid
block 263.46 mm), 292.80 and 292.71 mm at µ = 0.5 (288.83 mm); 2° short of it both moved 0.12 and
0.15 mm. The test requires the GPU within 2% of the CPU and of the rigid block when sliding, and
within 1 mm of the CPU when holding.

Each GPU test prints the adapter it runs on and its backend. Without an adapter, or with only a
software one, the scenes print `SKIP:` and CTest reports them skipped, as the solver is not run
there: a software adapter takes minutes to compile it, and that of the CI runner crashed on it.
Windows offers its software adapter as an ordinary one when no graphics driver is installed
(`render::is_software`). Every
`gpu`-labelled CTest case has a timeout (60 s, the parity scenes 1 200 s).

**Performance (NFR-PERF-01), indicative.** `fuail-gpu-bench` (not in CTest) times 30 frames of
1/30 s, Normal preset, on a poncho dropped round the built-in body's neck, after 5 frames, with
proximity contact on (cloth–cloth and, with the body, cloth–body); RTX 3080 Laptop GPU (D3D12)
against the CPU solver on 16 threads of the same laptop. Other work shared the laptop, so the CPU
figures especially are rough.

| Vertices | Body | GPU ms/frame | CPU ms/frame |
|---|---|---|---|
| 1 268 | no | 45 | 224 |
| 1 268 | yes | 100 | 305 |
| 9 962 | no | 86 | 920 |
| 9 962 | yes | 139 | 1 267 |
| 31 052 | no | 175 | 2 608 |
| 31 052 | yes | 345 to 370 | 4 013 |

NFR-PERF-01 asks for 30 frames per second (33 ms) at 30 000 vertices with body and self-collision;
the GPU solver gives about 3. Where the adapter has timestamp queries the bench also times every
pass (`make_timed_gpu_solver`, each dispatch in a pass of its own). At 31 052 vertices on the body
the passes take about 350 ms of GPU time a frame:

| Passes | ms/frame | Dispatches/frame |
|---|---|---|
| `colour_solve`: the vertex solves, 8 colours × 50 iterations | 109 | 400 |
| Detection: `edges` 59, `near` 46, `spread` 22, `hooks` 16, `bound` 16, `keep` 14, `sides` 12, the rest 8 | 193 | 55 × 19 |
| Rigid step: `rigid_energy` 15, `rigid_solve` 7, `rigid_gather` 7, `rigid_apply` 5 | 34 | 50 × 5 |
| The rest: substep start, Chebyshev, commits | 12 | |

`colour_solve` runs a workgroup of 32 invocations per node, which split the node's elements and
contact pairs and add the gradient, Hessian and line-search energies by a fixed-order tree; a thread
per node took 138 ms. FXC refuses a barrier in a loop that holds the element loops, so each of a
node's passes is a dispatch of its own and the line search runs in two rounds (its first step, then
the other seven at once when needed). Two nodes per workgroup of 64 was slower (115 ms). The five
detections a frame, one per substep, cost about 40 ms each; before every edge was tested for
passing through its own layer (ADR 0008) they cost 25. Then, with fewer iterations, the frame took
245 ms at 5 × 8 and 204 ms at 5 × 6, against 294 ms at the preset's 5 × 10 in the same run, so
the iteration count alone does not reach 33 ms. Earlier changes took `edges` and `near` from about
59 and 36 ms to 32 and 26, and `rigid_solve` and `rigid_apply` from 17 and 16 to 7 and 5: no
local arrays in the shaders (FXC keeps a dynamically indexed one in slow indexable memory), a
thread for each vertex and item in the detection passes rather than at most 256 workgroups, and
the rigid step's partial sums read four chunks at a time, so the loads of its one workgroup per
body overlap. Timings on this laptop vary by about 20% from run to run.

The table is from before 2026-12-27. Since then a grid entry carries its item's box, cell and layer,
so that a search turns down an item out of reach on one read, and the pair tests read their own
vertex's facts once and measure the distance first; the pairs are the same. The sample T-shirt at
Draft (2 214 vertices), frames 6 to 35, went from 370 to 195 ms a frame. A dispatch lasts as long as
its slowest thread, so a small garment costs nearly as much as a large one: one fast vertex has a
wide search, and widens the grids' cells for all. While cloth moves, contact is searched for again
in every iteration (27 times a frame at Draft, 3 at rest) and that is most of the frame.

The app steps the solver on a worker thread and on a device of its own (`render::Gpu::solver_device`),
and the solver submits its work an iteration at a time, so the window goes on drawing: beside a
drape at Normal, half of the draws were done within 2 ms and the slowest took 10.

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
fuail-cli simulate <project.fuail> [--frames N] [--quality draft|normal|fine] [--solver auto|cpu]
          [--export-obj <garment.obj> [--units mm|cm|m] [--weld] [--thick]] [--force]
```

Opens the project, meshes it at `simulation_settings`' particle distance, builds it and steps N
frames (default 90) of 1/30 s with the project's settings, on the project's body
(`scene_colliders`, above); `--quality` and `--solver` replace the project's quality and solver for
this run. `auto` starts a headless hardware adapter (never a software one) and drapes on the GPU
solver; without one, or when the solver cannot start on it, it drapes on the CPU solver and prints
the reason. `cpu` always uses the CPU solver. It prints progress once per simulated second, a
summary (frames, simulated seconds, wall time, fastest vertex at the end) and the least signed
distance of any garment point to the body, mm (below 0, a point is inside the body).
`--export-obj` writes the draped garment with the OBJ exporter (`obj-export.md`) in world axes; it
refuses to replace a file without `--force`.
