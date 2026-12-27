# ADR 0014: Pleats, and cloth that starts folded

- **Status:** accepted (2026-12-24)
- **Relates to:** D8, FR-PAT-09, FR-SEW-07, FR-SEW-11, FR-SIM-01, ADR 0003, ADR 0007, ADR 0008

## Context

The slash-and-spread, pleat and tuck tools change a piece that is already sewn, pinned and painted.
Three questions came up that the earlier decisions leave open: what the pleats are once made, what
happens to a seam that ran along the edge where they went in, and how the cloth gets into its folds.

## Decision

**A tool leaves ordinary pattern geometry behind.** A pleat is two or four fold lines with a rest angle
of 180 degrees either way, and a short seam at each fold that holds its layers together at the top. A
tuck's seam runs along its stitching line. There is no pleat object: the lines and seams can be edited
or deleted like any others, the file format is unchanged, and one undo removes the lot.

**A slash moves cloth; it does not stretch it.** The cloth to the right of the line, looking from its
first end to its second, moves rigidly, and with it every mark, dart, pin, tack, seam end and texel on
it. Edges the line does not cut keep their shape to the last digit. Texels in the opening get the values
beside it.

**A seam along a pleated edge passes over the pleats.** The waistband was as long as the edge before
the pleats went in, and it is as long as the pleated edge afterwards, so its seam is split round each
opening. After a plain slash it is not: there the extra length is meant to be sewn, as gathers or by
lengthening the other side.

**Two seams may sew the same stretch.** Under the band lie the cloth on top of a pleat, which the band's
seam holds, and the folds behind it, which the pleat's own seam holds to that same cloth. The mesher
lays the vertices of such seams in their order in the project, and a later one takes over the vertices
it finds. This lifts the limit of ADR 0003's mesher that refused it.

**A seam within a folded piece is judged as folded.** ADR 0003 calls a seam twisted when both sides
have their cloth on the same side of the sewing. The layers of a pleat do, rightly. So two runs of one
piece that has pressed folds are twisted when, folded, the start of each lies nearer the other's end.

**Lines pressed flat start folded.** A fold line of 180 degrees that runs straight from edge to edge is
folded before the first step: the piece is laid out with its layers one above the other, twice the
cloth's thickness apart (1 mm at least). Started flat, a knife pleat closes well enough, but box and
inverted pleats buckled to whichever side they met first, and a stronger fold only made them do it
faster. An iron does not leave that to chance either. Lines that end inside the piece, curve, cross
another, or have any other angle act through their rest angle alone, as before.

## Consequences

- The layers of a pressed pleat lie closer than the contact search looks, so there are many pairs, and
  the vertices next to a crease can hardly move between two searches (ADR 0008). A panel of 1,300
  vertices with three pleats searches in every iteration and takes 1 to 3 s a frame on three threads. It
  settles within a second of simulated time. Making this cheaper belongs with the motion bounds
  (notes/TODOs.md).
- Projects saved before this with a 180 degree fold line across a piece start differently. No sample
  has one: the pleated skirt's folds are seams between panels.
- A tuck is pressed to one side.
- A linked partner's pleats mirror the piece's, with seams of their own.
