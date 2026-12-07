# Spike A3: fewer GPU dispatches for VBD (M0)

> **Followed by Spike A4** (`spike-a4-patch.md`): patch Gauss–Seidel, this report's option 4.
> It is accurate but no faster than Gauss–Seidel at 30k, so the dispatch count alone was not
> A2's cost. It also re-times this report's settings interleaved with A2's and A4's.

**Question.** Spike A2 (`spike-a2-acceleration.md`) found a VBD setting that is accurate and
stable: 10 substeps × 20 iterations, previous-position start, Chebyshev ρ = 0.95. It costs
62–71 ms per frame at 30k vertices on the development laptop, against 16.7 ms. The cost is
the number of dispatches (1,630 per frame at about 17–20 µs each), not the arithmetic.

Can VBD do one dispatch per iteration instead of one per colour, and still pass the same
checks? The product owner chose this option (option 4 of Spike A2) on 2026-12-07.

Same throwaway code as Spikes A and A2 (`tools/spike_a/`, TD-001).

## Pre-registered criteria and decision rule

Written before any measurement (2026-12-07). The scenes, the material model and checks 1 to 4
are A2's, unchanged:
- the corrected cantilever at the 5 mm and 2.5 mm grids, with the rest test and the creep check;
- the 30k-vertex drape for stability;
- GPU against CPU parity;
- mean wall time per frame on the development laptop.

Start mode is previous-position only, because A2 showed adaptive fails and inertial is worst.

### Variant 1: Jacobi VBD with Chebyshev acceleration

Every free vertex takes its local Newton step d from the positions of the previous iteration
(Jacobi), not from neighbours already moved this iteration (Gauss–Seidel). So no colouring is
needed and the whole mesh is one dispatch.

Moving all vertices at once can overshoot, because each local step assumes its neighbours
stand still. So the step is under-relaxed by γ, and then Chebyshev acceleration is applied as
in A2:

    x̂ₖ = xₖ₋₁ + γ d,   xₖ = ωₖ (x̂ₖ − xₖ₋₂) + xₖ₋₂   (ω as in A2; no acceleration when ρ = 0)

On the GPU this is one kernel per iteration, reading one position buffer and writing the other
(ping-pong). So one frame is S × (N + 2) dispatches: N iterations plus predict and finish in
each substep. N must be even, so that the result ends in the buffer it started in. The CPU
version does the same arithmetic in the same order.

**Settings.** S ∈ {1, 2, 5, 10} × N ∈ {10, 20, 40} × ρ ∈ {0, 0.90, 0.95, 0.99} × γ ∈ {0.5,
0.7, 1.0}. One setting is (S, N, ρ, γ), used unchanged at both grids.

### Decision rule

**The gate setting** is the setting that passes check 1 (both grids) and check 2 (drape
stable) with the fewest dispatches per frame, S × (N + 2). Ties go to the smaller worst
error. Check 3 must pass at the gate setting.

Then check 4 at the gate setting:
1. **The 30k drape costs at most 16.7 ms per frame:** Jacobi VBD with Chebyshev acceleration is
   recommended, pending the same number on T1. Because it does not colour the mesh, the report
   asks the product owner whether D5's wording covers it.
2. **Over budget:** stage 2, one round of kernel work that keeps check 3. The work is chosen by
   the measured split of the frame time: per-dispatch cost (from a 10k run) against per-vertex
   compute (the growth from 10k to 30k). Then time again and decide as in 1.
3. **No gate setting:** variant 2.

### Variant 2 (only if variant 1 has no gate setting): patch Gauss–Seidel

The mesh is cut into patches of consecutive vertices, one patch per workgroup.
- **Inside a patch:** vertices are solved colour by colour, with a workgroup barrier between
  colours, so they see their neighbours' new positions (Gauss–Seidel).
- **Across patches:** a vertex reads a copy of the positions frozen at the start of the
  iteration (Jacobi). That keeps the result independent of workgroup scheduling, so the CPU
  can reproduce it.

