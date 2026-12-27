# Spike E: NeDO (Neural Deformable Optimizer)

**Question.** NeDO (Zhou, Zhou, Cao, Macklin, Chen, December 2026) says it minimises the same
implicit-Euler energy as VBD while being far less sensitive to stiffness ratio. Would it fix our
VBD solver's slow convergence on stiff membranes and near-rigid motion at an acceptable cost,
accuracy and licence? Adopting it would amend D5 and D23, so this report is evidence for the
product owner, not product code.

**Answer, in short.** Not now. Keep watching. The released checkpoint cannot ship: it was trained
on SMPL bodies, and the SMPL licence forbids using SMPL to train networks for commercial use. On
our test scenes the checkpoint was accurate only inside its training range of materials. With the
membrane stiffness of our presets (about 4000 N/m), the cantilever never came to rest and the
stiff pendulum swung at 40 to 47% of the rigid-body speed. That is the VBD symptom we hoped NeDO
would fix. At 30k vertices it ran at 3 to 12 frames per second on this laptop GPU, against the
30 frames per second the gate needs. It is not bit-reproducible. The training code is released
and training is self-supervised, so a clean retrain on our own data is possible. That is what
would make it worth a second look.

Evaluated: `zhojyu/nedo` commit `5f9e94f` (2026-12-08), checkpoint `checkpoints/2026-12-08.pt`.
Machine: Windows 11, RTX 3080 Laptop GPU 8 GB (driver 610.62), WSL2 Ubuntu 26.04, Python 3.14.10,
torch 2.14.1+cu126, warp-lang 1.18.0, as pinned by NeDO's `environment.yml`. The CPU was shared
with other work during every run (37% load sampled at the end), so all timings were taken under
load.

## 1. Licences

| Item | Licence / source | Allowlist (D14) |
|---|---|---|
| Code | Apache-2.0 (`LICENSE`; README "License" section). The DAT collision code is adapted from Newton (Apache-2.0) | Pass |
| Checkpoint | `checkpoints/2026-12-05.pt` and `2026-12-08.pt` (462 KB each) sit in the repo itself, so they come under the repo's Apache-2.0 licence. There is no separate model licence and no external host | The file's own licence passes, but see training data |
| Training garments | HOOD and ContourCraft data, both from Google Drive links in their READMEs. Code is MIT (`LICENSE` in both repos). No licence is stated for the data archives | Unclear |
| Training motions | VTO-Dataset (`isantesteban/vto-dataset`): no licence file, so all rights are reserved. Its motions are CMU mocap "converted to SMPL format in SURREAL". SURREAL's licence allows "non-commercial scientific research" only | **Fail** |
| Body model | SMPL v1.1.0 (README "Training Data"). The SMPL model licence says "Any other use, in particular any use for commercial purposes, is prohibited" and "prohibits the use of the Software to train methods/algorithms/neural networks/etc. for commercial use of any kind" (smpl.is.tue.mpg.de/modellicense.html) | **Fail** (also D11) |

Shipping the released weights in an MIT product would breach D11 and D14. Training is
self-supervised: the loss is the physical energy, so no simulated ground truth is needed
(`nedo/train/`, `train.yaml`). It needs only garment meshes and body motions. A retrain on
MakeHuman/Anny bodies (D11), our own or CC0 garments, and CC0 or CC BY motions (D12) would remove
the licence problem. The README reports training takes 48 min on one RTX 4090, using about 9 to
10 GB of GPU memory.

## 2. Runtime needs and portability

- **CUDA only.** `resolve_device()` raises "NeDO requires a CUDA GPU". It depends on PyTorch 2.14
  (cu126), NVIDIA Warp 1.18 for the energy, collision and DAT kernels, Triton for the fused
  network (`nedo/nn/fused.py`, fp16 `tl.dot` on tensor cores), and CUDA graphs. Tested on Linux
  only. It ran under WSL2 once a Python with development headers was in place, because Triton
  compiles a C stub at runtime. No admin rights were needed.
- **The network is small.** It is a graph optimiser of width 96 and depth 1, with about 114k
  parameters. Per vertex and per iteration it takes 9 gradient and history features, encodes
  them with an MLP, runs one neighbour-mean block (96→384→96 GELU), predicts a direction, and
  sets one global step scale through a mesh-wide mean pool. That is about 0.1 MFLOP per vertex
  per iteration, or about 6×10¹⁰ FLOP per 1/30 s frame at 30k vertices, 10 iterations and
  10 substeps. That is about 1.8 TFLOP/s at 30 fps, well within a 3070 Ti's fp32 throughput even
  without tensor cores.
- **A WGSL port is realistic.** It is plain small MLPs, a gather over CSR neighbours, two
  mesh-wide reductions per iteration (gradient RMS and the mean pool), the same membrane and
  hinge energy we already have, and DAT truncation (Newton-derived, which we would need anyway
  for self-collision). Using fp16 would need Dawn's `shader-f16`; matrix units would need the
  experimental subgroup-matrix extension. Without these, use fp32 for the port. Rough size: 3 to
  6 weeks for the port and its validation, plus a data and retraining pipeline (1 to 2 weeks).
  D3 (no CUDA) survives a port; it does not survive running NeDO as it is.

