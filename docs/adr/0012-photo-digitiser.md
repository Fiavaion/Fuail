# ADR 0012: Reading paper patterns from a photo

- **Status:** accepted (2026-12-24)
- **Relates to:** D2, D11, D14, D16, FR-IMP-03, FR-IMP-05, FR-AI-01, NFR-QUAL-05, NFR-QUAL-06

## Context

A student photographs a paper piece beside something printed at a known size, and the program must
give the outline back at 1:1, within 2 mm over a metre, and say so when it cannot. The camera is an
unknown phone. The fabric estimate (FR-AI-01) needs the same marker, camera and silhouette steps.

## Decision

**OpenCV, built from source, in `fuail-core`.** Finding markers under classroom light and refining
their corners to a fraction of a pixel is the part that fails in the field, and OpenCV's has years
of use behind it. Only `core`, `imgproc`, `calib3d` and `objdetect`, with what they need, are built
(`cmake/opencv.cmake`): static, with every optional and binary part off. It is built once for each
build folder, apart from this project, which takes about 6 minutes; as a subdirectory it would add
22 seconds to every reconfigure. OpenCV types stay inside `src/digitise/`.

**Photo files are read by the app**, through the system's own reader (WIC on Windows), which already
turns them the right way up. The core takes pixels, so OpenCV's image codecs are not built.

**One kind of target.** Every printed target is a ChArUco board: a chessboard with a numbered marker
in each white square. There are three pages: an A4 sheet, an A3 sheet, and an A4 page with four small
boards to cut apart and lay round a large piece. All use one dictionary with separate numbers, so any
mixture can be in the photo.

**One camera model, solved from one photo.** The unknowns are the focal length, two radial
distortion terms, the pose of the table, and where each further board lies on it. They are fitted
together to every corner found, by least squares on pixel distances. One photo of one sheet leaves
some of these poorly known, so mild prior values stand for what phone cameras are like.

**Two numbers say how good it is.** The residual is how far the boards' corners land from where they
were printed. It catches a bent or badly printed sheet, but not a piece lying far from the sheet,
where nothing was measured. So the fit's own uncertainty is carried to the traced outline as well,
and the error reported for a piece is the larger of the two. Above 1 mm the app warns.

**A sheet printed at the wrong size cannot be seen in the photo**, because everything scales with it.
Each page has a 150 mm line to measure, and the app asks for its length.

**The paper is found by colour**, as the regions that differ from the table, with each side's colour
allowed to vary smoothly across the picture for uneven light. The edge is then placed between pixels,
split at corners, and fitted with lines and cubic Béziers.

## Options considered

1. **Writing the marker detector here.** A few hundred lines and no dependency, but its failures
   would show only with real phones in real rooms, which we cannot test at volume.
2. **OpenCV's prebuilt package.** Quick to install, but it is one large DLL with FFmpeg and image
   codecs in it, and there is none for macOS.
3. **OpenCV 5.** Newer, but it moves the calibration code between modules and brings more with it;
   4.14 is still maintained.
4. **A plain homography.** Four points and no camera model, but it ignores lens distortion, which at
   the edge of a phone picture is several millimetres on a table.

## Consequences

- The first configure of a build folder downloads 92 MB and takes about 6 minutes longer, in CI too.
- The paper must not touch the printed sheet: white on white has no edge there. The app says so.
- Lines drawn on the paper are not read (FR-IMP-03 leaves that for later); the student traces them
  over the picture.
