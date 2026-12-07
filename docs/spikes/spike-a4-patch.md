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