That is again one dispatch per iteration. The settings are variant 1's with γ = 1 only. The
decision rule is the same. If variant 2 has no gate setting either, the report gives the
nearest miss of each variant and returns to the product owner with A2's options 1 to 3.

Timings come from the development laptop (RTX 3080 Laptop GPU) and are indicative; the gate
number still needs T1.

## Answer, in short

**One dispatch per iteration works, but it does not make VBD fast enough. D5 goes back to the
product owner.**
- **A gate setting exists:** Jacobi, 10 substeps × 40 iterations, ρ = 0.99, γ = 0.5. It is
  accurate at both grids (−2.2% and −4.5%), stable on the drape, and matches the CPU.
- **But it is too slow:** 44–51 ms per frame at 30k vertices on the development laptop,
  against 16.7 ms (about 3× over). That is faster than A2's Gauss–Seidel gate setting (62–71
  ms), but not by enough.
- **The dispatch problem is solved, and the bottleneck moves.** A frame is now 420 dispatches
  instead of 1,630, and their cost no longer shows. The cost is now the arithmetic. Jacobi
  converges more slowly than Gauss–Seidel, so it needs 400 iterations per frame where A2
  needed 200.
- **Stage 2 does not close the gap.** Workgroup size does not help. Precomputing per element
  would need about 7 GB of memory traffic per frame, which by itself costs about the whole
  budget on this GPU (an estimate; it was not built).

Variant 2 (patch Gauss–Seidel) did not run, because the rule runs it only when variant 1 has
no gate setting. It is the obvious next candidate. At A2's 200 iterations and this spike's
measured cost per iteration it would take about 22–25 ms: still over budget on the laptop
(an estimate).

Measured 2026-12-07 on the development laptop (RTX 3080 Laptop GPU, D3D12 through Dawn),
Release build. T1 numbers are still needed.

## Results

### Check 1, accuracy: one setting passes at both grids

The sweep ran 144 settings at each grid: 288 runs on the CPU solver. Only one setting passes
at both grids:

| S × N | ρ | γ | 5 mm | 2.5 mm |
|---|---|---|---|---|
| 10 × 40 | 0.99 | 0.5 | −2.2% | −4.5% |

The rest of the sweep, in summary:
- **γ = 1 (no under-relaxation) never comes to rest.** Most runs diverge to NaN; the others
  keep oscillating. Moving every vertex by its full local Newton step overshoots.
- **γ = 0.7 never comes to rest either.** The strip keeps jittering above the 0.1 mm/s rest
  threshold, and with more iterations it ends stiffer, down to −26%. So the "within 10%"
  results at γ = 0.7 are not near misses.
- **γ = 0.5 converges, but slowly.** Without acceleration, the best result at 2.5 mm is +22.6%
  even at 10 × 40. Chebyshev acceleration helps most at ρ = 0.99, as it did in A2.
- **Nearest misses:** 5 × 40 and 10 × 20, both at ρ = 0.99 and γ = 0.5. They are within 10% at
  both grids (5 × 40: −1.5% and +1.9%; 10 × 20: −2.0% and +1.7%), but at 2.5 mm the strip does
  not come to rest within 60 s.

For comparison, Gauss–Seidel's gate setting in A2 was 10 × 20. Jacobi needs twice the
iterations for the same accuracy.

### Check 2, stability: passes

30k-vertex drape on the GPU, 10 s simulated, for the three settings that passed at 5 mm:

| S × N | ρ | γ | Worst strain | Stable |
|---|---|---|---|---|
| 10 × 40 | 0.90 | 0.5 | 0.60% | yes |
| 10 × 40 | 0.95 | 0.5 | 0.70% | yes |
| 10 × 40 | 0.99 | 0.5 | 0.72% | yes |

So the gate setting is **10 × 40, ρ = 0.99, γ = 0.5**.

### Check 3, parity: passes

GPU against CPU over 10 frames of the cantilever:

| Setting | Mean difference |
|---|---|
| Gate setting | 0.0007 mm |
| 1 × 10, ρ = 0.95, γ = 0.7 | 0.0002 mm |

