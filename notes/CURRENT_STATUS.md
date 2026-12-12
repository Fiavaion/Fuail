# Current Status

**Last updated:** 2026-12-12
**Phase / focus:** M3 avatar and collisions (`docs/milestones/m3-avatar-collisions.md`), on
`m3/avatar-collisions`, rounds 1 to 3 merged, round 4 (samples and scenes) under way. M2 is built
and reviewed on `m2/drape-core`; PR #15 to `main` waits for the owner. The owner asked on
2026-12-08 for M2 to M6 in one run without stopping at each gate, and on 2026-12-10 to keep going
until told to stop. D5: VBD with quality presets (ADR 0004). **Windows first** (owner,
2026-12-09): macOS is parked (TECHNICAL_DEBT TD-002); CI's macOS job is expected red.

**Build:** targeted tests only since the M2 gate; the M3 gate is not run yet.

## M3 so far in one paragraph
Avatar runtime v2 (ADR 0006), project data schema 4 (ADR 0007), CPU collisions (ADR 0008: hash
grid, VF/EE/body pairs, bounds, layers, pull-out). Measurements and fitting (C1, C3, C4),
arrangement points that keep the T-shirt clear of five body sizes (C6), glTF and FBX avatar import
with a CC0 corpus (C7), the Avatar panel with tapes, presets in one undo, a worker-thread fit and
3D handles for an imported body (C18, C7). Live update (C12, C14): parameter patches, remesh with
state transfer through pattern coordinates, the CPU solver on a worker thread. C12's "edit's own
displacement" is read as the move once the edited garment rests again. Strain and pressure
overlays with a viridis legend and a readout (C15; pressure from static equilibrium, computed off
the window thread). GPU collisions (C16), the base-radius re-detection with an in-query nearest
rule, and the start-of-sim pull-out are merged; unit 224/224 and GPU scenes 10/10 pass at 1e4ff82.
Since (2026-12-12): layer sides judged by each piece's facing from the body and by the nearest
other-layer pair only (ADR 0008), on CPU and GPU; the pleated skirt (C10's 24 pleats) settles
with 0 crossings and has its golden; pleat folds pressed at 180 degrees. GPU vertex solve runs a
workgroup per node (289 ms a frame at 31k vertices, from 316). The GPU poncho's "never settles"
was the scene, not the GPU: the CPU also swings again after its chance 10 calm frames, so that
parity scene now compares at a fixed 12 s. GPU scenes 11/11, unit 224/224 at 51d83b1.
Open: the lined jacket (start gaps about 200 mm at the side seams, 295 mm widest after 900 frames;
a new arrangement is being built on `m3/jacket-fold`), then C9 (shirt under jacket).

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
- The lined jacket sample does not close its seams (arrangement; in progress on `m3/jacket-fold`),
  so C9 cannot pass yet.
- The T-shirt placed by arrangement points alone drapes badly (`notes/TODOs.md`).
- macOS (TD-002, parked).
- NFR-PERF-01: the GPU solver takes about 289 ms a frame at 31k vertices on the body (target
  33 ms): detection 123 ms, vertex solve 99 ms, rigid step 33 ms. See Blockers.
- The `ga` strings are machine-drafted and need a fluent reviewer.
- Smaller items are in `notes/TODOs.md`.

## Next 3 tasks (in order)
1. Land the lined jacket's arrangement and golden; run C9; decide on the `bend` placement
   feature (commit 2b26434) by whether the jacket uses it.
2. One verify pass on M3, then the Windows gate (full suite; C1's fit timing on an idle machine).
3. M4 (`docs/milestones/roadmap.md`).

## Blockers
- **T1 access** (lab desktop) for every timing criterion; this laptop's numbers are indicative.
- **PR #15** (`m2/drape-core` to `main`) and the M2 decisions: C10's settled reading, C5 in CI,
  the PRD's Newton wording for C3.
- **M3 readings to confirm:** C7 "export" is met by the body travelling in the `.fuail`; a body
  exporter comes with USD in M6. C12's displacement as above.
- **NFR-PERF-01 (M3 criterion):** 289 ms against 33 ms on the laptop GPU. No execution change
  measured so far closes a 9x gap (fewer iterations: 204 ms at 5x6). Closing it needs an
  algorithm change (detecting less often than every substep, or fewer rigid steps), which moves
  CPU results and goldens too, or a re-agreed target measured on T1.
- **Branch protection on `main`** is not set.
- Open PRD §10 questions: Q3, Q4a, Q6 to Q8, Q10.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7; M2 prep: `docs/milestones/m2-prep.md`
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md   ·   Spikes: `docs/spikes/`
