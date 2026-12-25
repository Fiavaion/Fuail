# M5: Paper to digital, and back

Written 2026-12-24, before building. Scope and acceptance come from `PRD.md` §7 M5; this file adds
numeric tolerances and says how each criterion is checked. Where it and the PRD disagree, the PRD
wins. Windows comes first; macOS follows under TD-002.

**Deliver:** FR-IMP-03 (photo digitiser), 04 (PDF import), 05 (scans), 06 (GarmentCode); FR-PAT-09
(slash and spread, fullness, walk seams), 10 (starter blocks); FR-SEW-11 (pleat and tuck tools);
FR-EXP-05 (PDF), 06 (DXF-AAMA); FR-AI-01 (fabric from a photo).

M priority: FR-IMP-03, FR-EXP-05, FR-AI-01, and FR-EXP-06 because an acceptance criterion needs it.
The rest are S and are cut first if time runs short (R4).

## Acceptance criteria and how each is checked

"Photographed" below means rendered: a synthetic camera (perspective, lens distortion, noise, blur,
uneven light) looks at a known piece on the printed sheet, so the true size is known exactly. Real
photos need people, and those criteria stay open until the owner supplies them.

| # | Criterion | Check |
|---|---|---|
| C1 | Calibration sheets (A4 and A3) and the four corner markers print at 1:1, with the marker positions the detector expects | Unit test on the PDF's own numbers |
| C2 | FR-IMP-03, NFR-QUAL-06: over 60 rendered photos (6 pieces, camera up to 35° off square, 3 lens distortions, 2 light levels), edge lengths within 2 mm on at least 90%, and every other one flagged by a reported error above 1 mm (the larger of the residual and what the sheets' place leaves unsure) | Unit test |
| C3 | The residual is reported in mm, and a photo whose residual is above 1 mm is warned about, never silently used | Unit test with a bent sheet. A wrong print scale looks just like a camera further away, so the student measures the sheet's 150 mm line and types it in: a sheet printed at 97% then measures true |
| C4 | Auto-trace: on at least 80% of the rendered photos the traced outline has every corner of the piece within 2 mm and needs 10 or fewer point edits | Unit test that counts the edits |
| C5 | PRD: 30 real photos of 10 pieces on 3 phones meet C2 and C4 | **Owner:** photos |
| C6 | FR-IMP-05: a scan of known DPI becomes a 1:1 background layer and traces like a photo | Unit test |
| C7 | FR-IMP-04: vector paths come in at 1:1 within 0.5 mm; tiled pages join on their marks; one size line can be chosen from a nested pattern | Unit tests, with our own tiled PDF and hand-made files |
| C8 | FR-IMP-06: GarmentCode JSON gives the pieces, curves and stitches, dimensions within 0.5 mm | Unit test on example files whose licence allows it |
| C9 | FR-EXP-05: the tiled PDF for A4 and A3 has registration marks, page labels and a 100 mm test square; joined up by its marks, the pattern's edge lengths are within 0.1 mm of the project's | Unit test that reads the PDF back; rendered pages looked at |
| C10 | PRD: printed on two printers, the test square measures 100 ± 0.5 mm and edges are within 1 mm per metre | **Owner:** printers |
| C11 | FR-EXP-06: DXF-AAMA export then import keeps outlines within 0.1 mm, notches, grainlines, internal lines, names and quantities | Unit test on every sample |
| C12 | FR-PAT-09: slash and spread opens a piece by the width asked for and keeps the lengths of the edges it does not cut; walking a seam reports the difference at each notch. One undo step each | Unit tests |
| C13 | FR-PAT-10: bodice, sleeve, skirt and trouser blocks drafted from the current body drape on it with no fault above the fit report's threshold | Scene tests on three bodies |
| C14 | FR-SEW-11: the pleat and tuck tools make the fold lines and sewing of knife, box and inverted pleats from depth, spacing and number, and the pleats hang folded | Unit tests; scene test |
| C15 | FR-AI-01, PRD: for each of the 12 fabrics, a drape rendered through the camera gives back warp and weft bending within 15%, and the cantilever's bending length within 10% | Scene test |
| C16 | FR-AI-01b, c: a retake is asked for, with the reason, when the calibration residual is above 1 mm, the swatch is more than 10 mm off centre, or the best match is too poor; each value carries a confidence band that contains the true one in C15 | Unit and scene tests |
| C17 | FR-AI-01d, NFR-PERF-07: the estimate takes under 60 s | Timing on the development laptop; **T1: owner** |
| C18 | FR-AI-01a: no network code; no model | Review |
| C19 | PRD: five real swatches within 25% of the wizard, or a retake asked for | **Owner:** swatches, a scale, a camera |
| C20 | Every text in `en` and `ga`; the new panels work from the keyboard and at 200% | String check; screenshots |
| C22 | FR-IMP-01, 02, 07, FR-EXP-05, 06 in the app: SVG and DXF files are imported with the scale step, a picture is laid behind the pattern at 1:1 and traced, and the pattern is exported, all from menus and as undoable commands. Found missing from M1 while building this milestone: only `fuail-cli` could import | App tests; screenshots looked at |
| C21 | Damaged images, PDFs and JSON are refused with a message and never crash (NFR-QUAL-05), 10,000 cases each | Fuzz tests |

## Slices

| Slice | Criteria |
|---|---|
| **Paper out:** PDF writer, tiled and single-sheet pattern, calibration sheets, DXF-AAMA export | C1, C9, C11 |
| **Files in the app:** pattern import with the scale step, background layers, pattern export | C22, C20 |
| **Photo in, core:** markers, camera, rectified image, residual, trace, curve fitting; the synthetic camera | C2, C3, C4, C6 |
| **Photo in, app:** import steps, the trace over the photo, warnings | C2 to C6, C20 |
| **Fabric from a photo:** silhouette, inverse simulation, confidence, app | C15 to C19 |
| **Drafting:** pleat and tuck tools, slash and spread, walk seams, starter blocks | C12, C13, C14 |
| **Other files in:** PDF, GarmentCode | C7, C8 |
| Review; gate | C21, all |

## Decisions to take first

An ADR, before the photo slice, settles whether OpenCV is built in or the few parts needed (marker
detection, homography and lens fit, contour) are written here. D14 allows OpenCV, and `THIRD_PARTY.md`
has its build options; the questions are the size of the build and how photos (JPEG) are read.
