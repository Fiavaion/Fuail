# Rule #0: this file is the source of truth
Read this file first, every session. Hierarchy of truth, highest first: (1) this file,
(2) the user's direct instructions, (3) `PRD.md`, then other docs, (4) config files,
(5) conversation summaries. On any conflict the higher one wins. If the user says you're
wrong, re-read this file before arguing. If you are genuinely unsure, ask. Never guess.

# Success Metric
- After a one-hour induction, a student takes a photographed paper bodice to a draped 3D
  garment in under 30 minutes (PRD §1.6, validated in the lab pilot). This is the product
  gate, not feature count or coverage.
- Current gate: the acceptance list of the milestone in progress (PRD §7). A milestone is
  done only when every criterion passes on **both** Windows and macOS (D19).

# Project Overview
- **Fuáil** (Irish for sewing, said "FOO-awl"): a free, MIT-licensed desktop app that
  turns flat garment patterns into simulated 3D garments, for fashion students. Display name
  `Fuáil` in the UI and docs; `fuail` in code, binaries, files and the repo. The display name
  lives in one constants file.
- Stack: C++20 and CMake; `fuail-core` (no UI or windowing), `fuail-render` (WebGPU through
  Dawn, WGSL), `fuail-app` (GLFW + Dear ImGui docking), `fuail-cli` (headless). Python is for
  dev-only tools in `tools/`. Module map: PRD §6.1.
- The PRD is binding; read its §0 for how to use it. @PRD.md
- Evidence behind the decisions: `RESEARCH.md` (read on demand; the PRD wins on conflict).

# Build & Test
- Build and test, one command (configure, build, CTest): `cmake --workflow --preset windows`
  or `--preset macos`. Output in `build/<preset>/`. A single test: `ctest --preset windows -R <name>`.
- Lint: `cmake --preset lint` + `cmake --build --preset lint` (Ninja; on Windows, inside a VS
  2026 x64 dev shell; Windows needs VS 2026, see `docs/adr/0001`), then `python tools/ci/run_clang_tidy.py --build-dir build/lint`.
- Repo checks CI runs (each is a plain script): `python tools/ci/check_licences.py`,
  `check_strings.py`, `check_format.py` (clang-format 23.1.2), and
  `python -m unittest discover -s tools/ci/tests` for the checkers themselves.
- New dependencies: `FetchContent_Declare` in `cmake/dependencies.cmake`, pinned by SHA256, plus
  an entry in `third_party/dependencies.json` and `THIRD_PARTY.md`.
- String tables: `fuail-core/i18n/en.json` and `ga.json`, embedded at build time; every key in
  both (D17).
- Test layout is fixed by PRD §8: `tests/unit`, `tests/scenes` (analytic, oracle),
  `tests/golden`, `tests/corpus`. Every simulation feature lands with a headless CPU-solver
  test scene (D22).

# Workflow Conventions
- Build milestones in order (PRD §7). M5 and M6 may swap; nothing else may.
- Posture: balanced. Work an agreed milestone slice end to end with a clear plan and
  checkpoints. Stop and ask at a milestone gate, and before anything that touches a binding
  decision (D1 to D23) or an open question (PRD §10). Never guess an answer to §10.
- Commits: DCO sign-off on every commit (`git commit -s`, D15). Cite requirement IDs
  (`FR-…`, `NFR-…`) in commits and test names. One feature or fix per commit.
- `main` stays releasable; work on a branch per slice.

# Coding Guidelines (LLM-aware)
- Karpathy core: think before coding · simplicity first · surgical changes · goal-driven
  execution. Verification is the binding constraint: wire "done" to a runnable check.
- **Minimalism ladder**: (1) does this need to exist? (2) does the standard library do it?
  (3) a platform feature? (4) an existing dependency? (5) can it be one line? (6) only then,
  the minimum that works. Never cut validation, error handling or accessibility to be minimal.
- **Reviewer mode**: after writing code, re-read the diff as a senior reviewer who intends to
  reject it (bugs, over-engineering, scope creep, missing tests). Fix what you find, then
  declare done. For risky changes (solver, file formats, licence checks), get a fresh-context
  review against the acceptance criteria.
- Invariants that bite in code review: `fuail-core` never depends on windowing, ImGui or
  Dawn presentation (NFR-ENG-02); millimetres in files and UI, SI in the solver, converted at
  the core boundary only (D10); user-authored data references pattern geometry, never mesh
  vertex indices (D8); no string literals in UI code, every string comes from the string
  table (D17).

# Zero Technical Debt (non-negotiable)
- Delete old code; never comment it out. No dead code, no "just in case" branches, no
  parallel code paths. Git is the backup.
- Fix debt when it appears. An unresolved TODO in shipped code is debt. "DEFERRED",
  "TODO Phase X", "TEMPORARY" or "refactor later" in a core path means stop and fix.
