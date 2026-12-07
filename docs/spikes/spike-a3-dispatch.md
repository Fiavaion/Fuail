# Spike A3: fewer GPU dispatches for VBD (M0)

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

## Results

Not yet measured.
