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
- **BF:** a body vertex against a cloth triangle, one pair for each layer of cloth on it.

Planes and spheres stay analytic. The body distance grid leaves the solver: the body is a
kinematic triangle mesh whose positions the caller may update every frame.

**Detection:**
- A uniform hash grid of the cloth and body triangles and the cloth edges, rebuilt at the start
  of every substep and again every `StepSettings::collision_period` iterations (0 = once per
  substep).
- Each pair is found within a query radius `r_q`.
- Pairs that share a vertex are skipped. Sewn vertices count as the same vertex: a union-find
  over the sewing pairs, so closed seams do not repel themselves.
- Nor do two vertices on opposite sides of one seam or dart (each sewing pair carries its seam's
  number), while either is still more than `r_min` from the vertex it is sewn to and has never
  latched closed (a welded seam latches at 0.1 mm, until a caller writes its
  vertices more than 1 mm apart): both sides lie along the seam's line, and an eased or gathered side slides along the other side's line on its
  way to its partner. The exclusion stops at the seam: cloth joined to it only through another
  seam, such as a lining's side seam and the shell's side seam joined by the hem seam, collides as
  usual, except at the corners sewn by both. Nor does it cover a seam between layers: a lining's
  edge lies along its shell's from the start and nothing slides, and with the exclusion an edge at
  the jacket's hem crossed the lining in the first frame and was held there once the seam closed.
- Excluding more lets cloth through. Skipping every pair at a junction node's seams let the
  T-shirt's sleeve head pass through the shoulder near the underarm and catch there, holding the
  shoulder seam 44 mm open. Skipping pairs on the same side of a seam let the end of the lined
  jacket's shoulder edge fold through its own neckline at the corner they share; the fold held the
  neck point 25 mm open. Skipping pairs across a seam that has closed let the lining and the shell
  pass through each other in the row of triangles along the front edge. Judging by distance alone
  let a shut armhole of the shirt cross itself when the jacket landing on it jolted it open.
- While a seam is open its two sides can still hook through each other, and contact alone would hold
  them so for good: about one arrangement of the shirt in three kept a hook at an armhole or the
  collar. So each detection also looks for cloth edges that pass through a triangle of their own
  layer, or of any layer across a seam they lie on. The vertices of such edges and triangles make no
  pairs with each other, and each edge is moved along the triangle, with the constant force `k r_min`,
  the way that shortens the line in which the two sheets cross (Volino and Magnenat-Thalmann,
  "Resolving surface collisions through intersection contour minimization", 2006). In the middle of
  a sheet the triangles on either side of the edge pull against each other; where the line ends, on
  a border, nothing does, so the line is drawn in from its ends until it is gone. No side has to be
  known. Two halves laid up to 100 mm over each other at their seam and tilted through each other
  come apart and close (`tests/scenes/collision_test.cpp`); without it each of them stays hooked.
- Weaker cures failed. Dropping the pairs without the pull let the shirt's hook grow from 2 crossings
  to 6. Pulling the crossed edges over the nearest border of the other cloth, and dropping only
  pairs with a sewn vertex, cured the shirt, but none of the halves.
- An edge lying in a triangle's plane, to within 1e-4 of its length, does not count as passing
  through it. In flat cloth every neighbouring edge does, and float32 rounding alone put some of them
  through: on the GPU, cloth sliding down a slope was held by its own false crossings and went
  20 mm instead of 267 mm.
- Between layers, cloth that crosses is sorted by its layers' order instead (below): which side it
  belongs on is known there, and may be the far one.
- A contact on a shared edge or corner is found from every triangle there, and counts once: for the
  lowest-numbered of them the vertex makes pairs with. It has to be one of those. Counting it for the
  lowest-numbered triangle of all lost the contact when that was the vertex's own: a triangle at
  the end of a folded shoulder seam was pressed flat, its corner reached the far edge with no
  force against it, the motion bound there went to zero, and the seam stood 150 mm open for good.

**Contact distance:**
- Cloth–cloth: `r = max((t_a + t_b) / 2, r_min)`, where t is the fabric's thickness (D7) and
  `r_min = 0.5 mm` is a solver setting.
- Cloth–body: `r = max(t, r_min)`.

**Energies.** Each pair with distance d < r takes `E = ½ k_c (r − d)²`, Gauss–Newton Hessian
`k_c n nᵀ` on each vertex involved, weighted by its barycentric or segment coefficient. Its
friction is lagged IPC friction with the cloth–cloth or cloth–body µ, as for colliders in M2. Body
friction acts on the velocity relative to the body surface, which the solver interpolates between
the previous and the new body positions over the substeps.

