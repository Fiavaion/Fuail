# Current Status

**Last updated:** 2026-12-07
**Phase / focus:** M0 (foundations and risk spikes).
- Spikes A, B, C and D and the app shell are merged.
- Spike A2 (VBD acceleration, D5 option 1) is measured on branch `m0/spike-a2-acceleration`.
- The D5 decision is back with the product owner.

**Build:** green in CI on Windows (`windows-2025-vs2026`, WARP D3D12) and macOS (`macos-15`,
Metal), and on the development laptop (VS 2026 Build Tools 18.12).
**Tests:** CTest on the laptop: 26/26 product tests, plus 5/5 Spike A tests (A2 adds a
Chebyshev parity test and two unit tests).

## What works right now
- [x] App shell: GLFW, Dear ImGui docking and Dawn, with en/ga switching and 100–200% scale.
- [x] Spike C: CC0 MakeHuman body, with shape and pose in `fuail-core`.
- [x] Spike B: Newton oracle tooling and the analytic cantilever reference.
- [x] Spike A and A2 (`tools/spike_a/`, throwaway, TD-001):
  - VBD (with Chebyshev acceleration) and XPBD in WGSL on Dawn, matching the CPU reference;
  - a double-precision CPU VBD;
  - a static L-BFGS equilibrium solver.

## Spike A2 in one paragraph
VBD with Chebyshev acceleration has a gate setting: 10 × 20, previous-position start, ρ = 0.95,
accurate at both grids and stable on the drape. But it costs 62–71 ms per frame at 30k on the
laptop, against 16.7 ms.
- **Cause of the cost:** dispatch count. The checkerboard mesh needs 7 colours, which makes
  1,630 dispatches per frame, and at 10k vertices the same setting is still 36 ms.
- **Spike A's accuracy numbers were partly wrong.** The scene's one-way diagonals coupled
  bending to twist, the clamp hinge stood for a whole cell, and one number was taken mid-creep.
  All three are fixed.
- **Float32** is fine near the origin but not 1 m away. M2 should simulate in a garment-local
  frame.
- **Report:** `docs/spikes/spike-a2-acceleration.md`.

## What's broken
- There is no accepted cloth solver design yet (D5 is open; see A2's options 1 to 4).
- The `ga` strings are machine-drafted and need a fluent reviewer.

## Next 3 tasks (in order)
1. **Owner decision on D5** from A2's options:
   - accept less headroom;
   - relax the accuracy rule for interactive draping;
   - a global solve;
   - a new spike to cut dispatch count, such as Jacobi-style VBD or fewer colours.
2. **T1 and Mac timings** for whichever solver goes forward. Showing them in CI needs a
   `.github/` change, which needs approval.
3. **PRD §5.1** numbers for sign-off, then the M0 gate. Before the gate: render the Spike C
   body, and do the interactive keyboard, scale and contrast pass on the laptop.

## Blockers
- **D5 decision** (product owner).
- **T1 access** (lab PC, RTX 3070 Ti).
- **Spike B ground truth** (decide by M2) and the dev-only licence notes in `THIRD_PARTY.md` §3
  (owner).
- **Branch protection on `main`** is not set.
- Open PRD §10 questions: Q3, Q4a, Q6 to Q8, Q10. None block M0.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md   ·   Spikes: `docs/spikes/`
