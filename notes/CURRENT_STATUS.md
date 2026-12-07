# Current Status

**Last updated:** 2026-12-07
**Phase / focus:** M0 is open only for owner and hardware items; M1 starts (owner decision
2026-12-07: build M1 overnight, merge green slices, decide D5 after T1 timings).
- Spikes A to A4, B, C and D and the app shell are merged or in review.

**Build:** green in CI on Windows (`windows-2025-vs2026`, WARP D3D12) and macOS (`macos-15`,
Metal), and on the development laptop (VS 2026 Build Tools 18.12).
**Tests:** CTest on the laptop: 26/26 product tests, plus 7/7 Spike A tests.

## Spike A4 in one paragraph
Patch Gauss–Seidel VBD (colour by colour inside 256-vertex tiles, one dispatch per
iteration) is accurate, stable and matches the CPU at A2's setting (10 × 20, ρ 0.95), but is no
faster than plain Gauss–Seidel. Interleaved timings at 30k on the laptop: Gauss–Seidel
57–68 ms, Jacobi 45–60 ms, patches 59–67 ms, against 16.7 ms; nearest misses 23–33 ms. The
laptop drifts 13–36% as it warms, so only interleaved runs rank variants (LESSON-PERF-003).
Untried lever: fewer colours (the VBD paper's cloth uses 3; our grid needs 7). Report:
`docs/spikes/spike-a4-patch.md`.

## What's broken
- There is no accepted cloth solver design yet (D5 waits for T1 timings).
- The `ga` strings are machine-drafted and need a fluent reviewer.

## Next 3 tasks (in order)
1. **M1 slices** (PRD §7): pattern model, SVG and DXF-AAMA import, meshing, save/load and undo,
   CLI, SVG export.
2. **T1 and Mac timings** of the three VBD gate settings and their nearest misses, then the
   owner's D5 decision.
3. **PRD §5.1** numbers for sign-off, then the M0 gate.

## Blockers
- **D5 decision** (product owner, after T1 timings).
- **T1 access** (lab PC, RTX 3070 Ti).
- **Spike B ground truth** (decide by M2) and the dev-only licence notes in `THIRD_PARTY.md` §3
  (owner).
- **Branch protection on `main`** is not set.
- Open PRD §10 questions: Q3, Q4a, Q6 to Q8, Q10. None block M1.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md   ·   Spikes: `docs/spikes/`