Between cloth and cloth that energy holds only down to half the contact distance, `τ = r / 2`.
Closer, the force is `k_c τ² / d` and its slope `k_c τ² / d²`, the logarithmic barrier of Offset
Geometric Contact (Chen et al. 2025), continuous in force at τ and carried on in a straight line
below `r / 100` so that its stiffness stays finite. The quadratic alone gives at most `k_c r`, 5 N,
even at zero gap. Cloth pressed harder closed to nothing, and there the motion bounds below, being
proportional to the gap, let it move no more: in the shirt under the jacket, about 20 vertices
squeezed between body and jacket stood still in space while the arm rose 14 mm through them every
half second, and up to 235 vertices ended inside the body. With the barrier none does. Body pairs
keep the quadratic: they are signed, have no bound, and must push from the inside too.

Cloth against cloth of another layer takes `3 k_c`, in both laws. The bounds let a squeezed layer
move 0.4 of its gap at a time, so the gap that a given pressure leaves decides how fast layers can
follow the body. A ball pressed down into three stacked sheets sank 50 mm through them at `k_c`, and
stays within 1 mm of the surface at 3, 5 and 10 times it; under a jacket, shirt sleeves still sank
into a moving arm at twice. Within a layer it stays `k_c`: at three times it, two halves that start
100 mm through each other could no longer close their seam.

**Signed and one-sided pairs:**
- **VB** uses the signed distance to the nearest body feature, with the sign taken from its
  angle-weighted pseudo-normal (Bærentzen and Aanæs 2005). The query reaches
  `depth_body = 20 mm` inside, so a vertex pushed in by a moving limb comes back out.
- **BF** makes a pair with the nearest cloth triangle of each layer within reach. Taking the nearest
  of all held up one layer: once the inner of two gave a little, the outer was the nearer, every
  body vertex went over to it, and the inner sank in with only its own vertices (VB) to hold it.
  The shirt's sleeves went 34 mm into the arms under the jacket that way. Taking the innermost
  alone made it carry the outer layers' load, which closed the gaps between them. Taking every
  triangle that faces the vertex gripped one layer several times over, and trousers settled with
  creases the fit report names.
- **BF** pushes the cloth triangle out along the body vertex's normal. It acts only while the
  body vertex's closest point lies inside the triangle: near a cloth edge the direction to the
  closest point turns sideways and pushed a draped poncho slowly off the shoulders. Contact at
  cloth edges and corners is left to VB.
- **VF between pieces of different layers** is one-sided: the higher-layer vertex must be on the
  outer side of the lower-layer triangle, to a depth of `depth_layer = 10 mm`. This is the
  layer-ordered push-out of FR-SIM-05. It acts all the time, so layers stay ordered.
- The outer side is the side away from the body, not the side the triangle's normal points to.
  The pattern's anticlockwise winding (ADR 0005) gives a piece's right side, and a piece can be
  placed wrong side out: a knife pleat's under layer, a facing, a piece the student turned over.
  Taking the normal as the outside there makes the rule contradict itself (each layer belongs
  under the other), and the layers pass through each other at once: the pleated skirt crossed
  1662 edge-triangle pairs in its first frame, every pleat's face through its under layer. So
  each piece has a **facing**, +1 or -1: the sign of the sum, over its triangles, of the
  triangle's area vector dotted with the body's outward direction at its centre (from its
  closest point on the body, reversed inside it). The solver sets it once per build, from the
  first body it is given and the cloth as it then is, so a body that moves later does not turn a
  piece over; without a body mesh, or with every piece on one layer, every facing is +1. Each
  triangle's normal is taken times its piece's facing wherever the side is judged.
