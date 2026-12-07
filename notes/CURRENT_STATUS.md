# Current Status

**Last updated:** 2026-12-07
**Phase / focus:** M0 (foundations and risk spikes). Session 2 is done:
- The app shell is in PR #4 (`m0/app-shell`).
- Spike C (avatar) is in PR #5.
- Spike B (Newton oracle) is in PR #6.

All three are waiting for review and merge. Spike A and the PRD §5.1 numbers remain.

**Build:** green in CI on Windows (`windows-2025-vs2026`, VS 2026, WARP D3D12) and macOS (`macos-15`, Metal).
**Tests:** 18/18 CTest per OS on PR #4; 120/120 checker unit tests.

## What works right now
- [x] App shell (PR #4):
  - GLFW + Dear ImGui docking + Dawn (WebGPU).
  - Docked, empty Pattern (2D) and Garment (3D) panels, and a menu bar with an en/ga language switch.
  - Noto Sans with Irish fadas, and UI scale 100–200%.
  - Seen working in CI screenshots on both OSes, including Irish at 200%.
- [x] A headless smoke test drives the real app. It renders frames, switches language, checks the panels stay docked, and writes a screenshot. CI uploads the screenshots as artifacts.
- [x] `fuail-render` offscreen target with RGBA8/BGRA8 readback, tested byte for byte.
- [x] Dawn licence audit closed (`THIRD_PARTY.md`). D3D12 uses Windows' FXC; DXC is never shipped.
- [x] D14 amended for SIL OFL-1.1 fonts (product owner, 2026-12-06).
- [x] Spike C (PR #5):
  - CC0 MakeHuman body baked to `assets/avatar/body.fuavatar`.
  - Shape and pose evaluated in `fuail-core` (about 0.25 ms each).
  - The height parameter changes the body from 1293 to 2383 mm.
  - Licence audit passes.
- [x] Spike B (PR #6): oracle tooling, scenes, analytic references (Peirce and the elastica) and a versioned result format. The Newton runs are deterministic but **not converged** (see Blockers).

## What's broken
- Not verified on this development laptop: it has VS 2022, and Dawn needs VS 2026 (ADR 0001). Interactive launch, cold-start time (NFR-PERF-06) and a keyboard and high-contrast pass wait for it.
- The `ga` strings, including session 2's `app.error.*` keys, are machine-drafted and need a fluent reviewer.

## Next 3 tasks (in order)
1. **Merge PRs #4, #5, #6** (expect small conflicts in `THIRD_PARTY.md` and the test CMake files), and install VS 2026 Build Tools on this laptop. Then run the app here and render the Spike C body in the Garment panel (the spike's remaining acceptance line).
2. **Spike A** (WGSL VBD cloth step on Dawn, plus XPBD timing). Build and benchmark here; the gate number comes from T1. Add a calico cantilever-accuracy check beside the speed gate (Spike B finding).
3. **PRD §5.1**: propose measured numbers from Spike A for sign-off. Then run the M0 gate.

## Blockers
- **VS 2026 on this laptop.** The machine-wide install needs the owner's approval or hands.
- **Spike B ground truth (decide by M2):**
  - Newton 1.8 VBD is biased for stiff-membrane, soft-bending cloth: the cantilever tip drop is +63% against the elastica.
  - Options:
    - a static energy minimiser (adds SciPy, BSD-3, as a dev dependency);
    - Newton for contact scenes only;
    - a later Newton release or XPBD.
- **Dev-only licences (owner decision):**
  - The numpy wheel bundles the GCC runtime (GPL-3.0 WITH GCC-exception-3.1).
  - The warp wheel carries NVIDIA-proprietary CUDA binaries.
  - Both are recorded in `THIRD_PARTY.md` §3 as acceptable because nothing is redistributed.
- **T1 access** (lab PC, RTX 3070 Ti) for the Spike A gate measurement.
- **Branch protection on `main`** is not set.
- Open PRD §10 questions: Q3, Q4a, Q6 to Q8, Q10. None block M0.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md   ·   Toolchain: `docs/adr/0001-windows-toolchain-vs2026.md`
