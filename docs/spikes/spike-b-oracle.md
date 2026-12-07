# Spike B: Newton oracle (M0)

**Question.** Can Newton (PRD D21) produce reproducible reference drapes for M2's oracle tests
(PRD §8), and what scene definitions and result format will the C++ tests consume?

**Answer, in short.** The tooling, scene definitions and result format are in place and
reproducible run to run. The reference *values* are not yet usable: with calico's physical
parameters, Newton 1.8's VBD solver does not reach the static equilibrium of its own energy,
so the cantilever misses the analytic bending length by about 50% and the hanging sheet moves
by 30 to 37 mm when only the solver settings change. Newton's Style3D solver failed in a
different way. This matters beyond the oracle: the cause is in how a vertex-block solver
handles a stiff membrane next to a soft bending energy, which is exactly Fuáil's D5 choice.
M2 must decide how to get ground truth (see the end).

Machine: Windows 11, RTX 3080 Laptop GPU (8 GB, sm_86), CUDA driver 13.3, Python 3.11.9.

## What was built

| Path | What |
|---|---|
| `tools/oracle/requirements.txt` | exact pins: newton 1.8.0, warp-lang 1.20.0, numpy 2.4.6 (licences in `THIRD_PARTY.md` §3) |
| `tools/oracle/scenes.py` | the three scenes as plain data in SI, the calico preset, the hinge-stiffness mapping, and the cantilever analytics (Peirce bending length, exact elastica) |
| `tools/oracle/run.py` | builds a Newton model, runs a scene to rest, writes `<scene>.json` |
| `docs/formats/oracle-result.md` | the result format (version 1) |

Nothing under `tools/oracle/` is referenced by CMake.

### Running it

```
python -m venv tools/oracle/.venv
tools/oracle/.venv/Scripts/python -m pip install -r tools/oracle/requirements.txt
tools/oracle/.venv/Scripts/python tools/oracle/run.py --scene all --out .scratch/oracle --repeat 2
```

