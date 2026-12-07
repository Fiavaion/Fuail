# Spike A4: patch Gauss–Seidel VBD, one dispatch per iteration (M0)

**Question.** Spike A3 (`spike-a3-dispatch.md`) cut VBD to one dispatch per iteration with
Jacobi iterations. That removed the dispatch cost, but Jacobi needs about twice the iterations
of Gauss–Seidel. Its gate setting costs 44–51 ms per frame at 30k vertices on the development
laptop, against 16.7 ms.

Can VBD keep Gauss–Seidel's convergence and still do one dispatch per iteration, by solving
colour by colour inside patches of the mesh? The product owner chose this option (A3 option 4)
on 2026-12-07.

Same throwaway code as Spikes A to A3 (`tools/spike_a/`, TD-001).

## Pre-registered criteria and decision rule

Written before any measurement (2026-12-07). The scenes, the material model and checks 1 to 4
are A2's and A3's, unchanged:
- **Check 1:** the corrected cantilever at the 5 mm and 2.5 mm grids, with the rest test and the
  creep check.
- **Check 2:** the 30k-vertex drape for stability.
- **Check 3:** GPU against CPU parity.
- **Check 4:** mean wall time per frame on the development laptop.

Start mode is previous-position only, as in A3.

### Method: patch Gauss–Seidel

The mesh is cut into patches. One patch is one workgroup, and one VBD iteration is one dispatch.
- **Inside a patch:** vertices are solved colour by colour, using the mesh's existing colouring.
  A workgroup barrier separates the colours, so each vertex sees its neighbours' new positions
  (Gauss–Seidel).
- **Across patches:** a vertex reads a neighbour in another patch from a copy of the positions
  frozen at the start of the iteration (Jacobi). So the result does not depend on the order in
  which workgroups run, and the CPU can reproduce it.
- **Chebyshev acceleration** is applied to each patch's vertices once its last colour is done, as
  in A2: xₖ = ωₖ (x̂ₖ − xₖ₋₂) + xₖ₋₂, where x̂ₖ is the Gauss–Seidel result.

On the GPU each iteration reads one position buffer and writes the other (ping-pong, as in A3).
So one frame is S × (N + 2) dispatches, and N must be even. The CPU version does the same
arithmetic in the same order.

**Patches are square tiles in the rest plane, aligned with the origin.** A tile's side is
round(√P) grid cells, so a full tile holds about P vertices. The spike's cloth is flat at rest,
so the rest x and y serve as pattern coordinates. In the product, patches would come from the
pattern-space coordinates every mesh vertex carries (D8).

The workgroup has at least as many threads as the largest colour in any patch, rounded up to a
multiple of 32 and capped at 256. So, up to that cap, each thread solves at most one vertex per
colour.

**Settings.** S ∈ {1, 2, 5, 10} × N ∈ {10, 20, 40} × ρ ∈ {0, 0.90, 0.95, 0.99} × P ∈ {16, 64,
256, 1024}, with the full step (no under-relaxation, γ = 1). One setting is (S, N, ρ, P), used
unchanged at both grids.

**A limit of check 1, stated up front.** The cantilever's free part is small: 9 cells long at
the 5 mm grid and 17 at the 2.5 mm grid (about 43 mm), and 25 mm wide. The strip is centred on
y = 0, which is a tile edge, so every tiling also cuts it along its centre line. The free part
falls into these patches (tile columns along the strip × rows across it):

| P | Tile side | 5 mm grid | 2.5 mm grid |
|---|---|---|---|
| 16 | 4 cells | 6 (3 × 2) | 20 (5 × 4) |
| 64 | 8 cells | 4 (2 × 2) | 6 (3 × 2) |
| 256 | 16 cells | 2 (1 × 2) | 4 (2 × 2) |
| 1024 | 32 cells | 2 (1 × 2) | 2 (1 × 2) |

The strip bends along its length, so the patch edges that matter most for check 1 are the ones
across it. At P = 256 there is one at the 2.5 mm grid and none at 5 mm; at P = 1024 there are
none. So at those sizes check 1 mostly tests plain Gauss–Seidel. The 30k drape has 36 to about
1,900 patches, and only check 2 covers its patch edges. A unit test pins the counts above.

