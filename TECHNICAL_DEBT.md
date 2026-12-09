# Technical Debt Tracker

> This project has zero tolerance for debt, so this file should normally be near-empty. It
> exists to make any accepted deferral **visible and costed**, not to make debt routine.
> Core and foundation work is never deferred: it costs 4–7× more to fix later. New feature
> work halts while any critical item is open.

## Active debt

| ID | Item | Deferred | Est. cost to fix | Impact | Critical path? |
|----|------|----------|------------------|--------|----------------|
| TD-001 | `tools/spike_a/`: throwaway solver spike (M0 Spike A) kept in the build so its report can be reproduced and CI runs it on D3D12 and Metal. Nothing in `fuail-*` depends on it | 2026-12-07, until M2 round 3 | 0.5 h: delete the directory and its `add_subdirectory` line when `fuail-sim-gpu` lands (M2 round 3). The CPU `ISolver` landed in round 1, but the spike is still the only D3D12 and Metal compute in CI, and its WGSL is the GPU slice's starting point (2026-12-09) | none on the product; one extra CI target | No |

## Deferral decision (fill in before accepting any deferral)

- **Item:** <what>
- **Is it core, user-facing, or a foundation others build on?** If yes, **do not defer.**
- **Features that will be built on top:** <0–1 low risk · 2–5 document · 5+ high risk>
- **Cost now vs later:** <Nh now> vs <~Nh × (1 + 0.5 × milestones on top) later>
- **Justification and mitigation:** <why, and how the risk is contained>

## Resolved debt (evidence required, never "tests pass" alone)

| ID | Resolved | Evidence (fix + verified-working check + no TODO left) |
|----|----------|--------------------------------------------------------|
| | | |

A debt item is resolved only with the fix, a verified-working check (seen running or
confirmed by the user), and no TODO or FIXME left in the area. Green tests are not enough.
