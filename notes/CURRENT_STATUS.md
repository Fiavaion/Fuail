# Current Status

**Last updated:** 2026-12-09
**Phase / focus:** M2 drape core, round 2 of 4 (`docs/milestones/m2-drape-core.md`), on
`m2/drape-core`. The owner asked on 2026-12-08 for M2 to M6 to be built in one run without
stopping at each gate (`docs/milestones/roadmap.md`). D5: VBD with quality presets (ADR 0004,
amended 2026-12-09). PRD r7 (owner, 2026-12-09): NFR-QUAL-01 runs a fabric only at particle
distances up to its bending length / 1.2.

**Build:** Windows CTest 217/217 non-scene plus 14/14 scenes at `02f6673` + `bba2a6b` (local,
2026-12-09); CI at `40f42e6` re-running after the macOS `std::jthread` fix (LESSON-BUILD-011).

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
- No body contact, GPU solver or 3D viewport yet (rounds 2 and 3), so the app's 3D view is still
  empty. Implicit Euler over-damps swinging motion (pendulum keeps 65% after 3 periods at Normal).
- The solver and the project carry duplicate set-up types until `m2/cli` merges.
- The `ga` strings are machine-drafted and need a fluent reviewer.
- Smaller items are in `notes/TODOs.md`.

## Next 3 tasks (in order)
1. **Round 2** (running): body contact (`m2/contact`), oracle minimiser (`m2/oracle`), project
   build + `fuail-cli simulate` (`m2/cli`); then wire `scene.body` and body tacks, and the
   oracle's sphere scene.
2. **Round 3:** GPU solver with parity scenes (C5); the app's lit 3D viewport and simulation tools.
3. **Round 4:** T-shirt and circle skirt samples, gathered seam, Draft/Normal tuning, one review, gate.

## Blockers
- **T1 access** (lab desktop, 12 GB) for every timing criterion; this laptop's numbers are indicative.
- **Branch protection on `main`** is not set.
- Open PRD §10 questions: Q3, Q4a, Q6 to Q8, Q10. None block M2 prep.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7; M2 prep: `docs/milestones/m2-prep.md`
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md   ·   Spikes: `docs/spikes/`
