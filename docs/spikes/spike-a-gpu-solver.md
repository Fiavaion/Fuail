# Spike A: GPU cloth solver (M0)

> **Superseded in part by Spike A2** (`spike-a2-acceleration.md`):
> - The cantilever numbers below come from a scene with two faults: one-way diagonals that
>   couple bending to twist, and a full-cell clamp hinge.
> - The "−2.4% at 5 × 100" check was measured mid-creep.
>
> The timings and the stability results for the old mesh still stand.

**Question.** Does Vertex Block Descent (PRD D5) in WGSL compute on Dawn meet NFR-PERF-01 at
30k vertices with body collision and at least 2× headroom, and is it accurate enough to build
on? If not, does XPBD (the D5 fallback) do better?

Spike code lives in `tools/spike_a/` and is throwaway (CLAUDE.md): M2 writes the real solver
behind `ISolver` and deletes this directory.

## Pre-registered criteria and decision rule

Written before any measurement (2026-12-07).

**Scenes**
- **Drape benchmark:** a 1 m × 1 m calico sheet on a regular grid, dropped onto a sphere
  (r = 0.25 m) and a horizontal capsule below it, body collision on, self-collision off (PRD M0
  gate). Sizes 10k, 30k and 100k vertices (100², 173², 316²), so particle distance 10.1, 5.8
  and 3.2 mm.
- **Cantilever:** the Spike B strip (25 mm wide, calico warp, overhang 42.5 mm ≈ 2c, clamped),
  at 2.5 mm and 5 mm grids. Reference: the exact elastica (Spike B), not Newton.

**Material model (D6 subset):** orthotropic membrane (warp, weft, shear in N/m, StVK in the
pattern frame, Gauss–Newton Hessian), hinge bending (warp/weft by hinge direction), lumped
mass, gravity, mass-proportional damping, sphere and capsule contact as a penalty with a
thickness offset. Friction, strain limiting and self-collision are out of scope.

**Quality settings.** One simulated frame is 1/30 s, split into S substeps of N iterations.
The settings tried: S ∈ {1, 2, 5, 10}, N ∈ {5, 10, 20}.

**Checks**
1. **Accuracy (NFR-QUAL-01 applied early):** the cantilever comes to rest, and the bending
   length that makes the elastica match its tip drop is within 10% of c = 21.68 mm, at both
   grid sizes.
2. **Stability:** the 30k drape runs 10 s simulated with no NaN, no edge strained beyond 10%,
   and no vertex deeper than 1 mm inside a collider at the end.
3. **Parity:** the GPU and CPU solvers agree on the first 30 frames of a small drape within a
   mean vertex distance of 0.1 mm (float rounding only).
4. **Speed (the PRD M0 gate):** mean wall time per simulated frame for the 30k drape, timed
   over 60 frames after contact, at most 16.7 ms (30 frames per second with 2× headroom).

**Decision rule.** The *gate setting* for a solver is the cheapest (S·N smallest) setting that
passes checks 1 and 2. The solver passes the gate if check 4 holds at its gate setting on T1.
- VBD passes: recommend VBD, D5 stands.
- VBD fails and XPBD passes: recommend XPBD, D5 amendment for the owner's sign-off.
- Neither passes: report the numbers and the nearest miss for each; no recommendation without
  the owner.

Numbers from the development laptop (RTX 3080 Laptop GPU) are indicative. The gate number
needs T1 (RTX 3070 Ti); macOS numbers come from CI's Metal runner and say only that the code
runs there, not how fast T2 is.

## Answer, in short

**Neither solver passes.** No setting of either solver passes the accuracy check at both grid
sizes. So under the rule above there is no gate setting, and no recommendation without the
product owner.
- **GPU implementation:** the WGSL VBD and XPBD solvers run on Dawn/D3D12 and match the CPU
  reference to float rounding.
- **VBD speed:** at 30k vertices VBD is fast enough at a cheap setting (8.3 ms per frame) but
  not accurate there.
- **VBD nearest miss:** VBD started from the previous position, at 10 substeps × 20 iterations.
  Its error is −1.9% at the 5 mm grid and +10.5% at 2.5 mm, and it costs 34 ms per frame at 30k,
  twice the budget.
- **XPBD:** less accurate than VBD and unstable on the drape at every setting tried.
- **The cause:** the same as Spike B found in Newton. A per-vertex (or per-constraint) local
  solver converges very slowly on the global bending mode of a fabric whose membrane is far
  stiffer than its bending: about 2,000× per vertex at 2.5 mm and 8,000× at 5 mm (stretch × a²
  / B). It is not a GPU problem.

Measured 2026-12-07 on the development laptop: Windows 11, RTX 3080 Laptop GPU, D3D12 through
Dawn v20261204.172925, VS 2026 18.12, Release build.

## What was built

