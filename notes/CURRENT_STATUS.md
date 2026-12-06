# Current Status

**Last updated:** 2026-12-06
**Phase / focus:** M0 (foundations and risk spikes). Session 1 (repo skeleton, CI, Spike D) is done; it is in PR #1 (`m0/skeleton`) waiting for review and merge.
**Build:** green on Windows (windows-2022, MSVC) and macOS (macos-15, AppleClang 17, arm64)   **Tests:** 14/14 CTest, 120/120 checker unit tests

## What works right now
- [x] One-command build and test per OS: `cmake --workflow --preset windows|macos` (NFR-ENG-04).
- [x] `fuail-core`: headless, links only nlohmann_json (NFR-ENG-02); en/ga string tables embedded at build time and switchable at runtime (D17, FR-APP-03).
- [x] `fuail-cli`: `--version`, localised `--help`, `--lang en|ga` (Irish output checked byte for byte).
- [x] CI on every push and PR: build and test on both OSes, D14 licence check, en/ga string-table check, DCO sign-off, clang-format 23.1.2, clang-tidy.
- [x] M0 criterion "CI fails when a GPL dependency or a missing `ga` string is introduced", shown by PR #2 and PR #3 (closed unmerged).
- [x] Spike D: `THIRD_PARTY.md` licence audit of every RESEARCH.md §12.2 component.
- [ ] The app shell (window, docking, viewports), Spikes A to C and the PRD §5.1 numbers are later M0 sessions.

## What's broken
- Nothing known. The `ga` strings are machine-drafted and need a fluent reviewer (PRD M6).

## Next 3 tasks (in order)
1. **Review and merge PR #1**, and decide the font licence (see Blockers). About 15 minutes.
2. **App shell (M0 session 2)**: GLFW + Dear ImGui docking + Dawn, two empty viewports, the language switch in the UI, a font with Irish glyphs. First run a licence scan of Dawn's `third_party` (THIRD_PARTY.md open items) and choose a Dawn delivery (prebuilt binaries per R8, or source). One long session.
3. **Spikes B and C** (Newton oracle scenes, avatar bake) can run on this laptop. **Spike A** benchmarks are built here, but its gate number must come from T1.

## Blockers
- **Font licence (decision needed before session 2):** NFR-UX-04 needs a UI font covering Irish fadas. Most suitable fonts (for example Noto) are SIL OFL-1.1, which D14 does not list, so the CI licence check rejects OFL assets. Options: amend D14 to allow OFL-1.1 for fonts, or find a CC0/CC BY or MIT font with full Latin-1 coverage.
- **T1 access** (lab PC, RTX 3070 Ti) for the Spike A gate measurement.
- **Branch protection on `main`** (require PR + green CI + DCO) is not set; pushes straight to `main` skip the DCO check. A repository setting for the owner.
- Open PRD §10 questions: Q3, Q4a, Q6 to Q8, Q10. None block M0.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md
