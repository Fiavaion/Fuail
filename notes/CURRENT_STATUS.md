# Current Status

**Last updated:** 2026-12-06
**Phase / focus:** M0 (foundations and risk spikes), not started. The repo has been bootstrapped for Claude Code.
**Build:** none yet   **Tests:** none yet

## What works right now
- [x] The binding spec (`PRD.md`, r5) and the evidence (`RESEARCH.md`) are in the repo.
- [x] `CLAUDE.md`, the accessibility rule and the continuity notes are in place.

## What's broken
- Nothing. There is no code yet.

## Next 3 tasks (in order)
1. **Repo skeleton**: `LICENSE` (MIT), `README.md` with the build command, CMake top level with
   empty `fuail-core` and `fuail-app` targets, `.gitignore` for build output, formatting and lint
   config, DCO note. Then the first push to `origin`.
2. **CI** on Windows and macOS: build, unit tests, the licence check (D14) and the `ga`
   string-table check, each shown failing on a test PR (M0 acceptance).
3. **Spike D, licences**: confirm every dependency in `RESEARCH.md` §12.2 from its own
   repository into `THIRD_PARTY.md`. This feeds the CI licence allowlist and unblocks the Dawn,
   GLFW and ImGui choices for the app shell and Spike A.

## Blockers
- **M0 performance gate (Spike A)** must be measured on T1 (lab PC, RTX 3070 Ti). The dev
  laptop (RTX 3080 Laptop) gives indicative numbers only. It needs time on a lab machine.
- **macOS** runs in CI only from M0 (D19); a Mac is needed for hands-on checks at milestone gates.
- Open product-owner questions (PRD §10): Q3 (pattern tools, before M5), Q4a (mocap system),
  Q6 to Q8 (shared library, USD conventions, Alembic), Q10 (reviewing tutor). None block M0.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md
