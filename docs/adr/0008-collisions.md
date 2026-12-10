# ADR 0008: Cloth–cloth, self and moving-body collision

- **Status:** accepted (2026-12-10)
- **Relates to:** D5, D6, D7, FR-SIM-03, 04, 05, FR-SEW-10, NFR-QUAL-03, 04, NFR-PERF-01,
  PRD R1, ADR 0004

## Context

M2 collides cloth vertices with planes, spheres and a body distance grid built once from a static
mesh. M3 adds:
- cloth–cloth and self-collision (FR-SIM-04);
- layers (FR-SEW-10);
- recovery from interpenetrated starts (FR-SIM-05);
- a body that moves (the layer criterion moves the avatar's arms).

M2 also left two faults:
- body triangles cut between cloth vertices (skin shows at the shoulders at 20 mm);
- the 5 mm grid cannot resolve fingers.

Rebuilding a 5 mm grid every frame for a moving body is too slow. The VBD paper (Chen et al.
2024) and Newton's VBD solver handle cloth contact with penalty energies on proximity pairs, plus
a per-vertex displacement bound that stands in for continuous collision detection.

## Decision

**One proximity system** handles all contact with triangle meshes, on both solvers:
- **VF:** a cloth vertex against a cloth triangle.
- **EE:** a cloth edge against a cloth edge.
- **VB:** a cloth vertex against a body triangle.
- **BF:** a body vertex against a cloth triangle.

Planes and spheres stay analytic. The body distance grid leaves the solver: the body is a
kinematic triangle mesh whose positions the caller may update every frame.

**Detection:**
- A uniform hash grid of the cloth and body triangles and the cloth edges, rebuilt at the start
  of every substep and again every `StepSettings::collision_period` iterations (0 = once per
  substep).
- Each pair is found within a query radius `r_q`.
- Pairs that share a vertex are skipped. Sewn vertices count as the same vertex: a union-find
  over the sewing pairs, so closed seams do not repel themselves.

**Contact distance:**
- Cloth–cloth: `r = max((t_a + t_b) / 2, r_min)`, where t is the fabric's thickness (D7) and
  `r_min = 0.5 mm` is a solver setting.
- Cloth–body: `r = max(t, r_min)`.

**Energies.** Each pair with distance d < r takes `E = ½ k_c (r − d)²`, Gauss–Newton Hessian
`k_c n nᵀ` on each vertex involved, weighted by its barycentric or segment coefficient. Its
friction is lagged IPC friction with the cloth–cloth or cloth–body µ, as for colliders in M2. Body
friction acts on the velocity relative to the body surface, which the solver interpolates between
the previous and the new body positions over the substeps.

**Signed and one-sided pairs:**
- **VB** uses the signed distance to the nearest body feature, with the sign taken from its
  angle-weighted pseudo-normal (Bærentzen and Aanæs 2005). The query reaches
  `depth_body = 20 mm` inside, so a vertex pushed in by a moving limb comes back out.
- **BF** pushes the cloth triangle out along the body vertex's normal.
- **VF between pieces of different layers** is one-sided: the higher-layer vertex must be on the
  outer side of the lower-layer triangle (the pattern's anticlockwise winding gives the outer
  normal, ADR 0005), to a depth of `depth_layer = 10 mm`. This is the layer-ordered push-out of
  FR-SIM-05. It acts all the time, so layers stay ordered.
- Same-layer VF and all EE pairs are unsigned.

**Conservative bound.**
- Each cloth vertex i gets a bound `b_i = γ d_i`, γ = 0.4, at each detection. d_i is the smallest
  distance from i, its edges and its triangles to the non-adjacent cloth primitives found, capped
  at r_q.
- After each vertex solve, its displacement since the detection is clamped to b_i. Between
  detections no two cloth primitives can cross, so no continuous collision detection is needed.
- Body pairs are not in the bound: the body is kinematic and is handled by the signed VB depth.

**Determinism (NFR-QUAL-03).**
- Contact couples vertices that the mesh colouring treats as independent.
- Within a colour, every vertex reads the positions committed before the colour started, and
  writes its result to a staging buffer that is committed when the colour ends. Contact is
  therefore Jacobi within a colour and Gauss–Seidel between colours, and the CPU result does not
  depend on thread timing.
- The GPU solver does the same, so the parity tolerance (NFR-QUAL-04) does not have to absorb
  races.

**Pull out of the body (FR-SIM-05):**
- An explicit pass, run when a simulation starts and on demand, for cloth vertices more than
  `depth_body` inside the body.
- Inside is decided by the generalised winding number of the body mesh, M2's robust test,
  evaluated per vertex instead of on a grid.
- It moves each such vertex to the nearest surface point plus r along the pseudo-normal; the
  energies then restore the cloth.

**Detection on the GPU** uses the same hash grid, built by counting sort with atomics. Each
vertex keeps a fixed-capacity pair list (32), and overflow is counted and reported in
`SolverStats`.

## Consequences

- `ColliderSet::body` changes from a grid to a body mesh with updatable positions; the M2 grid
  code is reduced to what the pull-out pass and the test harness need (winding number and exact
  signed distance). Tests that checked "no vertex inside" through the grid use the exact test.
- Cloth triangles can no longer pass through bony features between their vertices (BF), which
  fixes the shoulder and finger faults recorded in M2.
- Cost grows with the number of contacts; NFR-PERF-01 with self-collision is measured on the GPU
  solver, and on T1 by the owner. Draft quality may switch self-collision off (PRD R1).
- `r_min` is a solver floor below the thickness of the thinnest fabrics (chiffon 0.08 mm). It
  keeps the displacement bound from freezing sliding layers. The owner may revisit it.
