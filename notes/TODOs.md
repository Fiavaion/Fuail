# TODOs

One source of truth for open work. Inline code tags use `TODO[cl]:` and are synced here at
session end. Milestone scope and acceptance live in `PRD.md` §7; this list tracks the work.

## Backlog

M0 (foundations and risk spikes):
- [ ] **D5 decision (product owner), after T1 timings** (owner decision 2026-12-07). On the
      laptop no VBD variant meets 16.7 ms at 30k (interleaved: Gauss–Seidel 57–68 ms, Jacobi
      45–60 ms, patch Gauss–Seidel 59–67 ms; `docs/spikes/spike-a4-patch.md`, "Where this
      leaves D5"). Untried lever: fewer colours
- [ ] Spike A timings on T1 (RTX 3070 Ti) and on a Mac (Metal) for the three VBD gate settings
      and their nearest misses; CI shows only that Metal runs
- [ ] Check the app interactively on the development laptop: cold start (NFR-PERF-06),
      keyboard-only pass, 200% scale, high-contrast theme (the CTest app tests pass here)
- [ ] Render the Spike C body in the Garment panel (Spike C acceptance: "renders a posed body
      whose height changes with a parameter")
- [ ] Update PRD §5.1 with measured, agreed numbers (needs sign-off; depends on the D5 decision)

M1 (pattern workspace; PR #12):
- [ ] Add real DXF files from a third exporter and real Illustrator and Affinity SVGs when they
      become available (the owner accepted A1 with two DXF exporters on 2026-12-08; the
      department's own files come with PRD Q3)
- [ ] M1 gate on macOS: the full suite in CI from the merged commit (D19)
- [ ] macOS fuzz: once in CI (run 47944271665) an accepted mutated SVG gave a different piece
      count after export and re-import. Not reproduced in 300,000 Windows cases; the test now
      fuzzes the same cases on every OS and names the case, so the next failure can be replayed
- [ ] `dart.set_width` command, so the Properties panel can edit a dart's width (it shows it)
- [ ] Move Bézier handles from the keyboard (NFR-UX-03); line/curve toggle and point fields work
- [ ] Edge-length labels can sit across nearby lines at 200% and small zoom
- [ ] DXF in code pages other than ANSI_1252 (non-UTF-8 text is read as Windows-1252)
- [ ] Optional: fit cubics to dense DXF polylines on import
M2 prep (`docs/milestones/m2-prep.md`, ADR 0003):
- [x] Slice 2, sewing core: seam commands, re-anchoring, measurement, twisted seams, mesh spans
- [x] Slice 3, fabric core: six presets, library folder, fabric commands, CLI
- [ ] NFR-QUAL-05 hostile-DXF timing test (2 s per file) failed once under heavy machine load
      (`ctest -j 8` while another build ran) and passed alone in 3.5 s total; watch for a repeat
- [ ] Mesher: a vertex where another internal line crosses a sewn internal line is not paired
      (documented limit in `mesh.hpp`)
- [x] Slice 4, app: sewing tool and fabric editor
- [x] App command line: read arguments as UTF-16 on Windows (CommandLineToArgvW, as fuail-cli
      does), so --open, --fabric-library and --screenshot accept non-ASCII paths (2026-12-08:
      one core helper, `utf8_arguments`, used by both binaries)
- [x] Sew tool: select a seam by clicking its line on the canvas (now only from Properties)
      (2026-12-08: Sew tool, stretches and ties; select tool, ties)
- [x] Seam labels can still sit over a piece name or seam lines in crowded layouts (2026-12-08:
      labels keep clear of piece names, tags and each other, with a leader line when moved far)
- [ ] Irish strings added in M2 prep (fabric panel, sew tool, CLI) need a fluent reviewer
- [x] Slice 5, OBJ export (opened in Blender 5.1: 100 mm square in m measures 0.1 m, UVs match)
- [x] Slice 6, review and gate on Windows and macOS (one review pass: 2 high, 3 medium, 1 low, all fixed)
- [x] Fabric panel: native file dialogs instead of path fields (needs a dependency; later)
      (2026-12-08: Browse buttons beside the path fields; own Windows and macOS dialogs, no
      dependency)

M2 (from the spikes):
- [ ] Stretch defaults per fabric class from the hang test (5000 N/m is provisional)
- [x] Compression and buckling (round 4, before C11): calico pinned at two top corners settles
      flat (1.4 mm top-edge sag, 12 mm out of plane at 15 s) where real cloth sags and folds
      diagonally from the pins. The provisional compression ratio 0.1 of 4000 N/m resists far
      more than the 0.4 N/m self-weight load; gathers (C11) and garment folds need buckling.
      Tune compression per class and check a symmetric flat start can buckle
      (2026-12-09: per-class ratios in `fabric.md`; a start flat in gravity's plane cannot buckle
      at any ratio, so the folding scenes start tilted; C11 and the pinned-sheet scene pass)
- [ ] Garment panel reads "0 frames a second" while paused; show the last rate or none
- [ ] **C10 under 10 s on T1 (owner).** On this laptop at Normal the T-shirt settles in 263
      frames and the skirt in 374 (C10's reading: no vertex faster than 5 mm/s over 10 frames):
      135 s and 188 s on the CPU, about 35 s on the GPU (130 ms and 92 ms a frame). Read by the
      fastest vertex in any one frame, neither settles: a few vertices at a time keep twitching
      (low jersey bending at a 10 mm mesh; ten times the bending settles the T-shirt)
- [ ] Seam tags ("1A", "1B") sit at fixed side starts and overlap each other in crowded layouts
      (seen on the 20-piece garment at 100% and 200%)
- [ ] The selected piece's edge-length labels are drawn after the seam labels and do not keep
      clear of them

M3 (from Spike C, `docs/spikes/spike-c-avatar.md`):
- [x] Body tacks are pins (1e4 N/m) to a fixed world point, right for the static M2 body. When
      the body moves (posing, M6 motion) they must follow the body point each step (2026-12-25:
      they go with the body's skin in a walk)
- [ ] Twist bones or dual-quaternion skinning for forearm twist
- [ ] File-size budget for exposed parameters; closed collider proxy; floor placement

M3 (found while building, 2026-12-10):
- [x] The pressure overlay took about 1.8 s for an 8,513-vertex T-shirt, too slow for the fit report
      (NFR-PERF-07) (2026-12-24: each vertex's body query runs on all cores; the pressure of a
      2,300-vertex garment went from 0.3 s to 0.05 s, the same values)
- [ ] A remesh during a drape restarts the new solver at rest: `ISolver` cannot read or write
      velocities (both solvers would need it). Fine at rest; a small hitch while moving.
- [ ] CPU drape speed with the body: the T-shirt at Normal measured 30-57 s a frame while builds
      ran on the same machine (1.7 s when idle). Profile with collisions on before C17.
- [x] The T-shirt placed by arrangement points alone starts clear of the body (C6) but drapes
      badly: after 1 s the front neckline folds down over the chest, one vertex is 12.7 mm inside
      the body, and a CPU frame takes 17 s (1.7 s from the hand-made placement). The bodice
      frames put the piece's centre at bust height, about 55 mm above the hand placement, and
      their flat wraps (466 and 639 mm) leave the side seams about 270 mm apart. Try a common
      wrap axis for front and back and an origin at the middle of the span; judge by the drape
      (2026-12-31: front and back share one wrap, at the middle of the span; it settles as the
      sample does)
- [ ] The CPU size-chart fit takes 1.1 to 2.3 s depending on load (C1 asks for under 2 s on
      the laptop, read from the test's timing line on an idle machine)
- [ ] Imported avatars: the skinned import's skeleton is discarded (ADR 0007 keeps it for M6),
      and no exporter writes the body (C7 "export": the body travels in the `.fuail` container;
      a body exporter belongs with FR-EXP-03 USD in M6)
- [ ] The shader cache in the user's profile is never pruned: each shader or driver change leaves
      the old entries behind (M3 review, low)

Later:
- [ ] Fluent review of `fuail-core/i18n/ga.json`, including the `app.error.*` keys (PRD M6)
- [x] Credits screen (FR-APP-07) carries the OFL text for Noto Sans, the Apache-2.0 notices for
      abseil and SPIRV-Tools, and the Khronos and webgpu-headers notices (`THIRD_PARTY.md`)
- [ ] Move CI off `windows-2025-vs2026` when VS 2027 replaces it (ADR 0001)

M6 (`docs/milestones/m6-motion-release.md`):
- [x] Shirt sample: the collar settles even, outside the shirt and turned down at the back (2026-12-26:
      front and back start bent over the shoulders; widest seam gap 0.7 mm)
- [x] Clang build errors and clang-tidy findings of the open slices
- [x] Angry walk: no more than 10 frames with cloth 2 mm inside the body
- [x] All ten walks again on the GPU solver on the final code
- [x] Seam gaps against C18's limits: T-shirt 0.003 mm, circle skirt 0, shirt 0.7 (1 mm); pleated
      skirt 1.17, jacket 1.67 (2 mm)
- [x] Walk and Fit panels and a starter block looked at in the app
- [ ] Put only the stretch of a recording that plays on the body, not all of it (review, medium)
- [x] Timings on an idle laptop: start-up 1.7 to 2.8 s, fit report 0.15 s, GPU frame time in
      `CURRENT_STATUS.md`
- [x] Commit the open slices, lint on Linux, gate, PR
- [ ] The layer test takes up to 3.5 h on a busy laptop now that it takes frames again (2 h before)
M6 preparation (found while building M4):
- [x] 2027-01-02: contact motion bounds no longer hold back or bend cloth that a moving body carries
      (ADR 0008, `tests/scenes/analytic/moving_test.cpp`)
- [ ] On a still body they still do, to cloth that is dragged or falls slowly: the same rule there
      changes how every garment settles, for the worse in the starter blocks (ADR 0008)
- [ ] At Normal's 5 substeps loose, light cloth falls too slowly and moves as if it were softer: a
      satin circle skirt is 870 mm wide after 5 s, 590 mm with 20 substeps, and a denim strip swings
      at 1.9 Hz where its stiffness gives 2.7. The circle skirt sample asks for 20 substeps itself.
      A walk of the calico Skirt block in 20 takes a quarter longer and looks the same. Changing
      Normal would make every drape slower and move every golden: the owner's decision
- [ ] Cloth pressed flat searches for contact in every iteration, since vertices beside a crease
      have almost no room to move (ADR 0014): 22 ms a search for 1,300 vertices, 50 a frame. A
      vertex held back again at the same place need not call for another search

## In Progress

## Ready for Review

## Done (recent, rolling)
- [x] 2026-12-08: M2 prep built (sewing core, fabrics, OBJ export, Fabric panel, Sew tool), reviewed
      and fixed on PR #14
- [x] 2026-12-08: M1 closed by the owner with two DXF exporters (A1); M2 prep foundation: seams,
      fabrics and assignments in `project.json` schema 2, `.fufab`, ADR 0003
- [x] 2026-12-07: M1 slices 2–9 built and merged into `m1/integration` (PR #12): pattern model and
      commands with undo, construction, SVG and DXF-AAMA import, corpus, mesher, container and
      CLI (import, export-svg, mesh), pattern window. Verify pass findings fixed
- [x] 2026-12-07: Spike A4 measured: patch Gauss–Seidel VBD is accurate but no faster than
      Gauss–Seidel at 30k; D5 waits for T1 timings
- [x] 2026-12-07: PR #9 merged (Spike A3)
- [x] 2026-12-07: Spike A3 measured: Jacobi VBD, one dispatch per iteration; D5 back with
      the owner
- [x] 2026-12-07: PR #8 merged (Spike A2)
- [x] 2026-12-07: Spike A2 measured: Chebyshev acceleration, three scene faults fixed, float vs
      double, static equilibrium; D5 back with the owner
- [x] 2026-12-07: PR #7 merged (Spike A)
- [x] 2026-12-07: Spike A measured; report written; D5 decision handed to the owner
- [x] 2026-12-07: VS 2026 Build Tools installed on the development laptop; full CTest suite
      passes here (app smoke test and screenshots included)
- [x] 2026-12-07: PRs #4, #6, #5 merged (app shell, Spike B, Spike C)
- [x] 2026-12-07: Spike B oracle tooling and report (references not yet ground truth)
- [x] 2026-12-07: Spike C avatar bake, runtime and licence audit
- [x] 2026-12-06: D14 amended for OFL-1.1 fonts; Dawn third-party licence scan closed
- [x] 2026-12-06: PR #1 merged (skeleton, CI, Spike D)
