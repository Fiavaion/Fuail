# Current Status

**Last updated:** 2026-12-08
**Phase / focus:** M2 drape core, round 1 of 4 (`docs/milestones/m2-drape-core.md`), on
`m2/drape-core`. M2 prep is merged (PR #14). The owner asked on 2026-12-08 for M2 to M6 to be
built in one run without stopping at each gate (`docs/milestones/roadmap.md`). D5 decided the
same day: VBD with quality presets (ADR 0004); static oracle from a SciPy minimiser; Spike E
(NeDO, a learned solver) as a development-only spike for the owner.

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
1. **Round 1** (running): CPU solver core (`m2/sim`), project data schema 3 (`m2/data`),
   M2 prep app fixes (`m2/appfix`); merge into `m2/drape-core`.
2. **Round 2:** body contact (SDF, friction), static oracle, `fuail-cli simulate`, Spike E.
3. **Rounds 3 and 4:** GPU solver and the app's 3D viewport; samples, gathered seam, gate.

## Blockers
- **T1 access** (lab desktop, 12 GB) for every timing criterion; this laptop's numbers are indicative.
- **Spike B ground truth** (decide by M2) and the dev-only licence notes in `THIRD_PARTY.md` §3.
- **Branch protection on `main`** is not set.
- Open PRD §10 questions: Q3, Q4a, Q6 to Q8, Q10. None block M2 prep.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7; M2 prep: `docs/milestones/m2-prep.md`
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md   ·   Spikes: `docs/spikes/`