## 3. Cantilever accuracy

Scene: the same rule as `tests/scenes/analytic/cantilever_test.cpp`. The overhang is
round(2c/h) cells, the strip is 25 mm wide, and it is clamped by pinning the first three columns
(`x ≤ 0`). It runs at NeDO's dt = 1/300 s with 30 iterations, DAT on, and mass damping 4/s for
15 s. The bending length is fitted from the tip drop with the exact elastica, as in our test.
Scripts: `harness.py` and `run_cantilever.py` (kept in the untracked scratch area).

**Material mapping.** Density in kg/m² maps directly. NeDO's hinge energy is ½·w·θ² with
w = `edge_ke`·|e|. I set w per hinge to our `3|e|²/(A₁+A₂)·B`, the same as our VBD but without
its β(ψ) grain-angle correction. That corresponds to `edge_ke` of 9.0–12.7 mN (calico, 5 mm),
4.5–6.4 mN (calico, 10 mm), 0.9–1.3 mN (satin, 5 mm) and 0.45–0.64 mN (satin, 10 mm). The
checkpoint was trained on `edge_ke` from 0.001 to 5 mN, so calico is outside that range.
NeDO's membrane is isotropic neo-Hookean (`tri_ke` = μ, bulk = `tri_ka` + `tri_ke`). It cannot
represent warp/weft orthotropy or fabric's low shear (calico: 60 N/m shear against 5000 N/m
stretch), and it has no strain limit and no bend stiffening. I ran two membranes:
- **trained:** μ 25, ka 50 N/m, inside the training range of 5–25 and 10–50 N/m, about 75 N/m uniaxial;
- **realistic:** μ = ka = 1500 N/m, about 4000 N/m uniaxial, close to our calico and satin stretch.

Satin's density of 0.09 kg/m² is also just below the training range of 0.1–1.0.

