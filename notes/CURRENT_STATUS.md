# Current Status

**Last updated:** 2026-12-09
**Phase / focus:** M2 drape core, round 4 of 4 (`docs/milestones/m2-drape-core.md`), on
`m2/drape-core`. The owner asked on 2026-12-08 for M2 to M6 to be built in one run without
stopping at each gate (`docs/milestones/roadmap.md`). D5: VBD with quality presets (ADR 0004,
amended 2026-12-09). PRD r7 (owner, 2026-12-09): NFR-QUAL-01 runs a fabric only at particle
distances up to its bending length / 1.2. **Windows first** (owner, 2026-12-09): macOS work is
parked until the Windows 11 app works (TECHNICAL_DEBT TD-002); CI's macOS job is expected red.

**Build:** Windows CTest 272/272 at `ba91017` + the GPU seam commit `b2fd2ad` (local,
2026-12-09, 378 s with `-j 6`); lint 49 translation units clean. CI at `b2fd2ad`: Windows, lint
and policy green; macOS 270/272 (TD-002).

## M2 rounds 2 and 3 in one paragraph
Body contact against a 5 mm distance grid with lagged IPC friction (C7); the built-in body is
embedded at build time; OBJ body import; body tacks. Static oracle in `tools/oracle/` agrees with
the CPU solver within nm on 5 scenes (C3). `fuail-cli simulate` meshes, drapes and exports an OBJ
that Blender 5.1 opens at the right scale with layout UVs (C12). CPU solver 3 to 4x faster, same
bits (thread count from measurements; spin-then-sleep barrier). GPU VBD solver (`fuail-sim-gpu`,
WGSL, float32 with two-part positions for contact) behind `select_solver` with CPU fallback;
parity within each scene's tolerance on D3D12 (C5). The app has a lit 3D Garment window: play,
pause, reset, quality, grab, pin, freeze, 3D placement, keyboard access, en/ga, 100/200% (C13,
C9); it drapes on the GPU when one is suitable.

## M2 round 1 in one paragraph
CPU VBD solver behind `ISolver` (`sim.hpp`, `src/sim/`): orthotropic membrane, hinge bending,
strain-rate damping, strain limit, sewing springs, welded seams, pins, tacks, frozen pieces.
Double-precision CPU state; energy-chosen substep start; per-vertex line search; a rigid step per
piece; guarded Chebyshev (ADR 0004). Scenes pass: cantilever (C1, PRD r7 scope), hang (C2),
determinism (C4), weld (C6), strain limit (C8), pins/tacks/frozen (C9), free fall, pendulum,
over-constrained pins. Scene suite about 160 s on this laptop. Schema 3 (ADR 0005) and the M2
prep app fixes (UTF-16 arguments, seam click-select, label placement, native dialogs) are in.
Spike E (`docs/spikes/spike-e-nedo.md`): NeDO not adopted (licence of the weights, no settling
at our stiffness, 2.6x over the speed gate, not deterministic); keep watching.

## M2 prep in one paragraph
Seams, fabrics and fabric assignments are in `project.json` schema 2 (ADR 0003; schema-1 files
still load). Seam commands cover segment, free, 1:N and M:N sewing, reverse and delete, all
undoable. Seams stay on their stretch through node edits, are measured per side with mismatch
and twisted detection, and the mesher pairs both sides one to one, with darts closed. A sewn
20-piece garment meshes in 0.133 s. Six provisional presets (calico, poplin, denim, wool
suiting, satin, cotton jersey), `.fufab` files and library folders with fabric commands.
OBJ export: welded or not, thin or thick, layout UVs with their real scale, mm/cm/m; checked in
Blender 5.1. The app has a Fabric panel and a Sew tool in the pattern window. Criteria:
`docs/milestones/m2-prep.md` P1–P10.

## Review (one pass, 2026-12-08)
0 blockers, 2 high, 3 medium, 1 low, all fixed: node merge kept exact only for real halves of
one curve; UTF-8 paths through `fuail::to_path` / `path_text`; library survives invalid file
names; corner drags sew the short way; typed start after end refused; NFR-PERF-04 timed on a
sewn garment.

## What's broken
- macOS (TD-002, parked): the oracle mesh differs on Apple clang; GPU friction slides too far on
  Metal.
- The cloth cannot buckle yet (compression too stiff): being fixed in round 4.
- NFR-PERF-01 (an M3 criterion): the GPU solver takes 115 ms a frame at 31k vertices with the
  body against a 33 ms target. Options that change the algorithm are the owner's call.
- The app steps the solver on the UI thread; implicit Euler over-damps swinging motion.
- The `ga` strings are machine-drafted and need a fluent reviewer.
- Smaller items are in `notes/TODOs.md`.

## Next 3 tasks (in order)
1. **Round 4** (running): buckling and the gathered seam (`m2/gather`, C11); T-shirt and circle
   skirt samples with golden scenes and settle timing (`m2/samples`, C10).
2. Merge, regenerate the garment goldens after the compression retune, one review pass, the
   Windows gate, and drive the app end to end on the samples.
3. PR `m2/drape-core` to `main`; then M3 (`docs/milestones/roadmap.md`), Windows first.

## Blockers
- **T1 access** (lab desktop, 12 GB) for every timing criterion; this laptop's numbers are indicative.
- **Branch protection on `main`** is not set.
- Open PRD §10 questions: Q3, Q4a, Q6 to Q8, Q10. None block M2 prep.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7; M2 prep: `docs/milestones/m2-prep.md`
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md   ·   Spikes: `docs/spikes/`