- The side is taken from the cloth's pseudo-normal at the closest feature, as VB's is from the
  body's: the face normal on the face; on an edge, the sum of the unit normals of the two
  triangles sharing it (the face's alone on the border); at a corner, the unit normals of the
  triangles round it weighted by their angles. A face normal alone is wrong for a vertex beyond
  a sharp fold of the other layer: there its closest point is on the fold's edge, and the two
  triangles sharing that edge disagree about its side. Which of the two counted was decided by
  rounding (they are equally near; one of them carries the pair). On the GPU, a vertex lying
  on a fold of the lower layer was so taken to be on the wrong side, freed, and pushed through
  the fold by that pair; the fold then stood through the upper layer for good, every
  vertex round it on the right side of its nearest triangle. The pseudo-normal gives the same
  side from either triangle.
- Only a vertex's **nearest** triangle of another layer is one-sided; its other pairs with other
  layers are unsigned. The pseudo-normal gives the side of the closest point of the whole cloth,
  not of any triangle nearby: for a vertex beside a triangle, past the end of a layer or round a
  corner of the pleat stack, that triangle's normal says nothing, and taken one-sided to the
  10 mm depth it pushed the vertex through the layer. Three pleats of the knife-pleated skirt
  crossed 776 edge-triangle pairs in 40 frames that way, none with every piece on one layer.
- Nor is the nearest pair one-sided when its closest feature is on the cloth's border (an edge
  held by one triangle, or a vertex on one: the vertex is beside the cloth, not over or under
  it), or when a seam joins the vertex to cloth of another layer nearer still. A pleat's folds
  are seams between layers, and the triangles at a seam make no pairs with the vertices sewn by
  it (above), so for a vertex at the seam the nearest triangle that does is a row further in, and
  its side means nothing.
- Same-layer VF and all EE pairs are unsigned.
- At each detection a vertex is **on the wrong side** when its one-sided pair says so and it
  started on one. Contact lets nothing through, so any other vertex on the wrong side came round
  an edge of the cloth. It keeps plain contact and goes back the same way: freed, it was pulled
  through the cloth instead. In the lined jacket, sleeves that came over the lining's edge at the
  armhole crossed it like that.
- Cloth that started there is also free while it still crosses the other layer: detection first tests
  its edges against the other layers' triangles, and the vertices of each pair that crosses drop
  their plain contact with other layers and their edge pairs, keeping the one-sided pair. Two layers
  changing places can hook through each other like linked tents, every vertex on the right side of
  the triangle nearest to it; plain contact then held the hook for good. A sheet pushed out over
  another stayed hooked from four of five starts a float32 step or two apart, and from none of eight
  with this rule. The test runs only while some vertex started astray.
- Which vertices started there is judged once for each set of positions the solver is given, from
  the closest point of all the other layers' cloth, however far. A vertex beside that cloth goes
  with most of its piece. A piece that passes through no cloth of a layer lies wholly on one side
  of it, so there most of the vertices nearest to that layer decide for all of them. Judged one by
  one, eight vertices near a fold of the pleated skirt, pushed into the body and pulled out, were
  nearest to the next pleat's under layer and read as astray; set free, they passed through it in
  the first frame and 18 crossings stayed. The mark stays: clearing it once a vertex was seen on the right side
  stranded a sheet half through the one it had to pass, with 318 crossings.
- A wrong-side vertex's one-sided pair
  then does not limit its bound, its other pairs with other layers are dropped, and edges through
  it make no EE pairs with other layers, so it is free to cross back. Between vertices on
  the right side, pairs across layers limit the bounds like any other, so ordered layers never
  pass through each other, edge through edge included.

**Conservative bound.**
- At each detection, vertex i gets a reference move p_i: at the start of a substep its inertial
  prediction `h v_i + h² g` when that is at least a third of the base query radius below, else
  zero; later detections in the substep use zero. A slow vertex, often one in contact, so keeps
  zero, and the bound never drags it along a prediction that contact forces would stop.
- In a step in which the body moves, the reference is `min(1, 20 u) h v_i + min(1, 3 u) h² g`
  instead, with u the length of `h v_i` over the base query radius: the bound goes along with cloth
  that is carried, however slowly. Until 0.1.1 it did not. In the small substeps of a walk most of
  the cloth counted as slow, and its layers were held back by a part of their gap while the walker
  went on: two sheets 1 mm apart, pushed off at 0.2 m/s with nothing near them, went 46 mm where 73
  were due and crumpled by 28 mm. Now they go 73 mm and stay flat
  (`tests/scenes/analytic/moving_test.cpp`).
- On a still body the first rule stays. With the second, garments hung otherwise and took longer to
  rest (the T-shirt 272 frames and not 160, the lined jacket 480 and not 315), and a sleeved
  starter block had a fit fault of 5.6 times the threshold.
- The query radius is `r_q,i = max(2 max(t, r_min), ½ mean edge) + 3 |p_i − p̄|`, where p̄ is the
  cloth's mean reference: it covers the vertex's move relative to the rest of the cloth, so cloth
  that falls as one keeps small queries.