**Reference.** The analytic elastica also measures our discretisation, so I separated solver error
from discretisation error. A damped Newton solve, in double precision on a copy of NeDO's own
energy, found the exact static minimum (residual < 1e-9 of the strip's weight; `static_ref.py`).

Tip drop in mm. "NeDO" is the mean over the last second, with the range in that second in brackets.

| Case | Membrane | NeDO | Same-energy minimum | Analytic elastica | Verdict |
|---|---|---|---|---|---|
| Calico warp, 5 mm | trained | 20.21 [20.21, 20.21] | 20.21 | 30.21 | Settled; solver error 0.0% |
| Calico warp, 10 mm | trained | 12.1 [8.5, 15.3] | 16.39 | 22.72 | Never settled |
| Satin weft, 5 mm | trained | −8.1 [−19.3, 5.5] | 12.55 | 16.97 | Never settled; tip above the clamp |
| Satin weft, 10 mm | trained | 6.0 [−16.1, 13.7] | 8.45 | 9.53 | Never settled |
| Calico warp, 5 mm | realistic | −25.4 [−39.2, −8.5] | 20.14 | 30.21 | Never settled |
| Calico warp, 10 mm | realistic | 0.6 [−34.3, 38.8] | 16.32 | 22.72 | Never settled |
| Satin weft, 5 mm | realistic | −9.3 [−22.7, 7.4] | 12.44 | 16.97 | Never settled |
| Satin weft, 10 mm | realistic | −2.9 [−19.9, 19.4] | 8.32 | 9.53 | Never settled |

Extra calico runs (8 s each; `run_variants.py`):
- With the trained membrane, a 100 mm-wide strip settles at 5 mm, at 2.5 mm, with 10 iterations, and with damping 8/s.
- With the realistic membrane, the strip still never settles at 5 or 10 mm, whether 100 mm wide, with 10 iterations, or with damping 8/s.
- The only realistic-membrane run that settled was at 2.5 mm (820 vertices).
- With DAT off, which is how NeDO's own beam example runs, the calico strip blew up to NaN after about 10 steps: the learned step scale ran away. DAT clamps that scale, so its collision machinery is needed even with no contact in the scene.

Reading the table:
- Where NeDO settles, it lands on the exact minimum. The +27.5% error against the analytic
  elastica comes from my uncalibrated hinge mapping on a uniform-diagonal grid, which NeDO
  inherits. With our β-corrected weights it would inherit our VBD's 2.5%.
- Elsewhere the checkpoint does not converge. It keeps the strip moving by tens of millimetres
  after 15 s. That failure is in the regime we care about: real stretch stiffness and light,
  limp satin.
- I did not run the 5 mm satin and 10 mm calico cases with our calibrated weights.

## 4. Near-rigid motion: corner pendulum

A 200 mm square sheet (density 400 g/m², h = 10 mm, 441 vertices) is pinned at one corner
vertex and released flat from rest. There is no damping, and DAT is on. Rigid-lamina estimate:
I = 7ma²/12 about the corner, peak centre-of-mass speed **1.54 m/s**, reached after **0.24 s**
(exact large-amplitude quarter period). The point-mass upper bound is 1.67 m/s.
Script: `run_pendulum_speed.py pendulum`.

| Bending B (µN·m) | Membrane | Peak CoM speed | % of rigid | Time of peak |
|---|---|---|---|---|
| 120 (denim) | trained | 1.44 m/s | 93% | 0.27 s |
| 120 | realistic | 1.53 m/s | 99% | 0.88 s, after a slow first swing |
| 10 000 (card-stiff) | trained | 3.73 m/s | 242% | 0.55 s; gains energy, above the 1.67 m/s physical bound |
| 10 000 | realistic | 0.72 m/s | 47% | 1.02 s |
| 10 000, h = 5 mm (1681 vertices) | realistic | 0.61 m/s | 39% | 1.20 s |

The stiff, near-rigid sheet with realistic membrane stiffness swings at less than half the rigid
speed and arrives 4 to 5 times late. That is the same symptom VBD shows. Only the soft
trained-range sheet with moderate bending behaves physically.

## 5. Speed

A sheet with 10 mm spacing, density 150 g/m², calico bending, trained-range membrane, self-contact
and DAT on, CUDA graphs on, and dt = 1/300 s (10 steps per 1/30 s frame; the checkpoint was
trained only at this dt). Timed over 60 frames after 30 warm-up frames, with
`torch.cuda.synchronize()` around each frame. The CPU was under shared load.

| Scene | Vertices | Iterations | ms per frame, mean (p90) | Frames per second |
|---|---|---|---|---|
| Curtain, pinned along its top edge (little contact) | 10 000 | 30 | 80 (82) | 12.4 |
| Curtain | 10 000 | 10 | 31 (33) | 32 |
| Curtain | 29 929 | 30 | 217 (222) | 4.6 |
| Curtain | 29 929 | 10 | 85 (93) | 11.8 |
| Sheet pinned at 2 corners (folds, heavy self-contact) | 10 000 | 30 | 85 (93) | 11.8 |
| Sheet pinned at 2 corners | 10 000 | 10 | 40 (55) | 24.8 |
| Sheet pinned at 2 corners | 29 929 | 30 | 412 (775) | 2.4 |
| Sheet pinned at 2 corners | 29 929 | 10 | 310 (626) | 3.2 |

NFR-PERF-01 needs 33 ms per frame at 30k vertices on a 3070 Ti desktop, a GPU of similar class
to this laptop's. The best case, 10 iterations with little contact, is 2.6 times too slow. The
default 30 iterations are 6.5 times too slow, and with folding self-contact 9 to 12 times. The
paper's 65 FPS figure (45k triangles, 5 iterations, RTX 4090) was not reproduced; it is for a
different scene and GPU. Peak GPU memory was 540 MB at 30k vertices.

## 6. Determinism

The 10k-vertex corner-pinned sheet was run three times from the same state in one process.
- After one step (dt = 1/300 s), runs 1 and 2 already differ by up to 14.5 µm.
- After 60 frames, the runs differ by up to 41.0 mm (runs 1 and 2) and 42.6 mm (runs 1 and 3).

The cause is float `atomic_add` scatter in the Warp energy kernels (38 call sites in
`nedo/energy/kernels.py`). Only the network's mean pool uses fixed-point atomics. A port could
make this deterministic, as our VBD is, but NeDO as released does not meet NFR-QUAL-03, which in
any case stays with the CPU VBD reference.

## 7. Recommendation: keep watching; reject the released checkpoint

| Option | Amends | Cost | Verdict |
|---|---|---|---|
| Adopt as the default solver | D5 (learned optimiser replaces VBD), D23 (a learned model in the simulation path, which D23 forbids), D3 (CUDA) unless ported to WGSL, D11 (SMPL-trained weights). NFR-QUAL-03/04 would need the CPU path to stay VBD | Retrain on clean data, wide-range materials and anisotropy (2 to 4 weeks with uncertain outcome), WGSL port (3 to 6 weeks), and a second solver to validate against the first | Reject: fails on licence, convergence at real stiffness, and speed |
| Adopt as an optional GPU path | D5 (a second GPU solver), D23 (learned model in the simulation path, even if optional), D3 if run through CUDA | As above, plus keeping two GPU solvers in step (NFR-QUAL-04) | Not yet: no evidence it beats VBD on our materials |
| Keep watching | Nothing | Re-test when Newton's `SolverNeDO` (newton-physics/newton-neural PR #8) or a checkpoint trained on licence-clean data and fabric-range stiffness appears; this spike's scenes re-run in about an hour | **Recommended** |
| Reject | Nothing | None | Reasonable too; I prefer watching, because the architecture is small and portable and the training is self-supervised |

What would change the answer: a retrain whose material ranges cover real fabric (stretch 10² to
10⁴ N/m, bending 0.5 to 150 µN·m, density 35 to 500 g/m², orthotropic membrane) that then
settles both cantilevers and swings the stiff pendulum within 10% of the rigid estimate. That
would be worth a costed D5 and D23 amendment. Even then, the VBD convergence problem should be
fixed on its own terms first (spikes A2 to A4), because NeDO inherits our discretisation and
would not replace the CPU reference.
