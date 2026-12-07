# Current Status

**Last updated:** 2026-12-07
**Phase / focus:** M1 (pattern workspace) is merged (PR #12) and green on Windows and macOS;
it closes when the owner settles the A1 exporter gap. M0 is open only for owner and hardware
items (D5 after T1 timings).

**Build:** green in CI on Windows and macOS at `ad4a298` (PR #12 head), and on the laptop.
**Tests:** CTest 132/132 on Windows and on macOS (unit, CLI, app editor, GPU and GUI smoke).

## M1 in one paragraph
A pattern model with a command registry and snapshot undo (ADR 0002; the history shares
unchanged pieces and keeps to a 512 MiB budget), construction (cut line, darts, notches,
grainline, mirror, linked symmetric pairs, unfold, snapping), SVG and DXF-AAMA import with an
import corpus (real exports from Inkscape, Seamly2D and Valentina, plus synthetic files, CC0),
SVG export, a mesher (99.9% of triangles at 25° or more on the corpus at 3, 10 and 30 mm),
the `.fuail` container, `fuail-cli` (new, info, run, mesh, import, export-svg, commands) and the
2D pattern window (14 tools, keyboard access, Properties panel, en/ga, 100–200%).

## M1 acceptance (PRD §7)
- A1 (import accuracy): passes for the files we have, but the DXF corpus has 2 real exporters,
  not 3. Needs CLO trial exports (an account) or the owner's agreement.
- A2 (draw a bodice with the 2D tools; save, reload, identical): editor test drives it;
  screenshots checked.
- A3 (200 edits, 200 undos, byte-identical): passes.
- A4 (meshing quality, matched seams, 20 pieces in under 1 s: 0.15 s): passes.
- A5 (10,000 fuzzed SVG and DXF files each, no crash): passes.

## What's broken
- There is no accepted cloth solver design yet (D5 waits for T1 timings).
- The `ga` strings are machine-drafted and need a fluent reviewer.

## Next 3 tasks (in order)
1. **Close M1:** the owner's A1 decision (a third DXF exporter, or accept two).
2. **T1 and Mac timings** of the three VBD gate settings and their nearest misses, then the
   owner's D5 decision.
3. **M2 prep** once D5 is decided: `ISolver`, the D6 material model and the first presets.

## Blockers
- **D5 decision** (product owner, after T1 timings). **T1 access** (lab PC, RTX 3070 Ti).
- **A1 third DXF exporter** (CLO account, or owner agreement).
- **Spike B ground truth** (decide by M2) and the dev-only licence notes in `THIRD_PARTY.md` §3.
- **Branch protection on `main`** is not set.
- Open PRD §10 questions: Q3, Q4a, Q6 to Q8, Q10. None block M1.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md   ·   Spikes: `docs/spikes/`
