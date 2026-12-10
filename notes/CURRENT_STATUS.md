# Current Status

**Last updated:** 2026-12-10
**Phase / focus:** M2 drape core, gate (`docs/milestones/m2-drape-core.md`), on
`m2/drape-core`: all four rounds merged, one review pass done and fixed. The owner asked on 2026-12-08 for M2 to M6 to be built in one run without
stopping at each gate (`docs/milestones/roadmap.md`). D5: VBD with quality presets (ADR 0004,
amended 2026-12-09). PRD r7 (owner, 2026-12-09): NFR-QUAL-01 runs a fabric only at particle
distances up to its bending length / 1.2. **Windows first** (owner, 2026-12-09): macOS work is
parked until the Windows 11 app works (TECHNICAL_DEBT TD-002); CI's macOS job is expected red.

**Build:** see the gate record in the M2 round 4 paragraph below. CI's macOS job is expected red
(TD-002).

## M2 round 4 and the gate in one paragraph
Buckling (per-class compression ratios) and the gathered seam (C11); T-shirt and circle skirt
samples with golden drapes (C10: 263 and 374 frames at Normal on the CPU, 135 s and 188 s here,
about 35 s on the laptop GPU; the under-10 s check needs T1). Pins at 1e4 N/m (1e5 left pinned
cloth chattering); the oracle minimiser also accepts a remaining Newton step under 1 nm. The
viewport draws the garment 2 mm nearer the eye so skin no longer shows through cloth that rests
inside its thickness. Review (one pass, 2026-12-10): 0 blockers, 3 high, 3 medium, 5 low. Fixed:
welded seams stay closed through pin, grab and freeze updates (both solvers, new scene); the
Garment view's keys act only while the view has focus, so Space and the arrows no longer double
up with ImGui navigation; a body-contact GPU/CPU parity scene that runs on any adapter and fails
with the grid half a cell off; gather sign changes above a 1 mm floor; CPU slide within 2% of the
rigid block; a stale comment. Left for the owner: see Blockers.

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
- NFR-PERF-01 (an M3 criterion): the GPU solver takes 115 ms a frame at 31k vertices with the
  body against a 33 ms target. Options that change the algorithm are the owner's call.
- The app steps the solver on the UI thread; implicit Euler over-damps swinging motion.
- The `ga` strings are machine-drafted and need a fluent reviewer.
- Smaller items are in `notes/TODOs.md`.

## Next 3 tasks (in order)
1. PR `m2/drape-core` to `main` once CI's Windows, lint and policy jobs are green.
2. The owner's M2 decisions (Blockers below).
3. M3 (`docs/milestones/roadmap.md`), Windows first.

## Blockers
- **T1 access** (lab desktop, 12 GB) for every timing criterion; this laptop's numbers are indicative.
- **Owner decisions for M2:** (1) C10's settled reading: the tests judge net movement over 10
  frames; by the fastest vertex in any one frame neither sample settles (a few vertices keep
  twitching). (2) C5 in CI: hosted runners have only a software adapter, where the drape and
  poncho parity scenes would take hours; they run on the development GPU, the new body-contact
  scene runs everywhere. (3) PRD M2 still says the oracle scenes agree with Newton; C3 uses the
  in-house minimiser (decision 2026-12-08) and the PRD has not been amended.
- **Branch protection on `main`** is not set.
- Open PRD §10 questions: Q3, Q4a, Q6 to Q8, Q10. None block M2 prep.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7; M2 prep: `docs/milestones/m2-prep.md`
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md   ·   Spikes: `docs/spikes/`