- A same-layer pair (i, j) is found when its distance d < r_q,i + r_q,j. Its spread s is the
  largest difference between the reference moves of its two sides. Where s > d / 2, every vertex of
  the pair takes p̄ as its reference instead, until no pair is left so.
- Each vertex gets `b_i = γ min(r_q,i, d − s)` over its pairs, γ = 0.4. After each vertex solve its
  departure from (position at detection + r_i) is clamped to b_i. A found pair then closes by less
  than 2γ d; an unfound one by less than (γ + ⅓)(r_q,i + r_q,j), less than its distance. So no two
  cloth primitives cross between detections and no continuous collision detection is needed.
- Once clamps have bitten on a hundredth of the vertices (at least one), the next iteration
  detects again from the current positions (as in Offset Geometric Contact, Chen et al. 2025), so
  the bound limits the move between detections, not the move in a substep. Fewer clamped vertices,
  typically ones resting in contact, stay within their bounds until the next substep.
- A found pair that cannot close to its contact distance within the bounds limits them but is not
  kept as a contact pair.
- An open sewing pair pulls with at most `sewing_force` = 3 N (`ConstraintSet`), less than one
  cloth contact's 5 N at zero gap. Uncapped, the shirt's collar seam, 120 mm open, pulled 120 N
  and pressed a fold of the front between it to zero gap; the bound, proportional to the gap, fell
  to 1e-17 m and froze 31 vertices for good. Within the cap the pair is a stiff spring (1e4 N/m):
  at 1e3 N/m the tension round the shirt's underarm held its four corners 1 to 2 mm apart.
- Body pairs are not in the bound: the body is kinematic and handled by the signed VB depth, whose
  query adds three times the vertex's own predicted move. Nor are a wrong-side vertex's pairs
  with other layers (above).
- A vertex's Hessian takes each pair's stiffness times the number of the pair's vertices in its
  colour: they are solved at once, each as if the others stood still, and would otherwise
  together overshoot the gap.

**A body that walks (FR-MOT-06, added in M6).** A leg or a hand passes the cloth at up to 7 m/s, 80 mm in one
of Draft's three substeps, while VB reaches 20 mm into the body. Whatever the body overtook by more was let go inside it
and stayed there: on the walking circle skirt 140 vertices of 2584, up to 92 mm deep. Five changes, none of
them to the contact itself:
- A step takes more substeps than asked for when the body is fast: as many as keep every part of it that
  is near the cloth, before or after the step, from moving more than 10 mm in one, half VB's reach. Near is in the same or
  the next cell of a 100 mm grid. `SolverStats::substeps` reports it. A step in which the body is still, or
  fast only far from the cloth, is as before.
- Nor may it move more than 0.15 mm in one iteration of a substep, 1.2 mm in Draft's eight. A leg that swings into
  folds has to move all of them, and the motion bounds let each give way in an iteration only by a part of the
  gap to the next. The body outran them, and once 20 mm of it were through, contact no longer saw them: a dress to
  the knee was up to 90 mm deep in the thighs for seconds on every walk, while without self-collision it never was. At
  0.3 mm it was still up to 31 mm deep for a few frames, at 0.2 mm 4 mm for one, at 0.15 mm nowhere. More
  iterations do as well as more substeps, stiffer contact and a faster solver do not. A frame of the walk takes
  about half as long again.
- A frame in which cloth still goes in is taken again. A loose fold caught between a thigh and the taut skirt
  round it is several layers at once, all of which have to move before the leg can, and in the confident walk's
  turn 124 vertices were up to 70 mm deep for 18 frames. Reaching deeper than 20 mm did not help: the fold was
  pushed out against the cloth closed over it, and stayed. So `motion::Carrier` looks for vertices that a frame
  has put more than 1 mm into the body, sets the solver back to the frame before, and takes the frame once more
  with the body's moves four times smaller (`StepSettings::body_steps`), and if that does not help, sixteen
  times. At twice smaller from the same frame up to 11 vertices still went in for four frames; at four times none
  did, but the angry walk needed sixteen. Only the frames that need it cost more. The shirt under the jacket needs
  it too: as the arms came down, its sleeve went up to 36 mm into the forearm, and with smaller steps it stayed
  out.
- Tacks to the body are carried by it: `hold_to_body` fixes each to the nearest point of the body the garment
  was made for, and both solvers move it with the body in every substep. Held at a point in the room, the skirt's
  waist was left behind and pulled 65 mm into the back.
