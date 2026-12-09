# Technical Debt Tracker

> This project has zero tolerance for debt, so this file should normally be near-empty. It
> exists to make any accepted deferral **visible and costed**, not to make debt routine.
> Core and foundation work is never deferred: it costs 4–7× more to fix later. New feature
> work halts while any critical item is open.

## Active debt

| ID | Item | Deferred | Est. cost to fix | Impact | Critical path? |
|----|------|----------|------------------|--------|----------------|

## Deferral decision (fill in before accepting any deferral)

- **Item:** <what>
- **Is it core, user-facing, or a foundation others build on?** If yes, **do not defer.**
- **Features that will be built on top:** <0–1 low risk · 2–5 document · 5+ high risk>
- **Cost now vs later:** <Nh now> vs <~Nh × (1 + 0.5 × milestones on top) later>
- **Justification and mitigation:** <why, and how the risk is contained>

## Resolved debt (evidence required, never "tests pass" alone)

| ID | Resolved | Evidence (fix + verified-working check + no TODO left) |
|----|----------|--------------------------------------------------------|
| TD-001 | 2026-12-09, M2 round 3 | `tools/spike_a/` and its `add_subdirectory` line deleted. `fuail-sim-gpu` replaces it, and its parity scenes (`tests/scenes/gpu_parity_test.cpp`, labels `scene` and `gpu`) take the spike's place as the D3D12 and Metal compute in CI, with the same software-adapter fallback. Seen running on D3D12 (RTX 3080 Laptop): 4 cases pass, `docs/formats/simulation.md` records the numbers. No TODO left |

A debt item is resolved only with the fix, a verified-working check (seen running or
confirmed by the user), and no TODO or FIXME left in the area. Green tests are not enough.
