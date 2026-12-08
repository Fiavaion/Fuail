# ADR 0004: The cloth solver

- **Status:** accepted (2026-12-08)
- **Relates to:** D2, D3, D5, D6, D7, D8, D10, D22, FR-SIM-01 to 03, 06, 08, 09, 11,
  FR-SEW-05, 09, NFR-QUAL-01 to 04, NFR-ENG-02, PRD §6.2 and §6.3, Spikes A to A4 and B

## Context

M2 builds the drape solver. Spikes A to A4 showed that Vertex Block Descent (D5) on Dawn matches
its CPU reference to float rounding and is accurate on the cantilever at 10 substeps × 20
iterations with a previous-position start and Chebyshev acceleration (ρ = 0.95), but that setting
costs about 4× the 30 fps budget at 30k vertices on the development laptop. On 2026-12-08 the
product owner kept D5 and asked for the quality presets to carry the trade-off. The spike code in
`tools/spike_a/` is throwaway (CLAUDE.md); M2 rewrites what it keeps.

## Decision

**Where the code lives.**
- `fuail-core` holds the solver interface, the property sampler and the CPU solver
  (`include/fuail/core/sim.hpp`, `src/sim/`). It stays free of Dawn and of any windowing
  (NFR-ENG-02).
- The GPU solver is a separate static library, `fuail-sim-gpu`, in `fuail-core/src/sim/gpu_vbd/`.
  It links `fuail-core` and `dawn::webgpu_dawn` for compute only. The caller passes it a
  `wgpu::Device`, so the renderer and the solver share one device and the renderer can draw from
  the solver's position buffer.
- Both implement `fuail::sim::ISolver`, the PRD §6.3 interface.

**Units and frames (D10).** The sampler converts the pattern's millimetres and the fabric's
display units to SI once: m, kg/m², N/m, N·m. The solver holds float32 positions in a
garment-local frame whose origin is the centre of the starting garment's bounding box; it reports
world positions. Spike A2 showed that float32 one metre from the origin moves the 2.5 mm cantilever
from −1.8% to −7.8% error.

**Material (D6), per element.**
- Membrane: an orthotropic energy per triangle in the piece's warp and weft frame (the warp is the
  grainline, FR-PAT-08): warp stretch, weft stretch and shear stiffness, each in N/m times the
  rest area, with compression scaled by the fabric's compression ratio.
- Bending: a hinge energy per interior edge, ½ k (θ − θ₀)², with k from the warp and weft bending
  stiffness interpolated by the edge's direction in the grain frame, or by the explicit bias value
  where the fabric has one, plus the bend-angle stiffening factor. k is scaled with the hinge's
  geometry so that the discrete energy converges to the plate energy under refinement (Spike A2:
  the checkerboard's error grew from −2.2% to −6.9% as the cell halved with a fixed mapping).
- Damping: the fabric's internal damping, as a Rayleigh term on the elastic Hessian, plus
  mass-proportional global damping from the step settings. Air drag acts along each triangle's
  normal velocity.
- Strain limit (FR-SIM-09): a stiff energy that turns on beyond the fabric's strain limit on each
  triangle's principal stretch.
- Density and thickness come from the fabric. Thickness is the collision offset.
- Per-element values sit in plain arrays (`ElementParams`), so painted maps (M4) patch buffers
  without rebuilding (`updateParams`).

**Construction.**
- **Seams and darts** (FR-SEW-05): every mesher vertex pair is a zero-rest-length sewing spring
  while draping. A welded seam also gets hinges across it, built from the triangles on its two
  sides, so bending is continuous; when a welded pair closes (within 0.1 mm), the spring stiffens to
  hold it shut. The topology never changes at run time.
- **Pins and tacks** (FR-SEW-09): user data refers to pattern geometry (D8): a piece UUID and a
  pattern-space point in mm. At build time each one is bound to the barycentric point of the
  triangle that contains it. Pins hold to a world point; tacks join two such points with a spring.
- **Body** (FR-SIM-03): a static triangle mesh is turned into a signed distance field on a grid.
  Contact is a penalty energy on vertices closer than the thickness, with Coulomb friction
  linearised over the step, as in VBD.

**The step.**
- Implicit Euler, minimised by Gauss–Seidel VBD over a vertex colouring: vertices of one colour
  share no element, so each colour runs in parallel. Chebyshev acceleration is optional.
- The CPU solver runs each colour over a fixed partition of vertices on a fixed number of threads.
  No result depends on thread timing, so a run is bit-reproducible for a given thread count
  (NFR-QUAL-03).
- The GPU solver runs the same algorithm in WGSL in float32 and agrees with the CPU within each
  scene's stated tolerance (NFR-QUAL-04).

**Quality presets (FR-SIM-08).** Each preset sets the particle distance, substeps, iterations and
Chebyshev ρ. **Fine** uses the accurate setting, 10 × 20 with ρ = 0.95, and so do the virtual
swatch tests that NFR-QUAL-01 and 02 check. **Draft** and **Normal** are tuned during M2 for
interactive draping, and their values are recorded in `docs/formats/project.md`. The advanced
panel (FR-SIM-02) can override any preset value.

**Fallback (FR-SIM-11).** If no adapter is found, or the GPU solver fails to build, the app and the
CLI use the CPU solver and say so. The user can also choose the CPU solver directly.

## Consequences

- Interactive Draft and Normal drapes are not held to the 10% cantilever accuracy. The fabric's
  measured behaviour is checked at Fine, where the virtual swatch tests run.
- Keeping topology fixed at run time makes welding cheap and keeps the GPU buffers static.
  Remeshing with state transfer comes in M3 (FR-SIM-07).
- Cloth–cloth and self-collision are M3. The colouring and the contact energy leave room for them.
- A learned solver (Spike E) or a global solve could replace VBD later behind `ISolver`. Either
  would amend D5.