- The body must leave room for cloth where its parts meet, which is for whoever moves it: retargeting swings
  the arms clear of the trunk (docs/formats/motion.md). Where a body overlaps itself no place is outside
  it, and cloth caught there stayed 10 to 50 mm deep whatever the substeps.

**Determinism (NFR-QUAL-03).**
- Contact couples vertices that the mesh colouring treats as independent.
- Within a colour, every vertex reads the positions committed before the colour started, and
  writes its result to a staging buffer that is committed when the colour ends. Contact is
  therefore Jacobi within a colour and Gauss–Seidel between colours, and the CPU result does not
  depend on thread timing.
- The GPU solver does the same, so the parity tolerance (NFR-QUAL-04) does not have to absorb
  races.

**Pull out of the body (FR-SIM-05):**
- An explicit pass (`sim::pull_out_of_body`), run when a simulation starts in the app and in
  `fuail-cli simulate`, never on a live update that keeps the garment's state (FR-SIM-07).
- Inside is decided by the generalised winding number of the body mesh, M2's robust test,
  evaluated per vertex instead of on a grid.
- Each vertex has an offset: its cloth–body contact distance r, plus its piece's layer
  (FR-SEW-10) times a layer gap of twice the garment's largest r. Its height h is its signed
  distance less its offset; D is the deepest shortfall, the largest −h.
- Every vertex with h < D has a lift of (D − h) / 2 along the direction from its nearest surface
  point, outwards: heights from −D to D are squeezed into 0 to D. Every vertex then moves by the
  lifts averaged over a ball of radius 8 D round it (weight (1 − r²/ρ²)²), and the pass repeats
  with the new D until every vertex is within 1 µm of its offset or above it (at most 32
  passes). The averaged move changes slowly over the cloth, so the flat triangles between the
  moved vertices keep their order: a higher layer stays over a lower one, and a piece stays over
  another of its own layer. A garment with nothing below its offsets does not move. The energies
  then restore the cloth.
- Why averaged: the lifts alone change direction wherever the nearest surface point jumps, and
  size wherever the cloth meets the body at an angle. Pieces that start fractions of a
  millimetre apart (the pleats' faces, pushed in along their own normals, overlap at the
  corners about 0.25 mm apart) then cross: moving each vertex by its own lift left the
  knife-pleated skirt with 368 crossings, averaging the directions alone over 2 D with 268,
  averaging the lifts over 2 D with 57, over 8 D with none.
- Rejected: moving each inside vertex to the nearest surface point plus one clearance. It
  flattens everything inside onto one surface: the knife-pleated skirt (three layers) came out
  with about 15,000 cloth crossings. A clearance that grows with the layer fixes layer order but
  still flattens pieces of one layer that a push stacks (the pleats' faces, pushed in along their
  own normals, overlap at the corners: 1,268 crossings), and a depth threshold lets a lower layer
  pulled from deep inside land outside a higher one left a little way in.

**Detection on the GPU** uses the same hash grid, built by counting sort with atomics. Each
vertex keeps a fixed-capacity pair list, and overflow is counted and reported in
`SolverStats::pair_overflow`. Where the GPU solver differs from the CPU one:
- The grid is loose: each item is filed once, in the cell of its box centre, and a query widens
  by the largest item half-size of its kind.
- Candidate pairs go to a record buffer of at most one storage binding (128 MB), up to 1024 per
  vertex; the folded strip and the two sheets peak at about 160 per vertex. Each vertex lists at
  most 96 kept pairs: two sheets in contact gave some vertices more than 32, and a lined jacket
  closing over a draped shirt more than 64, which left up to 611 pairs of a frame out.
- Atomics append in an arbitrary order, so each vertex's list is sorted by pair content before it
  is used, and the result does not depend on thread timing.
- Records are appended as they are found, so a vertex's one-sided pair is known only once its
  search ends. The vertex then stores that record and its wrong-side flag, and a pass over the
  records settles the rest: its other pairs with other layers become unsigned, or are dropped
  when it is on the wrong side. Each piece's facing and each corner's border flag ride in spare
  bits of the triangle's flags.
- The spread fallback runs as up to four Jacobi passes; a pair still too close after the fourth
  gives every vertex the common move.
- A later detection in a substep keeps each vertex's query radius from the substep start, where
  the CPU solver searches the base radius. The larger radius is still conservative; with the
  base radius the GPU's two-sheet layer scene re-crossed from one of four nudged starts and the
  poncho on the body did not come to rest, for a reason not yet found.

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
