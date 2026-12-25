# Current Status

**Last updated:** 2026-12-25
**Phase / focus:** M5 paper to digital, and back (`docs/milestones/m5-paper-digital.md`), built and
reviewed on `m5/paper-digital`. M6 (`docs/milestones/m6-motion-release.md`) is under way on
`m6/motion`. PRs #15 (M2 to `main`), #16 (M3) and #17 (M4) wait for the owner. The owner asked on
2026-12-08 for M2 to M6 in one run without stopping at each gate. D5: VBD with quality presets (ADR
0004). **Windows first** (owner, 2026-12-09): macOS is parked (TECHNICAL_DEBT TD-002); CI's macOS
job is expected red.

## M5 in one paragraph
Printed calibration sheets, photos and scans made flat at 1:1 and traced (ADR 0012), PDF patterns
and GarmentCode files in, tiled and single-sheet PDF and DXF-AAMA out, pleats, tucks, slash and
spread and walked seams, starter blocks drafted from the body, and bending stiffness from a photo of
a draped circle of cloth. Import, tracing pictures and export are in the app at last (missing since
M1). One review pass (2026-12-25), 24 findings. Fixed but two: C15's 15% is missed by some fabrics
(TD-008, owner), and the 60 s limit of FR-AI-01d is only recorded here, 50 to 90 s on this laptop
(owner, T1). Trouser and sleeved-bodice blocks drape with slight faults (TD-009). The real photos,
printers and swatches of C5, C10 and C19 are the owner's.

**Gate, Windows, 2026-12-25:** `ctest --preset windows` in three parts at d79b11f: quick tests 421
of 421, GPU and windows 20 of 20 (one was run after its program was built), scenes and garments 104
of 104.

## M4 in one paragraph
Painted property maps and interfacing (ADR 0009), brushes in both windows with overlays in real
units, all 12 fabrics, the measurement wizard and virtual swatch tests (ADR 0010), fabric looks and
prints, the PBR viewport with computed environments, stills to 4K, turntables, video through FFmpeg,
two navigation styles and glTF (ADR 0011), Strengthen and Solidify, and the fit report
(`docs/formats/fit-report.md`). The collar falls 169 mm in plain poplin and 0.6 mm with medium
fusible; the neck-to-hem dress is a golden. One review pass (2026-12-24): 0 blockers, 1 high, 9
medium, 7 low. Fixed all but two: the environments are not CC0 images (owner), and a swatch-test
exception that no input was found to cause was left alone. Writing a test the review asked for
showed that drag lines had been read at half their strength and in the wrong direction; fixed. How
the scenes read C1, C2, C13, C14, C17 and C18 is written in the milestone file.

**Gate, Windows, 2026-12-24:** `ctest --preset windows` in four parts at cb3a6e5 (no code change
since 805cae3). Quick tests 371 of 374; the three failures were in the tests themselves, fixed in
e0caa2f and re-run green. Lighter scenes 80 of 80, GPU 20 of 20, garments 8 of 8.

## M3 in one paragraph
Avatar runtime v2 (ADR 0006), project data schema 4 (ADR 0007), collisions on both solvers (ADR
0008), measurements and fitting, arrangement points, OBJ, glTF and FBX avatars, live update, strain
and pressure overlays, the Avatar panel, and all five sample garments with goldens. The layer test
(C9: shirt under the lined jacket, arms raised and lowered) and the pleated skirt (C10) end with
nothing inside the body and no crossing. Compiled GPU shaders are kept between runs, and the app
drapes on the CPU rather than wait for them. One review pass (2026-12-24): 0 blockers, 8 high,
5 medium, 6 low. Fixed: a stopped body kept dragging cloth along (36 mm of drift in the scene, none
now); a welded seam whose piece is moved away is sewn shut again instead of snapping; importing a
body keeps arranged pieces in place; damaged and truncated glTF files are refused and their data
files travel with the project; solver errors reach the user; the custom tape (FR-AVA-03) is in the
app. How the scenes read C7, C8, C9, C11 and C12 is written in the milestone file.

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
- NFR-PERF-01: the GPU solver takes 345 to 370 ms a frame at 31k vertices (target 33 ms).
- In the app, the sample jacket put on over the sample shirt can catch its sleeves on the shirt's
  cuffs; C9's scene starts them further up the arms.
- macOS (TD-002, parked).
- The `ga` strings are machine-drafted and need a fluent reviewer.
- Smaller items are in `notes/TODOs.md`.

## Next 3 tasks (in order)
1. M6: a garment on a walking body (C7, C9), then the runway in the app.
2. M6: USD, the sample projects' debts (TD-003, TD-004, TD-005), layouts, installer, fit tutor.
3. macOS (TD-002), when the owner takes it off hold.

## Blockers
- **T1 access** (lab desktop) for every timing criterion; this laptop's numbers are indicative.
- **PR #15** (`m2/drape-core` to `main`) and the M2 decisions: C10's settled reading, C5 in CI,
  the PRD's Newton wording for C3.
- **M3 readings to confirm:** C7, C9, C11 and C12, as written in the milestone file.
- **M4 readings to confirm:** C1, C2, C14 (computed lights in place of CC0 images) and C18, as
  written in the milestone file. The fit report's thresholds need a fashion tutor's view.
- **M5 readings to confirm:** C15 (TD-008), C13 (TD-009) and C17, and real photos, printers and
  swatches for C5, C10 and C19.
- **NFR-PERF-01 (M3 criterion):** 345 to 370 ms against 33 ms on the laptop GPU. No execution
  change measured so far closes a 10x gap. Closing it needs an algorithm change (detecting less
  often than every substep, or fewer rigid steps), which moves CPU results and goldens too, or a
  re-agreed target measured on T1.
- **Branch protection on `main`** is not set.
- Open PRD §10 questions: Q3, Q4a, Q6 to Q8, Q10.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7; M2 prep: `docs/milestones/m2-prep.md`
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md   ·   Spikes: `docs/spikes/`
