# Roadmap: M2 to M6

Written 2026-12-08. The product owner asked for the rest of the build to be planned in one go
and built without stopping at each milestone gate. `PRD.md` §7 still governs scope and
acceptance. Each milestone gets its own file in this folder, with numeric tolerances, written
before its slices start. Where this file and the PRD disagree, the PRD wins.

## Decisions this plan rests on

- **D5 (owner, 2026-12-08):** Vertex Block Descent as written in D5, Gauss–Seidel by colour, on
  the CPU (reference) and the GPU. The quality presets (FR-SIM-08) choose the solver setting:
  Draft and Normal use cheaper settings for interactive draping, while Fine and the virtual
  swatch tests use the accurate setting from Spike A2 (10 substeps × 20 iterations,
  previous-position start, Chebyshev ρ = 0.95). NFR-QUAL-01 is tested at the accurate setting.
  NFR-PERF-01 stays open until T1 timings and a speed pass. The target lab machine is a desktop
  NVIDIA GPU with 12 GB; the development machine is a laptop, so its timings are indicative.
- **Oracle (owner, 2026-12-08):** static ground truth comes from a development-only minimiser
  of the same D6 energy, using SciPy, in `tools/oracle/`. Newton stays for contact scenes.
  Nothing in `tools/oracle/` is linked or shipped (D21).
- **Spike E, a learned solver (2026-12-08):** NeDO (Neural Deformable Optimizer, Apache-2.0,
  published 2026-12-04) claims to minimise the same implicit-Euler energy as VBD with far less
  sensitivity to the stiffness ratio that makes VBD slow here. A time-boxed, development-only
  spike in `tools/` runs its released checkpoint on our cantilever and drape energy (reusing the
  oracle's Python energy) and scores accuracy against the oracle and speed against the VBD gate
  setting. Adopting it would amend D5 and D23 (a learned model in the simulation path), so the
  result goes to the owner; the product keeps building on VBD behind `ISolver` meanwhile.
- **Milestone order:** M2, M3, M4, M5, M6. PRD Q3 (whether students bring paper or files) is
  still open, so M5 keeps its place before M6.

## How each milestone is built

1. Write the milestone file: deliverables, criteria with tolerances, slices.
2. Build the slices. Slices that touch disjoint files run in parallel, each on its own branch.
3. One fresh-context review of the milestone's diff against its criteria. Its findings are
   fixed in one pass.
4. CI green on Windows and macOS from the same commit; merge to `main`.
5. Update `notes/CURRENT_STATUS.md`, then start the next milestone.

Work stops early only for something that needs the owner: a change to a binding decision
(D1 to D23) or an open question (§10), a dependency outside the D14 allowlist, network code
other than the AI endpoint, CI configuration, or a tag or release.

## Milestones and their slices

| Milestone | Rounds of slices |
|---|---|
| **M2 drape core** | (1) CPU solver and property sampler with analytic scenes; static oracle; app fixes from M2 prep. (2) Body collision with an SDF and friction; project data for pins, placement and the body; `fuail-cli simulate`. (3) GPU solver behind `ISolver`; lit viewport and simulation tools in the app. (4) Sample T-shirt and circle skirt, gathered seam, settle and penetration tests; gate |
| **M3 avatar and collisions** | (1) Body model runtime with measurement fitting, tapes, presets, size-chart CSV, poses and arrangement points. (2) Cloth–cloth and self-collision (vertex–triangle, edge–edge) on CPU and GPU. (3) Interpenetration recovery, live update with state transfer, seam properties, fold lines, elastic, layers; custom avatar import (OBJ, glTF, FBX). (4) Strain and pressure overlays; layer, pleat and dart-edit scenes; gate |
| **M4 fabric, painting and presentation** | (1) All 12 presets, measurement wizard, virtual swatch tests, appearance. (2) Painted property maps: storage, sampling, resampling, brushes in 2D and 3D, interfacing, overlays. (3) PBR viewport with sheen, image-based lighting, shadows, textures, stills, turntable, video through FFmpeg, navigation styles; glTF export. (4) Strengthen and Solidify; fit report stage 1 with the planted-defect set; gate |
| **M5 paper to digital and back** | (1) Photo digitiser: markers, rectification, tracing, curve fitting; scanned images. (2) PDF import and tiled PDF export; DXF-AAMA export; GarmentCode import. (3) Slash and spread, starter blocks, pleat and tuck tools. (4) Fabric from a photo (inverse simulation); synthetic test set; gate |
| **M6 motion, export and release** | (1) BVH and FBX import, retargeting presets, walk library, runway timeline, simulation cache. (2) USD export, axis and scale presets, Alembic if Q8 asks for it. (3) Layouts, machine config, credits, help, sample projects, installers. (4) Fit tutor stage 2 with the knowledge base; complete Irish strings; gate |

## Criteria that need people or hardware

The build can make these checkable but cannot pass them alone. Each milestone file marks them,
and they stay open until the owner supplies what they need.

| Milestone | Criterion | Needs |
|---|---|---|
| M0 to M3 | Timings on T1 (NFR-PERF-01, 02, 04, 06; M2 settle time) and on a Mac | the lab PC; a Mac |
| M5 | Photo test set (30 photos, 3 phones), auto-trace edit counts | photos of real pieces |
| M5 | Printed PDF test squares on two printers | printers |
| M5 | Fabric from a photo on 5 physical swatches | swatches, a scale, a camera |
| M6 | In-house catwalk clips with signed performer releases | the capture studio |
| M6 | USD in Maya and Unreal | those applications |
| M6 | Signed and notarised macOS build | an Apple developer account |
| M6 | Fit tutor judged by a fashion tutor; knowledge base sign-off (Q10) | a fashion tutor |
| M6 | Irish text reviewed by a fluent reader | a reviewer |
| M6 | Lab pilot with five students | the lab |