| Path | What |
|---|---|
| `tools/spike_a/cloth.*` | Model: orthotropic StVK membrane (warp, weft, shear in N/m), hinge bending, lumped mass, penalty contact with a sphere and a capsule, greedy vertex colouring |
| `tools/spike_a/vbd_cpu.*` | VBD on the CPU in colour order (the reference), with three start modes and an optional per-vertex line search |
| `tools/spike_a/xpbd.*` | Minimal XPBD: edge-length and hinge-angle constraints, coloured; collider projection |
| `tools/spike_a/vbd.wgsl`, `xpbd.wgsl`, `vbd_gpu.*`, `gpu_util.*` | The same two solvers in WGSL compute; one compute pass per frame, one dispatch per colour |
| `tools/spike_a/scenes.*` | Cantilever and drape scenes; elastica (ported from Spike B) |
| `tools/spike_a/main.cpp` | `spike-a cantilever / sweep / drape / bench / parity` |
| `tools/spike_a/spike_a_test.cpp` | Finite-difference checks of every gradient, plate-bending calibration, colouring validity, elastica |

CTest runs the unit checks, a GPU/CPU parity check and a short benchmark for each solver, so CI
exercises them on D3D12 (WARP) and Metal. To reproduce:

```
cmake --workflow --preset windows
build/windows/tools/spike_a/Release/spike-a sweep --cell 0.005 --method vbd --init previous
build/windows/tools/spike_a/Release/spike-a drape --solver gpu --n 173 --init previous --substeps 10 --iterations 20
build/windows/tools/spike_a/Release/spike-a bench --method vbd --substeps 5 --iterations 10
```

Hinge stiffness uses Spike B's rule for this square grid (grain hinges carry B for curvature
across them, diagonals the bias value). The unit test confirms that a grid bent onto a cylinder
stores 0.5·B·κ² per area to within the missing boundary row, for warp and for weft.

## Results

### Check 3, parity: passes, with a deviation from the wording

- **Before contact the two agree to rounding.** GPU and CPU agree to 0.0000 mm after 1 frame
  and to 0.0031 mm after 5 frames, with up to 134 mm of travel. The colouring test shows that
  no two vertices sharing an element have the same colour, so each colour can be solved in
  parallel safely.
- **After contact both scenes amplify rounding.** The drape (a symmetric sheet landing on a
  sphere) and the released cantilever amplify differences after contact. A CPU run whose start
  was nudged by at most 1 µm differs from the plain CPU run by 9.4 mm mean at frame 20 of the
  drape. The GPU differs from the CPU by 8.1 mm at the same frame. So the pre-registered wording,
  30 frames of the drape within 0.1 mm, cannot be met by any implementation. It is replaced by
  10 frames of the cantilever, run in CTest.

### Check 1, accuracy: fails for both solvers

**Cantilever results.** The table gives the bending-length error against c = 21.68 mm and
whether the strip came to rest within 60 s simulated. Negative errors are too floppy, positive
too stiff.

| Solver, start | Best setting (S × N) | 5 mm grid | 2.5 mm grid | Behaviour |
|---|---|---|---|---|
| VBD, adaptive start (Chen et al. 2024) | — | −4% to −48%, no trend with S or N; none of 12 settles | −3% to −51%; 11 of 12 do not settle | flails; total energy rises over time |
| VBD, inertial start | — | −48% everywhere | −51% everywhere | hangs nearly vertical, as Newton did in Spike B |
| VBD, previous-position start | 10 × 20 | **−1.9%** | **+10.5%** | settles, then creeps toward the answer from the stiff side |
| XPBD | 10 × 20 | −16% | −38% | settles in about 5 s; too floppy, stretches at low N (113 mm drop at 1 × 5) |

The full sweep has S ∈ {1, 2, 5, 10} and N ∈ {5, 10, 20} for each row. Selected VBD runs with
the previous-position start:

| S × N | 1 × 5 | 2 × 10 | 5 × 10 | 5 × 20 | 10 × 10 | 10 × 20 |
|---|---|---|---|---|---|---|
| 5 mm | +29% | +24% | +12% | +6.5% | +6.1% | −1.9% |
| 2.5 mm | (did not move) | +30% | +25% | +19% | +19% | +10.5% |

**Two cautions about these numbers:**
- **The rest test can be fooled.** "Settled" means every vertex is slower than 0.1 mm/s for 30
  frames, and a slow creep passes that test. For example, 2.5 mm at 1 × 5 "settled" after 1 s
  with a 0.09 mm drop. The previous-position errors are therefore errors of a solver that has
  stopped making progress, not of an equilibrium.
- **The model itself is right.** With the previous-position start at 5 × 100 the 5 mm strip
  reaches −2.4% within 20 s, and the unit tests check every gradient. The shortfall is
  convergence, not the energy or the parameter mapping.

### Check 2, stability: VBD passes only with the previous-position start; XPBD fails

30k-vertex drape, 10 s simulated, worst edge strain over the run (sampled every 10 frames):