CTest now runs the second as `spike-a.gpu_cpu_parity_jacobi`. A2's Gauss–Seidel parity tests
still pass after the shader was split.

### Check 4, speed: fails by about 3×

Mean wall time per simulated frame at the gate setting (420 dispatches), two runs:

| Vertices | 10k | 30k | 100k |
|---|---|---|---|
| Time per frame | 13.0–13.3 ms | **44.1–46.4 ms** | 129–145 ms |

Encoding is 2 ms per frame. Later runs on the warmer laptop gave 47–51 ms at 30k.

**Where the time goes.** Time grows in proportion to vertex count, with no visible fixed part.
So per-dispatch cost no longer matters, and per-vertex arithmetic does. Timing builds that skip
terms in the kernel (diagnostics only, not kept) split the 30k frame into:

| Part | Time |
|---|---|
| Hinge (bending) terms | about 25 ms |
| Triangle (membrane) terms | about 16 ms |
| Everything else | 3.6–4.4 ms |

"Everything else" is the dispatches, the incidence loop, collision and the 3 × 3 solve.

**Stage 2 (one round of kernel work, keeping parity):**
- **Workgroup size:** 32 stays best. At 30k the means were 47–50 ms at 32, 47–48 ms at 64,
  53–55 ms at 128 and 52–54 ms at 256.
- **Per-element precompute** (each hinge and triangle evaluated once per iteration instead of
  once per vertex that touches it): not built. It would remove up to 4× of the hinge arithmetic
  and 3× of the triangle arithmetic, but it adds a dispatch per iteration and about 17 MB of
  memory traffic per iteration. At 400 iterations that is about 7 GB per frame, or about 16 ms
  at this GPU's ~450 GB/s, before any arithmetic. This is an estimate.

**Stage 2 fails.**

## Deviations from the pre-registration

- **Stage 2's per-element precompute was estimated, not built,** because the memory-traffic
  bound alone fills the budget. Building it would settle the number if the product owner
  wants it.
- **Diagnostic timing builds** (hinge, triangle or all element terms skipped) were added to
  choose the stage 2 work. They are not part of any pass or fail, and they were not committed.

## Options for the product owner

These replace A2's list.

1. **Accept VBD below the M0 headroom.** Jacobi's nearest misses (5 × 40 or 10 × 20, ρ = 0.99,
   γ = 0.5) cost 22.2–22.7 ms at 30k on the laptop (measured, two runs each). That is about 45
   simulated frames per second,
   without self-collision, and they come within 10% at both grids but do not come to rest at
   2.5 mm. A2's Gauss–Seidel nearest miss costs about 29 ms.
2. **Relax the accuracy rule for interactive draping** (A2 option 2), and keep the strict check
   for a slower "measure" mode.
3. **A solver with a global solve** (A2 option 3). This means a D5 amendment and a larger build.
4. **Variant 2, patch Gauss–Seidel:** a new spike. It would combine one dispatch per iteration
   with Gauss–Seidel's convergence, an estimated 22–25 ms at 30k. That would still miss 16.7
   ms on the laptop, but it might combine with option 1 or 2.

If Jacobi VBD goes forward, D5's wording ("parallelises by colouring") would need the product
owner's reading, because Jacobi does not colour the mesh.

## Reproduce

```
cmake --workflow --preset windows
build/windows/tools/spike_a/Release/spike-a sweep --cell 0.0025 --init previous --jacobi yes --gammas 0.5,0.7,1 --rhos 0,0.9,0.95,0.99 --iteration-list 10,20,40
build/windows/tools/spike_a/Release/spike-a drape --solver gpu --n 173 --init previous --substeps 10 --iterations 40 --rho 0.99 --jacobi yes --gamma 0.5
build/windows/tools/spike_a/Release/spike-a parity --scene cantilever --frames 10 --init previous --substeps 10 --iterations 40 --rho 0.99 --jacobi yes --gamma 0.5
build/windows/tools/spike_a/Release/spike-a bench --method vbd --init previous --substeps 10 --iterations 40 --rho 0.99 --jacobi yes --gamma 0.5
```
