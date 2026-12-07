# Spike A2: VBD convergence acceleration (M0)

> **Followed by Spike A3** (`spike-a3-dispatch.md`), which measured option 4 below and replaces
> this report's list of options.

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

## Answer, in short

**VBD with Chebyshev acceleration does not pass the gate, so D5 goes back to the product owner.**
- **A gate setting exists:** 10 substeps × 20 iterations, previous-position start, ρ = 0.95.
  It is accurate at both grids and stable on the drape.
- **But it is far too slow:** 62–71 ms per frame at 30k vertices on the development laptop,
  against the 16.7 ms budget (about 4× over).
- **Stage 2 cannot close the gap.** At 10k vertices, where there is almost no arithmetic,
  the same setting still takes 36 ms. The cost is the number of dispatches (1,630 per frame),
  not the kernel.

Spike A's accuracy diagnosis was also wrong in part. Three faults in its scene and model made
VBD look less accurate than it is:
- the grid's diagonals all ran one way, which coupled bending to twist;
- the clamp was modelled as a full cell instead of a half cell;
- one key number was measured before the strip had stopped creeping.

With these fixed, VBD's error is mostly convergence speed, as Spike A said. Chebyshev
acceleration roughly halves the iterations needed. Float32 precision is not the limit near
the world origin, but it is 1 m away (see below), which matters for M2.

Measured 2026-12-07 on the development laptop (RTX 3080 Laptop GPU, D3D12 through Dawn),
Release build. T1 numbers are still needed, but a 4× gap will not close on a desktop RTX 3070 Ti.

## Results

### Spike A's scene had three faults, now fixed

These affect every cantilever number in Spike A, so all results below use the corrected
scene. Each was found by a check, not by tuning against the answer.

1. **Bending coupled to twist.** With every diagonal running the same way, a grain hinge's
   angle is a·(κ − twist) instead of a·κ. The strip lowered its energy by twisting: at rest
   its tip was 4.9 mm higher on one side than the other, and it came out about 10% too floppy.
   - **Fix:** diagonals now alternate in a checkerboard.
   - **Check:** a new unit test ("grid hinges do not couple bending to twist") fails on the
     old mesh by a factor of about 500 and passes on the new one. After the fix, the 2.5 mm
     tip is level to 0.02 mm.
2. **The clamp hinge stood for a whole cell.** The hinge on the clamp line represents only
   half a cell of free cloth, but it had full stiffness, so the strip's root rotated twice too
   far. That is a first-order error of about 2·cell / overhang in deflection: 22% at 5 mm.
   - **Fix:** that hinge now carries twice the stiffness.
   - **Check:** a 1D hinge-chain model of the same strip, solved exactly, gives 33.6 mm and
     28.3 mm of tip drop without the fix and 30.49 mm and 26.56 mm with it. The elastica gives
     30.21 mm and 26.49 mm.
3. **Spike A's "−2.4% at 5 × 100" was measured mid-creep.** Run until the strip stops
   moving, the same setting gives −11.3% on the old scene. The new creep check (pre-registered
   above) catches this. For example, Spike A's 5 × 10 baseline is now flagged as creeping.

### Check 1, accuracy: the model's own answer, then the sweep

**The discrete model's own equilibrium.** It was found by L-BFGS on the total potential energy
in double precision (`spike-a static`), with no VBD involved:

| Grid | Tip drop | Bending-length error |
|---|---|---|
| 5 mm | 31.01 mm | −2.2% |
| 2.5 mm | 29.01 mm | −6.9% |

So the corrected model passes the 10% analytic check at both grids. Its error, however, grows
as the grid is refined. The likely cause is that the checkerboard's grain hinges see each row
of vertices only at alternate nodes. The bending discretisation for mesher output is M2 work
(TODOs), and it needs a refinement test as well as the plate-energy check.

**Sweep.** S ∈ {1, 2, 5, 10} × N ∈ {5, 10, 20}, crossed with start mode ∈ {previous,
adaptive} and ρ ∈ {0 (off), 0.90, 0.95, 0.99, 0.999}, at both grids: 240 runs. Two settings
pass at both grids:

| S × N | Start | ρ | 5 mm | 2.5 mm |
|---|---|---|---|---|
| 5 × 20 | previous | 0.99 | −2.2% | −4.5% |
| 10 × 20 | previous | 0.95 | −2.0% | −3.7% |

The rest of the sweep, in summary:
- **Previous-position start with acceleration converges much faster.** At 5 × 20, ρ = 0 gives
  +7.8% at 5 mm and +21.5% at 2.5 mm (still creeping); ρ = 0.95 gives −0.8% and +2.6%; ρ =
  0.99 gives −2.2% and −4.5%. Many accelerated runs end within 10% but keep moving just above
  the 0.1 mm/s rest threshold, so they fail the rest test.
- **Adaptive start still fails everywhere.** It flails as it did in Spike A, and it produces
  NaN at ρ ≥ 0.95 in most settings.
- **ρ = 0.999 is unstable.** In one run the strip flipped upward.

### Check 2, stability: ρ = 0.99 fails on the drape

30k-vertex drape on the GPU, 10 s simulated:

| S × N | ρ | Worst strain | Stable |
|---|---|---|---|
| 5 × 20 | 0 | 0.38% | yes |
| 5 × 20 | 0.95 | 0.36% | yes |
| 5 × 20 | 0.99 | 368% | **no** (finite, but tears) |
| 10 × 20 | 0.95 | 0.79% | yes |

