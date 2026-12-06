# TODOs

One source of truth for open work. Inline code tags use `TODO[cl]:` and are synced here at
session end. Milestone scope and acceptance live in `PRD.md` §7; this list tracks the work.

## Backlog

M0 (foundations and risk spikes):
- [ ] Repo skeleton: `LICENSE` (MIT), `README.md` one-command build per OS (NFR-ENG-04), CMake
      top level, `fuail-core` / `fuail-app` targets, formatting and lint config, DCO note
- [ ] CI on Windows and macOS: build, unit tests, licence check (D14), string-table check (NFR-ENG-01);
      prove both checks fail on a test PR
- [ ] Spike D: licence audit of `RESEARCH.md` §12.2 dependencies → `THIRD_PARTY.md`
- [ ] App shell: window, docking layout, empty 2D and 3D viewports, `en`/`ga` string tables with a
      runtime language switch (D17)
- [ ] Spike A: WGSL VBD cloth step on Dawn (membrane + bending + sphere/capsule collision);
      benchmark 10k/30k/100k on D3D12 and Metal; minimal XPBD timing for comparison → `docs/spikes/`
- [ ] Spike B: `tools/oracle/` Newton scenes (hanging sheet, sheet on sphere, cantilever strip)
- [ ] Spike C: bake a MakeHuman/Anny body to a runtime file, evaluate shape and pose in C++,
      plus a written licence audit of every data file
- [ ] Update PRD §5.1 with measured, agreed numbers (needs sign-off)

## In Progress

## Ready for Review

## Done (recent, rolling)
- [x] 2026-12-06: Claude Code bootstrap (CLAUDE.md, accessibility rule, continuity notes)
