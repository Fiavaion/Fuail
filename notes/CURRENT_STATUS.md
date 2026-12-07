# Current Status

**Last updated:** 2026-12-07
**Phase / focus:** M0 (foundations and risk spikes).
- Spikes A, A2, B, C and D and the app shell are merged.
- Spike A3 (fewer GPU dispatches, A2's option 4) is measured in PR #9 (`m0/spike-a3-dispatch`).
- The D5 decision is back with the product owner.

**Build:** green in CI on Windows (`windows-2025-vs2026`, WARP D3D12) and macOS (`macos-15`,
Metal), and on the development laptop (VS 2026 Build Tools 18.12).
**Tests:** CTest on the laptop: 26/26 product tests, plus 6/6 Spike A tests (A3 adds a
Jacobi parity test).

## What works right now
- [x] App shell: GLFW, Dear ImGui docking and Dawn, with en/ga switching and 100–200% scale.
- [x] Spike C: CC0 MakeHuman body, with shape and pose in `fuail-core`.
- [x] Spike B: Newton oracle tooling and the analytic cantilever reference.
- [x] Spikes A, A2 and A3 (`tools/spike_a/`, throwaway, TD-001):
  - VBD (Gauss–Seidel or Jacobi, with Chebyshev acceleration) and XPBD in WGSL on Dawn,
    matching the CPU reference;
  - a double-precision CPU VBD;
  - a static L-BFGS equilibrium solver.

## Spike A3 in one paragraph
Jacobi VBD does one dispatch per iteration, and it has a gate setting: 10 × 40, ρ = 0.99,
γ = 0.5, accurate at both grids, stable on the drape and matching the CPU. But it costs
44–51 ms per frame at 30k on the laptop, against 16.7 ms.
- **Dispatches are no longer the cost** (420 per frame, down from 1,630). Arithmetic is:
  about 25 ms of hinge terms and 16 ms of triangle terms per frame.
- **Jacobi needs twice Gauss–Seidel's iterations** (400 per frame against A2's 200), which
  uses up the saving.
- **Nearest misses** (5 × 40 or 10 × 20) cost 22.2–22.7 ms, and are within 10% but not at rest
  at the 2.5 mm grid.
- **Report:** `docs/spikes/spike-a3-dispatch.md`. A2's findings (scene faults, float32 one metre
  from the origin) still stand: `docs/spikes/spike-a2-acceleration.md`.

## What's broken
- There is no accepted cloth solver design yet (D5 is open; see A3's options 1 to 4).
- The `ga` strings are machine-drafted and need a fluent reviewer.

## Next 3 tasks (in order)
1. **Owner decision on D5** from A3's options:
   - accept less headroom (Jacobi's nearest miss, about 22 ms at 30k on the laptop);
   - relax the accuracy rule for interactive draping;
   - a global solve (D5 amendment);
   - a patch Gauss–Seidel spike (estimated 22–25 ms, so still over budget alone).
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
