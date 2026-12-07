# Current Status

**Last updated:** 2026-12-07
**Phase / focus:** M0 (foundations and risk spikes).
- Spikes B, C and D and the app shell are merged.
- Spike A (GPU solver) is measured. The D5 decision now sits with the product owner.

**Build:** green in CI on Windows (`windows-2025-vs2026`, WARP D3D12) and macOS (`macos-15`,
Metal), and now also on the development laptop (VS 2026 Build Tools 18.12).
**Tests:** CTest on the laptop: 26/26 product tests, plus 4/4 Spike A tests.

## What works right now
- [x] App shell: GLFW, Dear ImGui docking and Dawn, with en/ga switching and 100–200% scale.
  Seen in CI screenshots, and the CTest app tests pass on the laptop.
- [x] Spike C: CC0 MakeHuman body, with shape and pose in `fuail-core`.
- [x] Spike B: Newton oracle tooling and the analytic cantilever reference.
- [x] Spike A (`tools/spike_a/`, throwaway, TD-001):
  - VBD and XPBD in WGSL compute on Dawn, matching the CPU reference to float rounding.
  - Benchmarks at 10k, 30k and 100k vertices.
  - Cantilever accuracy and drape stability sweeps.
  - Report: `docs/spikes/spike-a-gpu-solver.md`.

## Spike A in one paragraph
Neither solver passes the pre-registered accuracy check at any setting, so there is no gate
setting.
- **Nearest miss:** VBD started from the previous position at 10 substeps × 20 iterations. It
  is within 10% at the 5 mm grid (−1.9%) but not at 2.5 mm (+10.5%), and costs 34 ms per frame
  at 30k on the laptop, against a 16.7 ms budget. At 5 × 10 it costs 8.3 ms but is 12–25% too
  stiff.
- **Adaptive or inertial start:** VBD gains energy and flails, the bias Spike B found in Newton.
- **XPBD:** less accurate and unstable on the drape.
- **Cause:** slow convergence of the global bending mode in local solvers when the membrane is
  far stiffer than the bending.

## What's broken
- There is no accepted cloth solver design yet (D5 is open; see the report's options).
- The `ga` strings are machine-drafted and need a fluent reviewer.

## Next 3 tasks (in order)
1. **Owner decision on D5**: choose from the Spike A report's options. Option 1, VBD with
   convergence acceleration and a re-run of the same checks, is the suggested next step.
2. **T1 and Mac timings** for whichever solver goes forward. CI shows only that Metal runs;
   showing its timings needs a `.github/` change (approval).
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
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md   ·   Spike A: `docs/spikes/spike-a-gpu-solver.md`