So the gate setting is **10 × 20, previous-position start, ρ = 0.95**. The nearest miss is 5 ×
20 at ρ = 0.95: within 10% at both grids and stable on the drape, but at 2.5 mm it does not
come to rest within 60 s.

### Check 3, parity: passes

GPU and CPU agree on 10 frames of the cantilever with acceleration on: 0.0019 mm mean at 5 ×
20, ρ = 0.99. CTest now runs this case as `spike-a.gpu_cpu_parity_chebyshev`.

### Check 4, speed: fails by about 4×

**The checkerboard mesh needs 7 colours instead of 4,** so one frame at the gate setting is
1,630 dispatches. Mean wall time per simulated frame, two runs each, at workgroup size 32:

| S × N, ρ | Dispatches | 10k | 30k | 100k |
|---|---|---|---|---|
| 5 × 20, 0.99 (nearest miss's cost) | 815 | 21 ms | 28.6–28.9 ms | 104 ms |
| 10 × 20, 0.95 (gate setting) | 1,630 | 36–40 ms | **62–71 ms** | 158–167 ms |

- **Budget:** 16.7 ms at 30k.
- **Encoding:** 3.5–11 ms of each frame is spent encoding commands on the CPU. A real app
  overlaps this with the previous frame's GPU work, so it does not change the verdict.
- **Timing noise:** this laptop GPU varies by about 10–20% between runs.

**Stage 2 (kernel tuning without changing the arithmetic):**
- **Workgroup size:** 32 timed best. At 30k and 5 × 20 the means were 28.6–28.9 ms at 32,
  32.7–33.5 ms at 64, 31.7–32.0 ms at 128 and 36.3–38.1 ms at 256.
- **Hinge work and memory layout:** not tried, because they cannot close a 4× gap. At 10k
  vertices the gate setting is already more than 2× over budget with almost no arithmetic,
  which puts the cost at roughly 17–20 µs per dispatch (launch plus barrier through Dawn and
  D3D12).

**Stage 2 fails.**

### Float32 precision: fine near the origin, not 1 m away

The same VBD solver can now run in double precision on the CPU (`--solver cpu64`). Near the
origin, double and float agree:

| Grid, setting | Float | Double |
|---|---|---|
| 5 mm, 5 × 100 | 30.70 mm | 30.65 mm |
| 5 mm, 5 × 400 | 31.00 mm | 30.99 mm |
| 2.5 mm, 5 × 100 | 27.20 mm | 27.15 mm |
| 2.5 mm, 5 × 400 | 28.73 mm | 28.75 mm |

Moving the strip 1 m from the origin (`--offset 1`), which makes float spacing 33× coarser,
changes the result:
- **2.5 mm, float:** the drop goes from 27.20 mm to 29.32 mm (−1.8% to −7.8%), and the strip
  never comes to rest.
- **2.5 mm, double:** unchanged.
- **5 mm, float:** 30.70 mm becomes 30.92 mm.

The cause: at 5000 N/m, one float step in position is a membrane force about the size of one
vertex's weight. A garment sits about 1 m from the world origin. So M2 should simulate in a
garment-local frame, or store positions as float pairs. This is a design note for M2, not
something the M0 gate decides.

## Deviations from the pre-registration

- **Scene and model corrected:** the checkerboard mesh and the half-cell clamp hinge described
  above. Checks 2 to 4 use the same corrected mesh, because the drape shares it.
- **ρ = 0 added** to the sweep, as the baseline on the corrected scene.
- **Workgroup size changed from 64 to 32** for all shaders (stage 2, as planned).
- **Hinge work and memory layout** were not tuned in stage 2; the 10k timing shows they could
  not close the gap.
- **The model's own equilibrium** (static solve) and the **float-versus-double comparison**
  were added as diagnostics. They do not change any pass or fail.

## Options for the product owner

These replace Spike A's list. Options 2 and 3 are Spike A's, as the decision rule says. Option
4 is new.

1. **Accept VBD below the M0 headroom.** The nearest miss costs about 29 ms at 30k on the
   laptop: about 34 simulated frames per second, so 1.2× headroom instead of 2×, and without
   self-collision. That would mean relaxing the M0 gate's headroom, which is the owner's call.
2. **Relax the accuracy rule for interactive draping** (Spike A option 2). Keep the strict
   check for a slower "measure" mode. On the corrected scene, 5 × 20 at ρ = 0.95 already
   meets 10% and is only failing the rest test.
3. **A solver with a global solve** (Spike A option 3). This means a D5 amendment and a larger
   build.
4. **Cut the dispatch count rather than the arithmetic.** For example:
   - a colouring with fewer colours (the one-way grid needed 4, but the mesher will produce
     unstructured meshes);
   - a Jacobi-style VBD that solves every vertex in one dispatch per iteration;
   - doing several colours in one dispatch over a partitioned mesh.

   This is a new spike, not covered by this pre-registration. It is the lever this data points
   at: compute is not the limit, dispatches are.

## Reproduce

```
cmake --workflow --preset windows
build/windows/tools/spike_a/Release/spike-a static --cell 0.0025
build/windows/tools/spike_a/Release/spike-a sweep --cell 0.0025 --init previous --rhos 0,0.95,0.99
build/windows/tools/spike_a/Release/spike-a drape --solver gpu --n 173 --init previous --substeps 10 --iterations 20 --rho 0.95
build/windows/tools/spike_a/Release/spike-a bench --method vbd --init previous --substeps 10 --iterations 20 --rho 0.95
build/windows/tools/spike_a/Release/spike-a cantilever --cell 0.0025 --init previous --substeps 5 --iterations 100 --solver cpu64 --offset 1
```