| Solver | S × N | Worst strain | NaN | Inside a collider at the end | Stable |
|---|---|---|---|---|---|
| VBD, adaptive | 5 × 10 | 81% | no | 0 mm | no |
| VBD, previous | 5 × 10 | 0.61% | no | 0 mm | yes |
| VBD, previous | 10 × 20 | 0.70% | no | 0 mm | yes |
| XPBD | 5 × 10 | 973% | no | 0 mm | no |
| XPBD | 10 × 20 | 80% | no | 0 mm | no |

There is no friction in the spike, so the sheet eventually slides off the sphere. Contact
nevertheless lasts for most of the run.

### Check 4, speed (development laptop, not T1)

Mean wall time per simulated frame (1/30 s), timed over 60 frames after 30 frames of fall,
waiting for the GPU every frame:

| Solver | S × N | Dispatches per frame | 10k | 30k | 100k |
|---|---|---|---|---|---|
| VBD (4 colours) | 1 × 5 | 22 | 0.69 ms | 1.13 ms | 3.86 ms |
| VBD | 5 × 10 | 210 | 4.76 ms | **8.32 ms** | 34.7 ms |
| VBD | 10 × 20 | 820 | 17.3 ms | **34.2 ms** | 142 ms |
| XPBD (19–20 colours) | 5 × 10 | 1010–1060 | 7.58 ms | 8.89 ms | 15.0 ms |
| XPBD | 10 × 20 | 4020–4220 | 30.1 ms | 33.4 ms | 57.7 ms |

The budget is 16.7 ms at 30k. VBD's cost grows with vertex count from 30k to 100k (about
4×), so it is bound by compute, not by dispatch overhead; XPBD's is dominated by its 20 colours
of dispatches. No tuning was done (workgroup size 64, no shared memory, float32 throughout).

## Diagnosis

**1. Total energy rises with the adaptive or inertial start.** This holds even with a per-vertex
backtracking line search that only accepts steps lowering the local incremental potential. The
cause:
- A fixed iteration budget removes fast, local error, but leaves the strip's slow global
  bending mode almost where the inertial prediction put it.
- That mode is therefore integrated close to explicitly, and explicit integration of an
  oscillator gains energy.
- The strip flails, the bias of Spike B appears, and with the inertial start the strip ends up
  hanging.

**2. The previous-position start removes the energy gain, at a price.** The slow mode is
heavily over-damped, so it creeps and stops short. This is good for the static drape, but it
would make motion (M6 runway walks) look sluggish, and the accuracy depends on how many
iterations are spent.

**3. A softer membrane does not fix it.** With the membrane 10× and 100× softer than calico's
provisional 5000 N/m, the adaptive start still did not settle at 5 mm (−46%). The
previous-position start gave −15% to +3%. Softening also changes the physics, because the
triangles can shear, so it is not a fix.

**4. The cause is the solver family, not the hardware.** Both are local Gauss–Seidel methods,
and the same physics broke Newton's VBD in Spike B.

## Deviations from the pre-registration

- **Parity:** check 3 was moved from 30 frames of the drape to 10 frames of the cantilever, for
  the reason given under check 3 above.
- **Start mode:** added as a third setting dimension, because it decides the result. All three
  modes are reported.
- **Rest test:** its weakness is reported rather than changed after the fact.

## Options for the product owner (D5 decision)

1. **VBD, previous-position start, plus convergence acceleration (recommended next step,
   needs approval).** Try Chebyshev semi-iterative acceleration (as in the VBD paper) or a
   coarse-grid correction for the global mode. Then re-run the same pre-registered checks.
   - The nearest miss needs about 2× fewer sweeps for the same accuracy at 30k, and about 4× to
     keep 2× headroom.
   - Cost: one session.
   - Risk: if acceleration gives less than 2×, VBD still misses.
2. **Relax the accuracy requirement for the drape solver.** Keep the analytic 10% check
   (NFR-QUAL-01) for a slower "measure" mode, such as the virtual swatch tests, which can afford
   many iterations, and let interactive draping use a cheaper setting. This changes an
   acceptance criterion and needs the owner's sign-off.
3. **A solver with a global solve for the stiff membrane.** For example projective dynamics with
   a per-frame factorisation, or Newton with a GPU preconditioned conjugate gradient solve. It
   handles the stiffness ratio directly, but it is a D5 amendment and a larger build, and
   painting stiffness live is harder with a pre-factorised matrix (RESEARCH §7.2).
4. **XPBD (the sanctioned D5 fallback).** Not supported by this data: it is less accurate and
   less stable than VBD here.

## Still needed

- **T1 timings** (RTX 3070 Ti) for any gate number.
- **Metal timings.** The CI macOS run shows the solvers run on Metal, but CI prints test output
  only on failure. Showing the benchmark lines needs either a CI change (approval: `.github/`)
  or a run on a Mac.
- Friction, strain limiting and self-collision were out of scope; M2 and M3 add them.
