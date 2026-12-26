# Current Status

**Last updated:** 2026-12-26, session closed in the middle of M6.
**Phase / focus:** M6 motion, export and release (`docs/milestones/m6-motion-release.md`) on
`m6/motion`. Every slice is written and the one review pass is done; the shirt's collar, findings on
Linux, the commits of the last slices and the gate are left. The owner asked on 2026-12-08 for M2 to M6 in one run without
stopping at each gate. D5: VBD with quality presets (ADR 0004). **Windows first** (owner,
2026-12-09): macOS is parked (TECHNICAL_DEBT TD-002); CI's macOS job is expected red.

## State of the branch
- **`m6/motion` has never been pushed**, and has no PR. Its last code commit is 06c7f20.
- **Not committed**, in the working tree: the reworked samples (staged), the fit tutor, the
  first-garment guide, the fixes from the review, and the second retake described below.
- PRs #15 (M2 to `main`), #16 (M3), #17 (M4) and #18 (M5) wait for the owner, each stacked on the
  one before.

## M6 in one paragraph
Committed: BVH and FBX onto the body, ten bundled walks, the runway with its kept frames, the Walk
panel, USD and axis presets, layouts, settings, credits, recovery of unsaved work, the Windows
installer and portable zip. Not committed: the shirt with long sleeves, cuffs and a two-piece
collar, the pleated skirt from the pleat tool, the jacket added over the shirt, the fit tutor with
its knowledge base, and the first-garment guide. The review pass (2026-12-26) found 0 blockers, 2
high, 8 medium and 7 low. All were dealt with; of one medium, a part was left out on purpose: the
whole recording is still put on the body, not only the stretch that plays.

## Checks
- **M6 gate: not run.** No full-suite record exists for this branch.
- Last gate record (M5): `ctest --preset windows` in three parts | d79b11f | quick 421 of 421, GPU
  and windows 20 of 20, scenes and garments 104 of 104.
- On the uncommitted tree, 2026-12-26: unit tests pass, but were run in full before the second
  retake was written; its own unit test passes. The editor suite passed 103 of 104; the failure was
  in the test, fixed since, and the whole suite has not been run again. Format, licence and string
  checks and the 123 checker tests pass.
- Scenes on that tree, before the second retake: the jacket and the shirt each pushed out of the
  body, the layer test on the CPU, and the fit report's collar, tight sleeves, hem and control pass.
- Runway (C9) on the GPU: all ten styles pass. Angry was run with the second retake (0 frames deep,
  14 without it); the other nine before it and before the review fixes.
- **Linux, clang: the uncommitted tree does not build** (10 missing initialisers in `alterations.cpp`
  and `tutor_test.cpp`), and clang-tidy has 16 findings. Two of them are doubled member lines in
  `fit_panel.hpp` and `present_panel.hpp`, which may stop the Windows app from building as well.

## What's broken
- **The shirt sample's collar (C18).** One point ends up inside the neckline, and the widest sewn
  gap is 5.93 mm against 1 mm. The collar starts 80 mm up as a wide ring (`SHIRT_PLACE` in
  `tools/samples/make_samples.py`). Of the starts tried, `collar_wrap` 90 with `collar_drop` -55
  leaves both points even and outside after 130 frames, but the back of the fall stands up instead
  of turning down. Its seam gaps were not measured. Four more starts were worse, and in all of them
  the back turned up although it starts turned down.
- NFR-PERF-01: the GPU solver takes 345 to 370 ms a frame at 31k vertices (target 33 ms).

Deferred on purpose: macOS (TD-002), garment scenes in CI (TD-006), hairlines on D3D12 (TD-007),
fabric from a photo for limp cloth (TD-008), some starter blocks (TD-009). Smaller items are in
`notes/TODOs.md`.

## Next 3 tasks (in order)
1. Fix the findings on Linux and see the Windows app build and run.
2. Finish the collar: find the frame in which its back turns up and whether the pressed roll seam
   holds it, then the sample, its golden and the scenes that use the shirt again. Walk the other
   nine styles again on the final code.
3. Commit the slices, lint on Linux, run the gate, push and open the M6 PR on top of #18.

## Blockers
- **T1 access** (lab desktop) for every timing criterion; this laptop's numbers are indicative.
- **PRs #15 to #18**, and the M2 decisions: C10's settled reading, C5 in CI, the PRD's Newton
  wording for C3.
- **M3 readings to confirm:** C7, C9, C11 and C12, as written in the milestone file.
- **M4 readings to confirm:** C1, C2, C14 (computed lights in place of CC0 images) and C18, as
  written in the milestone file. The fit report's thresholds need a fashion tutor's view.