*Amended before any measurement (2026-12-07):* the first version of this paragraph counted
tile columns only and missed the cut along the centre line.

### Decision rule

1. **Candidates.** For each P, the candidate is the setting with the fewest dispatches per frame
   that passes check 1 at both grids and check 2. Settings are tried in order of dispatches, and
   ties go to the smaller worst error in check 1.
2. **The gate setting** is the fastest candidate in check 4 at 30k vertices: the mean of two
   runs. Check 3 must pass at the gate setting.
3. **Decision on the gate setting:**
   - **At most 16.7 ms per frame:** patch Gauss–Seidel VBD is recommended, pending the same
     number on T1.
   - **Over budget:** no further kernel work in this spike, because A3 showed that kernel
     tuning did not move the number. The report gives the nearest misses with their times, and
     returns to the product owner with A3's options 1 to 3.
4. **No candidate at γ = 1:** the sweep is repeated once at γ = 0.7, the step scaled as in A3.
   Then steps 1 to 3 apply. If there is still no candidate, the report gives the nearest misses
   and returns to the product owner.

Timings come from the development laptop (RTX 3080 Laptop GPU) and are indicative; the gate
number still needs T1.

## Answer, in short

**Patch Gauss–Seidel is accurate and stable, but no faster than plain Gauss–Seidel, and about
4× over budget. D5 goes back to the product owner, who decided on 2026-12-07 to choose after
timing on T1.**
- **A gate setting exists:** P = 256, 10 substeps × 20 iterations, ρ = 0.95. That is the same
  S, N and ρ as A2's Gauss–Seidel gate setting. It is accurate at both grids (−1.9% and
  −3.2%), stable on the drape, and matches the CPU. But at P = 256 the cantilever has almost no
  patch edge across it (none at 5 mm, one at 2.5 mm). Where edges do cross it (P = 16 and 64),
  10 × 20 creeps and fails, and twice the iterations are needed.
- **Timed side by side with the other variants:** at the gate settings it costs the same as
  plain Gauss–Seidel (57–67 ms against 57–68 ms per frame at 30k on the development laptop),
  while Jacobi is the fastest (45–60 ms). All three are far over 16.7 ms.
- **One dispatch per iteration bought nothing at the gate setting.** Our interpretation, not a
  measurement: the cost is not the dispatches themselves but the seven colour phases that
  depend on each other, each too small to fill the GPU. Low occupancy (about 120 workgroups of
  64 threads at 30k) may also contribute; the two were not separated.

Measured 2026-12-07 on the development laptop (RTX 3080 Laptop GPU, D3D12 through Dawn),
Release build. T1 numbers are still needed.

## Results

### Check 1, accuracy: Gauss–Seidel's settings pass

The sweep ran 192 settings at each grid: 384 runs on the CPU solver. These pass at both grids
(the fewest dispatches first for each P):

| P | S × N | ρ | Dispatches | 5 mm | 2.5 mm |
|---|---|---|---|---|---|
| 16 | 10 × 40 | 0.90 | 420 | −2.0% | −4.3% |
| 16 | 10 × 40 | 0.95 | 420 | −2.1% | −5.4% |
| 64 | 10 × 40 | 0.90 | 420 | −1.9% | −4.5% |
| 64 | 10 × 40 | 0.95 | 420 | −2.1% | −5.7% |
| 256 | 10 × 20 | 0.95 | 220 | −1.9% | −3.2% |
| 256 | 10 × 40 | 0.90 | 420 | −2.1% | −4.6% |
| 256 | 10 × 40 | 0.95 | 420 | −2.2% | −5.8% |
| 1024 | 10 × 20 | 0.95 | 220 | −1.9% | −3.6% |
| 1024 | 10 × 40 | 0.90 | 420 | −2.1% | −4.9% |
| 1024 | 10 × 40 | 0.95 | 420 | −2.2% | −6.0% |

- **Small patches need twice the iterations.** At P = 16 and 64, 10 × 20 at ρ = 0.95 is within
  10% at both grids (−2.5% and −3.0% at 2.5 mm) but creeps in the 5 s creep check. One
  interpretation: Jacobi coupling across the patch edges slows convergence, as in A3. But at
  P = 256 the 2.5 mm strip also has one edge across it and passes, so the effect is not simply
  "any edge fails".
