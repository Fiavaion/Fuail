# TODOs

One source of truth for open work. Inline code tags use `TODO[cl]:` and are synced here at
session end. Milestone scope and acceptance live in `PRD.md` §7; this list tracks the work.

## Backlog

M0 (foundations and risk spikes):
- [ ] Decide the font licence for Irish glyphs (OFL-1.1 is outside D14; see CURRENT_STATUS blockers)
- [ ] Licence scan of Dawn's `third_party` tree before adding Dawn (THIRD_PARTY.md open items)
- [ ] App shell: window, docking layout, empty 2D and 3D viewports, language switch in the UI,
      Irish-capable font (D4, D17, NFR-UX-04)
- [ ] Spike A: WGSL VBD cloth step on Dawn (membrane + bending + sphere/capsule collision);
      benchmark 10k/30k/100k on D3D12 and Metal; minimal XPBD timing for comparison → `docs/spikes/`
- [ ] Spike B: `tools/oracle/` Newton scenes (hanging sheet, sheet on sphere, cantilever strip)
- [ ] Spike C: bake a MakeHuman/Anny body to a runtime file, evaluate shape and pose in C++,
      plus a written licence audit of every data file
- [ ] Update PRD §5.1 with measured, agreed numbers (needs sign-off)

Later:
- [ ] Fluent review of `fuail-core/i18n/ga.json` (PRD M6)

## In Progress

## Ready for Review
- [ ] PR #1 `m0/skeleton`: CMake build, fuail-core i18n, fuail-cli, CI checks, Spike D licence audit

## Done (recent, rolling)
- [x] 2026-12-06: CI demonstrations: GPL dependency (PR #2) and missing `ga` string (PR #3) both fail CI
- [x] 2026-12-06: Spike D licence audit → `THIRD_PARTY.md`
- [x] 2026-12-06: Repo skeleton, one-command build per OS, CI on Windows and macOS
- [x] 2026-12-06: Claude Code bootstrap (CLAUDE.md, accessibility rule, continuity notes)