- **M5 readings to confirm:** C15 (TD-008), C13 (TD-009) and C17, and real photos, printers and
  swatches for C5, C10 and C19.
- **M6:** whether the Microsoft Visual C++ runtime may ship in the installer (its licence is not on
  the D14 list), a silent install with administrator rights, and the criteria marked "Owner" in the
  milestone file.
- **NFR-PERF-01 (M3 criterion):** no execution change measured so far closes a 10x gap. It needs an
  algorithm change, which moves CPU results and goldens too, or a target agreed again from T1.
- **Branch protection on `main`** is not set.
- Open PRD §10 questions: Q3, Q4a, Q6 to Q8, Q10.

## M5 in one paragraph
Printed calibration sheets, photos and scans made flat at 1:1 and traced (ADR 0012), PDF patterns
and GarmentCode files in, tiled and single-sheet PDF and DXF-AAMA out, pleats, tucks, slash and
spread and walked seams, starter blocks drafted from the body, and bending stiffness from a photo of
a draped circle of cloth. Import, tracing pictures and export are in the app at last (missing since
M1). One review pass (2026-12-25), 24 findings. Fixed but two: C15's 15% is missed by some fabrics
(TD-008, owner), and the 60 s limit of FR-AI-01d is only recorded here, 50 to 90 s on this laptop
(owner, T1). Trouser and sleeved-bodice blocks drape with slight faults (TD-009). The real photos,
printers and swatches of C5, C10 and C19 are the owner's.

**Gate, Windows, 2026-12-25:** `ctest --preset windows` in three parts at d79b11f: quick tests 421
of 421, GPU and windows 20 of 20 (one was run after its program was built), scenes and garments 104
of 104.

## M4 in one paragraph
Painted property maps and interfacing (ADR 0009), brushes in both windows with overlays in real
units, all 12 fabrics, the measurement wizard and virtual swatch tests (ADR 0010), fabric looks and
prints, the PBR viewport with computed environments, stills to 4K, turntables, video through FFmpeg,
two navigation styles and glTF (ADR 0011), Strengthen and Solidify, and the fit report
(`docs/formats/fit-report.md`). The collar falls 169 mm in plain poplin and 0.6 mm with medium
fusible; the neck-to-hem dress is a golden. One review pass (2026-12-24): 0 blockers, 1 high, 9
medium, 7 low. Fixed all but two: the environments are not CC0 images (owner), and a swatch-test
exception that no input was found to cause was left alone. Writing a test the review asked for
showed that drag lines had been read at half their strength and in the wrong direction; fixed. How
the scenes read C1, C2, C13, C14, C17 and C18 is written in the milestone file.

**Gate, Windows, 2026-12-24:** `ctest --preset windows` in four parts at cb3a6e5 (no code change
since 805cae3). Quick tests 371 of 374; the three failures were in the tests themselves, fixed in
e0caa2f and re-run green. Lighter scenes 80 of 80, GPU 20 of 20, garments 8 of 8.

## M3 in one paragraph
Avatar runtime v2 (ADR 0006), project data schema 4 (ADR 0007), collisions on both solvers (ADR
0008), measurements and fitting, arrangement points, OBJ, glTF and FBX avatars, live update, strain
and pressure overlays, the Avatar panel, and all five sample garments with goldens. The layer test
(C9: shirt under the lined jacket, arms raised and lowered) and the pleated skirt (C10) end with
nothing inside the body and no crossing. Compiled GPU shaders are kept between runs, and the app
drapes on the CPU rather than wait for them. One review pass (2026-12-24): 0 blockers, 8 high,
5 medium, 6 low. Fixed: a stopped body kept dragging cloth along (36 mm of drift in the scene, none
now); a welded seam whose piece is moved away is sewn shut again instead of snapping; importing a
body keeps arranged pieces in place; damaged and truncated glTF files are refused and their data
files travel with the project; solver errors reach the user; the custom tape (FR-AVA-03) is in the
app. How the scenes read C7, C8, C9, C11 and C12 is written in the milestone file.

## Reference links
- Success metric / definition of done: @CLAUDE.md#success-metric
- Milestone acceptance: `PRD.md` §7; M6: `docs/milestones/m6-motion-release.md`
- Formats touched in M6: `docs/formats/motion.md`, `docs/formats/fit-tutor.md`
- Contact rules: ADR 0008; pleats: ADR 0014
- Tasks: @notes/TODOs.md   ·   Lessons: @notes/lessons.md   ·   Debt: @TECHNICAL_DEBT.md