- **ρ = 0.99 never comes to rest** (all 96 runs). With Jacobi in A3 it was the best value.
- **Nearest misses** (within 10% at both grids, but at 2.5 mm not at rest or creeping), for
  example: 2 × 40, 5 × 20 and 10 × 10 at ρ = 0.95, at every P; 5 × 40 at ρ = 0.9 or 0.95, at
  every P (creeps at 2.5 mm).

### Check 2, stability: passes

30k-vertex drape on the GPU, 10 s simulated, at each P's candidate:

| P | S × N | ρ | Worst strain | Stable |
|---|---|---|---|---|
| 16 | 10 × 40 | 0.90 | 0.86% | yes |
| 64 | 10 × 40 | 0.90 | 0.87% | yes |
| 256 | 10 × 20 | 0.95 | 0.68% | yes |
| 1024 | 10 × 20 | 0.95 | 0.77% | yes |

The fresh-context review reproduced these numbers exactly.

### Check 4, speed: fails by about 4×

**Candidates** (the decision rule's step 2), timed one after another, two runs each, mean wall
time per simulated frame at 30k vertices:

| P | S × N | Dispatches | Time per frame |
|---|---|---|---|
| 16 | 10 × 40 | 420 | 232–253 ms |
| 64 | 10 × 40 | 420 | 138–147 ms |
| 256 | 10 × 20 | 220 | **70–72 ms** |
| 1024 | 10 × 20 | 220 | 73–76 ms |

So **the gate setting is P = 256, 10 × 20, ρ = 0.95**. Smaller patches cost more per
iteration (about 0.6 ms at P = 16 against 0.35 ms at P = 64 and 256). One possible reason is
that each workgroup has fewer vertices per colour to share among its threads; this was not
measured.

**The laptop's speed drifts.** The candidates above ran early in the session. The review re-ran
the gate setting later at 54–60 ms. So timings from different runs cannot rank the variants.
A2's, A3's and A4's gate settings and nearest misses were therefore timed again, interleaved,
three rounds in one session (`bench` at 30k, mean of 60 frames):

| Variant and setting | Round 1 | Round 2 | Round 3 |
|---|---|---|---|
| Gauss–Seidel gate, 10 × 20, ρ 0.95 (A2) | 56.9 ms | 59.4 ms | 68.2 ms |
| Jacobi gate, 10 × 40, ρ 0.99, γ 0.5 (A3) | 44.9 ms | 54.1 ms | 59.7 ms |
| Patch gate, P 256, 10 × 20, ρ 0.95 (A4) | 59.4 ms | 64.8 ms | 66.9 ms |
| Gauss–Seidel nearest miss, 5 × 20, ρ 0.99 (A2) | 28.7 ms | 30.5 ms | 32.6 ms |
| Jacobi nearest miss, 5 × 40, ρ 0.99, γ 0.5 (A3) | 22.8 ms | 27.8 ms | 31.0 ms |
| Jacobi nearest miss, 10 × 20, ρ 0.99, γ 0.5 (A3) | 23.3 ms | 28.5 ms | 31.1 ms |
| Patch nearest miss, P 256, 2 × 40, ρ 0.95 (A4) | 23.6 ms | 26.6 ms | 28.6 ms |
| Patch nearest miss, P 1024, 5 × 20, ρ 0.95 (A4) | 32.4 ms | 35.2 ms | 37.2 ms |

Every setting slows by about 13–36% from round 1 to round 3, which looks like the laptop
heating up. Within a round:
- the patch gate setting costs about the same as Gauss–Seidel (−2% to +9%);
- Jacobi's gate setting is the fastest, by 9–21%;
- the Jacobi and patch nearest misses are within about 10% of each other.

### Check 3, parity: passes

GPU against CPU over 10 frames of the cantilever:

| Setting | Mean difference |
|---|---|
| Gate setting | 0.0003 mm |
| P = 16, 1 × 10, ρ = 0.95 | 0.0001 mm |

CTest now runs the second as `spike-a.gpu_cpu_parity_patch`. The earlier parity tests still
pass after the Newton step was changed to read positions through `pos()`.

**A weakness of this test:** it passes when the mean difference is under 0.1 mm. After 10
frames, patch Gauss–Seidel and plain Gauss–Seidel differ by only about 0.02 mm. So the test
would probably not catch a kernel that read a neighbour from the wrong buffer. The review found
no such bug by reading the code. If this kernel goes forward, the tolerance must be tightened
below the gap between the two schemes.

## Deviations from the pre-registration

- The patch counts in the limits paragraph were corrected before any measurement (see the note
  there).
- **The timings were re-run interleaved after a review**, because the first ranking of the
  variants compared runs from different times on a laptop whose speed drifts. The first version
  of this report called patch Gauss–Seidel "the slowest VBD variant so far"; the interleaved
  runs show it level with Gauss–Seidel. The decision is unchanged: every variant is far over
  budget.
- Times at 10k and 100k vertices given in the first version (28 and 225 ms) did not reproduce
  in the review (25 and 173 ms) and are dropped.

## Outside sources

A survey of published GPU cloth solvers, for comparison only; nothing was copied:
- **No source reports real-time VBD cloth at 30k vertices with collision.**
  - The VBD paper (Chen et al., SIGGRAPH 2024, [arXiv 2403.06321](https://arxiv.org/abs/2403.06321))
    shows cloth at about 2,500 vertices with 3 colours; its large timings are volumetric meshes
    on an RTX 4090 in CUDA.
  - Newton's VBD solver (Apache-2.0, [github.com/newton-physics/newton](https://github.com/newton-physics/newton))
    publishes no benchmarks; it captures the whole step in a CUDA graph, which WebGPU has no
    equivalent for.
- **Colour count is a lever these spikes never tried.** The paper's cloth example uses 3
  colours; our grid needs 7, because a bending hinge couples the two vertices opposite its
  edge. Fewer colours means fewer dependent phases per iteration. Colouring membrane and
  bending terms differently, or a mesh pattern that colours with fewer, are untried ideas.
- **JGS2** (SIGGRAPH 2025, [arXiv 2506.06494](https://arxiv.org/abs/2506.06494)) is a Jacobi-style
  per-vertex solve that reports far fewer iterations than VBD on volumetric and contact scenes.
  It needs a precomputed subspace per mesh, which a disposable mesh (D8) would have to rebuild
  on every remesh. No code or licence was found.
- **WebGPU dispatch cost** of 24–71 µs on Vulkan and Metal is reported for other workloads
  ([arXiv 2604.02344](https://arxiv.org/abs/2604.02344)). That is the same order as our
  per-colour-phase cost, but A4 shows the dispatch count alone was not the problem.

Adaptive initialisation, which the survey suggests, was already tested in A2 and failed there.

## Where this leaves D5

On the development laptop no VBD variant meets 16.7 ms at the required accuracy. Interleaved
timings at 30k vertices (the table above, rounds 1 to 3):

| Variant | Gate setting | Time | Nearest miss |
|---|---|---|---|
| Gauss–Seidel by colour (A2) | 10 × 20, ρ 0.95 | 57–68 ms | 29–33 ms |
| Jacobi (A3) | 10 × 40, ρ 0.99, γ 0.5 | 45–60 ms | 23–31 ms |
| Patch Gauss–Seidel (A4) | 10 × 20, ρ 0.95, P 256 | 59–67 ms | 24–29 ms |

XPBD, the fallback D5 names, was ruled out in Spike A (inaccurate, and unstable on the drape).
The product owner chose on 2026-12-07 to decide D5 after these numbers are measured on T1. A3's
options 1 to 3 stand, plus one untried lever: fewer colours.

## Reproduce

```
cmake --workflow --preset windows
build/windows/tools/spike_a/Release/spike-a sweep --cell 0.0025 --init previous --gammas 1 --rhos 0,0.9,0.95,0.99 --iteration-list 10,20,40 --patches 16,64,256,1024
build/windows/tools/spike_a/Release/spike-a drape --solver gpu --n 173 --init previous --substeps 10 --iterations 20 --rho 0.95 --patch 256
build/windows/tools/spike_a/Release/spike-a parity --scene cantilever --frames 10 --init previous --substeps 10 --iterations 20 --rho 0.95 --patch 256
build/windows/tools/spike_a/Release/spike-a bench --method vbd --init previous --substeps 10 --iterations 20 --rho 0.95 --patch 256 --sizes 173
```

Interleave timings of different settings in one session; the laptop's speed drifts as it warms.