- Core and foundation work is never deferred. Any accepted deferral of a non-critical item
  is logged and costed in `TECHNICAL_DEBT.md`.
- If meeting a milestone would mean taking on debt, say so and get a decision.

# Done means verified working
- Done means the real behaviour has been seen working, not that tests are green.
- Drive what you build: run the app and look at it, or run it headless through `fuail-cli`
  with offscreen capture. Never infer UI or drape behaviour from unit tests alone.
- Never build on a foundation that hasn't been verified working.
- **Acceptance criteria up front**: before non-trivial work, write checkable criteria (use the
  milestone's list; add numeric tolerances where it has none) and fix them before building.
- **Grounded progress**: every progress claim points at a tool result from this session.

# Scope & Dependencies
- The scope freeze is the milestone in progress. Priorities: M must, S if time allows, L later
  (PRD §4). S and L items are cut first when time runs short (R4).
- A dependency is added only when an in-scope requirement needs it now, **and** its licence
  is on the D14 allowlist, checked from its own repository and recorded in `THIRD_PARTY.md`.
  The same applies to datasets, assets and model weights (D11, D12, D23).

# Change Boundaries
- **Never without explicit approval:**
  - Editing `PRD.md` §3 (D1 to D23), §10, or the acceptance criteria. If a decision proves
    unworkable, write up the evidence and propose an amendment (PRD §0). Updating §5.1 with
    measured numbers at the end of M0 needs the numbers agreed first.
  - Adding a dependency, dataset, asset or model outside the D14 allowlist, or weakening the
    CI licence or string-table checks.
  - Any code that opens a network connection other than the user-configured AI endpoint (D16).
  - Linking or shipping anything from `tools/oracle/` (D21), or any SMPL-derived data (D11).
  - CI and release configuration (`.github/`), once M0 creates it.
  - Pushing to the public remote, tagging, or publishing a release.
- **Surgical scope**: a change to one module edits that module and its direct tests. Shared
  code is touched only when a failing test proves it must be.
- This repository is public: no secrets, credentials, machine paths or personal workflow
  notes in tracked files. Personal notes go in `CLAUDE.local.md` (gitignored).

# Architecture Decisions
- The decision register is PRD §3 (D1 to D23). A new hard-to-reverse decision that the PRD
  does not cover gets a short ADR in `docs/adr/`, written before implementation.
- Spike results go in `docs/spikes/` (PRD §7, M0). Spike code is throwaway, never foundation.

# Dev & Bug-Fix Discipline
- **Build → test → commit, one change at a time.** Explore → plan → implement → reviewer
  mode → verify working → checkpoint. Run the targeted tests while editing; run the full
  suite once at each milestone gate.
- **Bug-fixing**: reproduce first, ideally as a headless test scene. Add logging or a visual
  overlay before reading lots of code. If it isn't diagnosed in about five minutes, change
  strategy. Remove the diagnostic logging once fixed.
- **"Completely broken" means assume several root causes.** Audit the chain end to end
  (pattern → mesher → property sampler → solver buffers → renderer → export, PRD §6.2), count
  expected against actual at each step, and fix all of them before declaring success.
- **Test the user workflow, not just classes**: the success-metric path matters more than
  coverage.
- **GPU vs CPU**: the CPU solver is the deterministic reference (NFR-QUAL-03). When the GPU
  solver disagrees, reproduce on the CPU first.
- Parallel or background agent work runs in a git worktree, so `main` stays clean.

# Token & Context Rules
- `@`-mention specific files and paths; don't paste big logs: save them to a file and
  summarise first.
- `/context` to inspect, `/compact` with a focus after each checkpoint, `/cost` before
  expensive phases. `RESEARCH.md` is read by section, not whole.

# Scoped Rules
- `.claude/rules/accessibility.md`: `fuail-app/**`, `fuail-render/**`. Keyboard access,
  scaling, contrast, colour-blind-safe overlays, Irish glyphs (NFR-UX-03, NFR-UX-04).

# Session continuity, TODOs & lessons
- Layout: `notes/CURRENT_STATUS.md` · `notes/TODOs.md` · `notes/lessons.md` ·
  `TECHNICAL_DEBT.md` · `docs/adr/`. Session logs in `docs/sessions/` stay local (gitignored).
- `notes/CURRENT_STATUS.md` is the restart package, rewritten at every session end. The next
  session reloads context from it, not from chat history.
- TODOs: one source of truth in `notes/TODOs.md`; tag inline as `TODO[cl]:`.
- Lessons: tag inline as `LESSON-{ARCH|BUG|PERF|API|UI|TEST|BUILD}-NNN:` when they happen;
  the full entry goes in `notes/lessons.md`.
- **Fix the process, not the output**: when a mistake recurs, write the correction into this
  file or a rule so it can't happen again.
