# Current Status

**Last updated:** 2026-12-08
**Phase / focus:** M2 prep, the parts of M2 that do not depend on the solver (D5), is built,
reviewed and fixed on `m2/foundation` (PR #14). M1 is closed: the owner accepted two DXF
exporters for A1 on 2026-12-08. M0 is open only for owner and hardware items (D5 after T1
timings).

**Build:** CTest 199/199 on Windows at `c2b7d5c`; clang-tidy passes on 36 translation units.
CI on PR #14: see the latest run (Windows, macOS, Linux lint, policy, DCO).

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
- There is no cloth solver yet (D5 waits for T1 timings), so the 3D view is empty and OBJ
  export writes the flat layout.
- The `ga` strings are machine-drafted and need a fluent reviewer.
- Smaller items are in `notes/TODOs.md` (app command line on Windows, seam click-select, label
  placement, NFR-QUAL-05 timing under heavy load).

## Next 3 tasks (in order)
1. **Merge PR #14** into `main` once CI is green on Windows and macOS.
2. **T1 and Mac timings** of the VBD gate settings, then the owner's D5 decision.
3. **M2 proper** after D5: `ISolver`, the D6 material model on CPU and GPU, analytic scenes.

## Blockers
- **D5 decision** (product owner, after T1 timings). **T1 access** (lab PC, RTX 3070 Ti).
- **Spike B ground truth** (decide by M2) and the dev-only licence notes in `THIRD_PARTY.md` §3.
- **Branch protection on `main`** is not set.
- Open PRD §10 questions: Q3, Q4a, Q6 to Q8, Q10. None block M2 prep.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7; M2 prep: `docs/milestones/m2-prep.md`
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md   ·   Spikes: `docs/spikes/`
