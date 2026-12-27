# Current Status

**Last updated:** 2026-12-27, the window stays smooth while cloth drapes, and drapes are faster (`m6/responsive-drape`).
**Phase / focus:** M6 motion, export and release (`docs/milestones/m6-motion-release.md`) on
`main`: the owner approved merging pull requests #15 to #19 on 2026-12-27. The owner asked on 2026-12-08 for M2 to M6 in one
run without stopping at each gate. D5: VBD with quality presets (ADR 0004). **Windows first**
(owner, 2026-12-09): macOS is parked (TECHNICAL_DEBT TD-002); CI's macOS job is expected red.

## M6 in one paragraph
BVH and FBX onto the body, ten bundled walks from 100STYLE, the runway with its kept frames, the
Walk panel, USD and axis presets, layouts, settings, credits, recovery of unsaved work, rebindable
keys and a high-contrast theme, the Windows installer and portable zip. The shirt has long sleeves,
cuffs and a two-piece collar, the skirt is pleated with the pleat tool, and the jacket goes on over
the shirt. The fit tutor answers from the project's findings and the knowledge base
(`docs/fitting-kb/`) through the endpoint of the machine config, and a first-garment guide leads a
new student from pattern to drape. One review pass (2026-12-26): 0 blockers, 2 high, 8 medium, 7
low, all dealt with but part of one medium, left out on purpose: the whole recording is still put on
the body, not only the stretch that plays.

Found after the review, by looking and by CI: the collar was swept up by the neckline; a starter
bodice slid off the shoulders at the app's own quality; without a graphics driver the app ran cloth
on Windows' software renderer, which crashed on the CI runner; and in the layer test a sleeve sank
into a moving arm, as that test did not take frames again as a walk does. All fixed.

**`m6/responsive-drape`, Windows, 2026-12-27:** `ctest --preset windows`: quick tests 463 of 463, GPU and
windows 23 of 23, the neutral runway on the GPU. The CPU solver is unchanged, so the CPU garment scenes
stand as below; the first nightly run on `main` (de619e0) passed all four jobs, the longest in 2.5 hours.

**Gate, Windows, 2026-12-27:** `ctest --preset windows` in parts, at f4c8590: quick tests 482 of 483 (the one
failure, a test that still expected project schema 5, is fixed in d8a52c8 and passes), GPU and
windows 23 of 23, scenes and garments 110 of 110 (the layer test in a run of its own), runways 10 of
10. The runways ran on a build from just before f8d1f86, which moved the retake into a class of its
own; the neutral one, walked again after it, gives the same figures. Since then only that test, a
label for CTest and notes have changed.

Linux: builds with clang, clang-tidy reports nothing (f4c8590 with d8a52c8, full check).

## What's broken
- **NFR-PERF-01:** the GPU solver takes 340 to 350 ms a frame at 31k vertices (target 33 ms).
  A sample T-shirt takes 195 ms a frame at Draft while it moves (370 before `m6/responsive-drape`).
- **macOS does not build:** Apple's libc++ has no `std::jthread` (`fuail-core/src/assist/bending.cpp`).

CI on Windows passes on `main` (de619e0, 606 tests, 1 h 53 min), for the first time since M3.

On this laptop when idle: the app starts in 1.7 to 2.8 s (limit 5 s, files already cached), and the
fit report on the T-shirt takes 0.15 s (limit 1 s).

Deferred on purpose: macOS (TD-002), garment scenes in CI (TD-006), hairlines on D3D12 (TD-007),
fabric from a photo for limp cloth (TD-008), some starter blocks (TD-009). Smaller items are in
`notes/TODOs.md`.

## Next 3 tasks (in order)
1. A contact search that one fast vertex cannot slow down (a tree of boxes, refitted), the largest
   cost of a drape (`docs/formats/simulation.md`), if the owner agrees.
2. Owner, in the new year: the criteria that need people or other machines (below).
3. macOS (TD-002), on the owner's own Mac laptop.

## Blockers
- **T1 access** (lab desktop) for every timing criterion; this laptop's numbers are indicative.
- **Machines**, from the new year: this laptop, one more Windows PC, two NVIDIA Spark machines and a
  Mac laptop. None is known to be a T1 lab desktop.
- **M2 decisions:** C10's settled reading, C5 in CI, the PRD's Newton
  wording for C3.
- **M3 readings to confirm:** C7, C9, C11 and C12, as written in the milestone file.
- **M4 readings to confirm:** C1, C2, C14 (computed lights in place of CC0 images) and C18, as
  written in the milestone file. The fit report's thresholds need a fashion tutor's view.
- **M5 readings to confirm:** C15 (TD-008), C13 (TD-009) and C17, and real photos, printers and
  swatches for C5, C10 and C19.
- **M6, decided 2026-12-27:** the Microsoft Visual C++ runtime stays a separate install, as its licence
  is not on the D14 list; the README says where to get it.
- **M6, needs people or machines:** C11 (the in-house catwalk capture and releases), C13 (Maya and
  Unreal), C17 (a silent install with administrator rights, a clean Windows 11 image and its clone),
  C23 (a tutor's review of the knowledge base and the 80% judgement, Q10), C24 (a fluent reader), C25
  (the Mac), C26 (the pilot).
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
