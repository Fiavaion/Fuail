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

**Patch Gauss–Seidel keeps Gauss–Seidel's accuracy, but it is the slowest VBD variant so far.
D5 goes back to the product owner, who decided on 2026-12-07 to choose after timing on T1.**
- **A gate setting exists:** P = 256, 10 substeps × 20 iterations, ρ = 0.95, the same S, N
  and ρ as A2's Gauss–Seidel gate setting. It is accurate at both grids (−1.9% and −3.2%),
  stable on the drape, and matches the CPU.
- **But it costs 70–72 ms per frame** at 30k vertices on the development laptop, against
  16.7 ms. A2's Gauss–Seidel costs 62–71 ms and A3's Jacobi 44–51 ms.
- **What this shows:** A2 put its cost down to the number of dispatches. A4 does one dispatch
  per iteration and is no faster. So the cost is the seven colour phases, which must run one
  after another, whether or not each one is a separate dispatch. Jacobi is fastest because it
  has one phase per iteration.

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

- **Small patches need twice the iterations.** At P = 16 and 64, where patch edges cross the
  strip, 10 × 20 no longer passes: Jacobi coupling across the edges slows convergence, as in A3.
- **ρ = 0.99 never comes to rest** (all 96 runs). With Jacobi in A3 it was the best value.
- **Nearest misses** (within 10% at both grids but not at rest at 2.5 mm): 2 × 40, ρ = 0.95
  at every P, and 5 × 20, ρ = 0.95 at P = 1024.

### Check 2, stability: passes

30k-vertex drape on the GPU, 10 s simulated, at each P's candidate:

| P | S × N | ρ | Worst strain | Stable |
|---|---|---|---|---|
| 16 | 10 × 40 | 0.90 | 0.86% | yes |
| 64 | 10 × 40 | 0.90 | 0.87% | yes |
| 256 | 10 × 20 | 0.95 | 0.68% | yes |
| 1024 | 10 × 20 | 0.95 | 0.77% | yes |

### Check 4, speed: fails by about 4×

Mean wall time per simulated frame at 30k vertices, two runs per candidate:

| P | S × N | Dispatches | Time per frame | Per iteration |
|---|---|---|---|---|
| 16 | 10 × 40 | 420 | 232–253 ms | about 0.6 ms |
| 64 | 10 × 40 | 420 | 138–147 ms | about 0.35 ms |
| 256 | 10 × 20 | 220 | **70–72 ms** | about 0.35 ms |
| 1024 | 10 × 20 | 220 | 73–76 ms | about 0.37 ms |

So **the gate setting is P = 256, 10 × 20, ρ = 0.95**. At 10k and 100k vertices it costs 28 ms
and 225 ms. One patch iteration costs about three times a Jacobi iteration (0.11 ms in A3).
Small patches cost more again, because each workgroup has fewer vertices per colour to share
among its threads.

Nearest misses: 2 × 40 at P = 256 costs 27 ms (two runs), and 5 × 20 at P = 1024 costs 34–36 ms.
Both are slower than Jacobi's nearest misses in A3 (22.2–22.7 ms).

### Check 3, parity: passes

GPU against CPU over 10 frames of the cantilever:

| Setting | Mean difference |
|---|---|
| Gate setting | 0.0003 mm |
| P = 16, 1 × 10, ρ = 0.95 | 0.0001 mm |

CTest now runs the second as `spike-a.gpu_cpu_parity_patch`. The earlier parity tests still
pass after the Newton step was changed to read positions through `pos()`.

## Deviations from the pre-registration

- The patch counts in the limits paragraph were corrected before any measurement (see the note
  there).
- Two nearest misses and the gate setting at 10k and 100k vertices were also timed, for the
  report. They are not part of any pass or fail.

## Where this leaves D5

On the development laptop no VBD variant meets 16.7 ms at the required accuracy. Measured at
30k vertices:

| Variant | Gate setting | Time | Nearest miss |
|---|---|---|---|
| Gauss–Seidel by colour (A2) | 10 × 20, ρ 0.95 | 62–71 ms | about 29 ms |
| Jacobi (A3) | 10 × 40, ρ 0.99, γ 0.5 | 44–51 ms | 22.2–22.7 ms |
| Patch Gauss–Seidel (A4) | 10 × 20, ρ 0.95, P 256 | 70–72 ms | 27 ms |

XPBD, the fallback D5 names, was ruled out in Spike A (inaccurate, and unstable on the drape).
The product owner chose on 2026-12-07 to decide D5 after these numbers are measured on T1.
A3's options 1 to 3 stand.

## Reproduce

```
cmake --workflow --preset windows
build/windows/tools/spike_a/Release/spike-a sweep --cell 0.0025 --init previous --gammas 1 --rhos 0,0.9,0.95,0.99 --iteration-list 10,20,40 --patches 16,64,256,1024
build/windows/tools/spike_a/Release/spike-a drape --solver gpu --n 173 --init previous --substeps 10 --iterations 20 --rho 0.95 --patch 256
build/windows/tools/spike_a/Release/spike-a parity --scene cantilever --frames 10 --init previous --substeps 10 --iterations 20 --rho 0.95 --patch 256
build/windows/tools/spike_a/Release/spike-a bench --method vbd --init previous --substeps 10 --iterations 20 --rho 0.95 --patch 256
```
