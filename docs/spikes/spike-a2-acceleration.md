# Spike A2: VBD convergence acceleration (M0)

**Question.** Spike A (`spike-a-gpu-solver.md`) found that VBD is fast enough at a cheap
setting but not accurate there, because the per-vertex solve converges slowly on the global
bending mode. Does Chebyshev semi-iterative acceleration (Wang 2015, as used in the VBD paper)
make VBD accurate at a setting that still meets the speed gate? The product owner chose this
option (option 1 of Spike A) on 2026-12-07.

Same throwaway code as Spike A (`tools/spike_a/`, TD-001).

## Pre-registered criteria and decision rule

Written before any measurement (2026-12-07). The scenes, the material model, check 2
(stability), check 3 (parity) and check 4 (speed) are those of Spike A, unchanged.

**Acceleration.** After each full iteration k (all colours) of a substep, with x̂ₖ the result
of the sweep:

    xₖ = ωₖ (x̂ₖ − xₖ₋₂) + xₖ₋₂,   ω₁ = 1,  ω₂ = 2 / (2 − ρ²),  ωₖ = 4 / (4 − ρ² ωₖ₋₁)

ρ is the assumed spectral radius of one iteration. Pinned vertices are not touched.

**Settings.** S ∈ {1, 2, 5, 10} substeps, N ∈ {5, 10, 20} iterations, as in Spike A, crossed
with:
- start mode ∈ {previous, adaptive} (inertial was worst in Spike A and is dropped);
- ρ ∈ {0.90, 0.95, 0.99, 0.999}.

One setting is (S, N, start mode, ρ). The same setting must be used at both grid sizes.

**Check 1, accuracy (tightened).** As in Spike A: the cantilever passes the rest test (every
vertex slower than 0.1 mm/s for 30 frames, within 60 s simulated) and the bending length
fitted to its tip drop is within 10% of c = 21.68 mm, at the 5 mm and 2.5 mm grids. **New:**
Spike A showed the rest test can be passed by a slow creep. So the run continues for 5 s
after the rest test fires, and the tip drop must change by less than 1% of itself over those
5 s. The error is taken at the end of the 5 s.

**Decision rule.** The gate setting is the cheapest (S·N smallest; ties go to the smaller
error) setting that passes checks 1 and 2. Then check 4 at the gate setting:
- **Gate setting exists and its 30k drape costs at most 16.7 ms per frame on the development
  laptop:** VBD with Chebyshev acceleration is recommended and D5 stands, pending the same
  number on T1.
- **Gate setting exists but is too slow:** stage 2. Tune the WGSL kernel without changing
  the arithmetic (workgroup size, hinge work per vertex, memory layout), keep parity (check
  3), and time again. Pass or fail is then decided as above.
- **No gate setting:** report the nearest miss and return to the product owner with Spike A's
  options 2 and 3. No further acceleration methods in this spike.

Timings come from the development laptop (RTX 3080 Laptop GPU) and are indicative; the gate
number still needs T1.

## Results

Not yet measured.