(`bin/python` instead of `Scripts/python` on macOS/Linux; Newton's GPU path needs an NVIDIA GPU.)
`--repeat 2` runs each scene twice in fresh models and records the largest vertex difference.

### Scenes (all calico, PRD §4.5.1 row 1, provisional)

| Scene | Geometry | Mesh |
|---|---|---|
| `hanging_sheet` | 0.5 x 0.5 m vertical sheet, pinned at its two top corners | 10 mm grid, 2601 vertices |
| `sheet_on_sphere` | 1 x 1 m sheet dropped from 50 mm above a fixed sphere, r = 0.25 m, µ = 0.4; self-contact on | 10 mm grid, 10201 vertices |
| `cantilever_strip` | 25 x 200 mm strip, warp along its length, clamp edge at x = 0, overhang 42.5 mm (the grid length nearest 2c) | 2.5 mm grid, 891 vertices |

Material in SI: 0.150 kg/m², bending 15 / 12 µN·m (warp / weft). Stretch is not in the PRD
table, so the spike uses a provisional firm-woven default of 5000 N/m with Poisson 0.3
(µ = 1923 N/m, which is also the shear stiffness; λ = 1648 N/m). Newton's VBD membrane is
isotropic, so warp and weft stretch cannot differ.

Bending: Newton's VBD hinge energy is ½ · edge_ke · |e| · θ². On the square grid used here,
edge_ke = B / a on grain-parallel hinges reproduces the warp and weft rigidity exactly; this was
checked numerically by bending the grid onto quadratic surfaces (discrete / continuum energy
0.97 for warp and weft, the 3% being the missing boundary row). Diagonal hinges get
B_bias / (√2 a). They cannot be zero: a cell corner hangs on its diagonal hinge alone, and with
zero stiffness the strip folded freely along diagonals. The cost is twist rigidity 2 · B_bias.

Damping: Newton's VBD has no air drag or global damping, and its element damping acts on strain
rates only, so a rigid swing never decays. `run.py` adds mass-proportional damping
f = −c·m·v (c = 2 /s) as an external force. It is zero at rest, so it does not change a static
answer.

Rest criterion: every free vertex slower than 1 mm/s (0.1 mm/s for the cantilever) for 60
consecutive frames, giving up after 30 s simulated (20 s for the sphere). Frame rate 60 Hz,
10 substeps, 10 VBD iterations.

### Cantilever reference

Bending length c = (B / w)^(1/3), w = ρ_A · g (Peirce 1930): c = 21.68 mm for calico warp.
The reference tip position comes from the exact inextensible elastica
B θ'' = −w (L − s) cos θ, θ(0) = 0, θ'(L) = 0, solved by shooting with RK4. Check: at
L = 2c it gives a chord angle of 41.49°, the 41.5° of the Peirce / ASTM D1388 flexometer. The
scene's accuracy figure is the bending length that makes the elastica match the simulated tip
drop, compared with c.

## Results (Newton 1.8.0, `SolverVBD`)

| Scene | Vertices | Steps | Wall time | Rest reached | Run-to-run max difference | Accuracy |
|---|---|---|---|---|---|---|
| hanging_sheet | 2601 | 3540 (5.9 s) | 5.1 s | yes | 0 (bit-identical) | not converged: 30.7 mm change with 40 iterations, 36.5 mm with 40 substeps; max edge strain 119% at the pins, median 0.4% |
| sheet_on_sphere | 10201 | 12000 (20 s) | 86.6 s | **no** (0.042 m/s at 20 s) | **71 mm** (determinism off, see below) | no vertex inside the sphere (closest 252.1 mm from the centre) |
| cantilever_strip | 891 | 18000 (30 s) | 13.5 s | **no** (0.47 m/s at 30 s) | 0 (bit-identical) | tip drop 43.1 mm vs elastica 26.5 mm (+63%); the strip hangs almost vertically. Effective bending length at or below 10.6 mm (the elastica bound) vs 21.7 mm: about −51% |

The outputs total 1.2 MB and are not valid references, so none are committed under
`tests/scenes/oracle/`. They are regenerated with the command above.

## Why VBD misses: diagnosis

A sequence of small experiments (two free vertices hanging from a clamped cell, 10 mm grid,
B = 15 µN·m, analytic sag about 0.33 mm) isolated it:

| Membrane stretch | Settled sag |
|---|---|
| 5 N/m | 0.49–0.58 mm |
| 50 N/m | 0.99–1.21 mm |
| 5000 N/m (calico) | 9.7–10.0 mm (hangs vertically) |

At the settled state the bending force on each free vertex is 100 times its weight, measured
with Newton's own force kernel, yet the solver does not move. Newton's hinge force kernel
matches a finite-difference gradient of its energy exactly, and with gravity off the hinge
restores a displaced vertex. The fault is in the solve, not the energy:

1. Each VBD step starts from the inertial prediction x + v·dt + g·dt² and takes a fixed number
   of per-vertex Newton steps. If those do not converge, a stationary state is one where the
   iterations undo exactly g·dt² per step, not one where forces balance. The bias is about
   g·dt² · H / (N · k), with H the vertex's Hessian, k the stiffness of the mode that should
   resist, and N the iteration count.
2. Newton's membrane Hessian (stable Neo-Hookean, PSD-projected) contains an isotropic
   μ·(...)·I term whose out-of-plane part is not cancelled after projection. It adds
   out-of-plane stiffness of the order of the membrane stiffness, so H ≫ k for bending.
3. For a strip, the resisting mode is global (the moment at the clamp), so k is far smaller
   than one hinge's stiffness. Neither 2000 iterations per step nor 400 substeps per frame
   brought the cantilever below about 40 mm of drop.

The micro sags fit the bias formula. The 2.5 mm, 5000 N/m calico case sits in the worst
corner: tiny vertex masses, a stiff membrane, a soft bending stiffness and a long chain.

Other effects found on the way:
- Newton's float32 storage resolves 3e-8 m at 0.5 m from the origin, a strain of about 1e-5 on
  a 2.5 mm edge, the same order as calico's self-weight strain. Scenes therefore sit at the
  origin. This was a precaution; it did not change the results above.
- Setting `wp.config.deterministic` globally makes the collision pipeline fail to compile (a
  narrow-phase kernel uses an `atomic_max` return value). Determinism is set on the solver only.
- With body contact, Warp's RUN_TO_RUN mode allocates about 0.5 GB per iteration in a
  sort-reduce and exhausts the 8 GB GPU, so the sphere scene runs non-deterministically. Its
  two runs differed by 71 mm because the drape had not settled.
- Allocations inside CUDA graph capture fail, so `run.py` runs one plain frame before capturing.

### Style3D (`SolverStyle3D`), tried as an alternative

Style3D is projective dynamics with a global PCG solve. Its orthotropic stretch (warp, weft,
shear in N/m) and quadratic Bergou bending match D6's parameters better. On this grid the
Bergou energy matched plate bending with edge_ke = B / 3. Results on the cantilever:
- NaN on the first step when every vertex behind the clamp was pinned. It ran when only a
  2-cell clamp band was kept.
- Then unstable: after 6 s simulated the tip had risen 20 mm above the clamp and the speed was
  growing (20 nonlinear × 50 PCG iterations; 38 minutes of wall time without graph capture).

It was not pursued further.

## Newton's solvers

Newton 1.8 exports `SolverVBD`, `SolverStyle3D`, `SolverXPBD`, `SolverSemiImplicit`,
`SolverImplicitMPM`, `SolverFeatherstone`, `SolverMuJoCo`, `SolverKamino` and `SolverSteel`.
The first four handle triangle-mesh cloth. VBD was used because D5 chooses VBD and Newton's
implementation is the Apache-2.0 reference D5 cites. XPBD and SemiImplicit were not tried;
XPBD's stretch springs and per-constraint iterations face the same stiffness-ratio problem,
and SemiImplicit needs very small steps at these stiffnesses.

## Problems found

- This machine's global pip config adds an unreachable extra index
  (`pypi.ngc.nvidia.com`), which costs retries on every install. The venv carries its own
  `pip.ini` that clears it; nothing machine-wide was changed.
- The results above are from one laptop GPU (RTX 3080 Laptop), not T1.

## What M2 needs from this

1. **A decision on ground truth.** Newton 1.8's VBD, as configured here, is not ground truth
   for calico. Options:
   (a) for static scenes (hanging sheet, cantilever), a small static energy minimiser in
   `tools/oracle/` (Newton's method with a sparse direct solve) using the same energy and
   mapping. It is exact and needs no dynamics, but would add SciPy (BSD-3-Clause) as a dev
   dependency;
   (b) keep Newton for contact scenes, with tolerances set from a convergence study rather than
   one run;
   (c) re-test a later Newton release, or XPBD.
2. **An input to the D5 gate.** Fuáil's own VBD will meet the same bias if it starts from the
   inertial prediction with a fixed iteration count and uses a PSD projection that leaves
   out-of-plane membrane stiffness. Spike A's gate measures speed only. A cantilever-accuracy
   check (NFR-QUAL-01) at 2.5–5 mm with calico should sit beside it before VBD is confirmed.
3. **The format.** `docs/formats/oracle-result.md` is ready for a C++ reader: SI, Z up,
   flat arrays, mesh plus pinned vertices plus parameters, version 1.
4. **The hinge mapping.** edge_ke = B / a (grain hinges) and B_bias / (√2 a) (diagonals) holds
   only for this grid. M2's mesher output needs a general per-hinge rule (for example
   3|e|² / (A₁ + A₂) weights) and the same energy check.
5. **The stretch default.** The provisional 5000 N/m firm-woven value needs the M2 hang test,
   and Newton's isotropic membrane cannot represent separate warp and weft stretch.
