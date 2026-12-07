# TODOs

One source of truth for open work. Inline code tags use `TODO[cl]:` and are synced here at
session end. Milestone scope and acceptance live in `PRD.md` §7; this list tracks the work.

## Backlog

M0 (foundations and risk spikes):
- [ ] Install VS 2026 (or its Build Tools with the C++ workload) on the development laptop, then
      check the app interactively there: launch, cold start (NFR-PERF-06), keyboard-only pass,
      200% scale
- [ ] Render the Spike C body in the Garment panel (Spike C acceptance: "renders a posed body
      whose height changes with a parameter")
- [ ] Spike A: WGSL VBD cloth step on Dawn (membrane + bending + sphere/capsule collision);
      benchmark 10k/30k/100k on D3D12 and Metal; minimal XPBD timing for comparison; add a
      calico cantilever-accuracy check beside the speed gate (Spike B finding) → `docs/spikes/`
- [ ] Update PRD §5.1 with measured, agreed numbers (needs sign-off)

M2 (from the spikes):
- [ ] Oracle ground truth: choose a static minimiser (SciPy dev dependency, needs approval),
      Newton for contact only, or a later Newton/XPBD (`docs/spikes/spike-b-oracle.md`)
- [ ] General per-hinge bending mapping for mesher output, checked against plate energy
- [ ] Stretch defaults per fabric class from the hang test (5000 N/m is provisional)

M3 (from Spike C, `docs/spikes/spike-c-avatar.md`):
- [ ] Measurement-to-parameter solve (the height parameter is not in mm)
- [ ] Bone frames (head, tail, roll) in the avatar file for retargeting
- [ ] Twist bones or dual-quaternion skinning for forearm twist
- [ ] File-size budget for exposed parameters; closed collider proxy; floor placement

Later:
- [ ] Fluent review of `fuail-core/i18n/ga.json`, including the `app.error.*` keys (PRD M6)
- [ ] Credits screen (FR-APP-07) carries the OFL text for Noto Sans, the Apache-2.0 notices for
      abseil and SPIRV-Tools, and the Khronos and webgpu-headers notices (`THIRD_PARTY.md`)
- [ ] Move CI off `windows-2025-vs2026` when VS 2027 replaces it (ADR 0001)

## In Progress

## Ready for Review
- [ ] PR #4 `m0/app-shell`: app shell, offscreen render target, Dawn audit, ADR 0001
- [ ] PR #5 `m0/spike-c-avatar`: avatar bake and runtime
- [ ] PR #6 `m0/spike-b-oracle`: Newton oracle tooling and report

## Done (recent, rolling)
- [x] 2026-12-07: Spike B oracle tooling and report (references not yet ground truth)
- [x] 2026-12-07: Spike C avatar bake, runtime and licence audit
- [x] 2026-12-07: App shell verified in CI on Windows and macOS, with screenshots
- [x] 2026-12-06: D14 amended for OFL-1.1 fonts; Dawn third-party licence scan closed
- [x] 2026-12-06: PR #1 merged (skeleton, CI, Spike D)
