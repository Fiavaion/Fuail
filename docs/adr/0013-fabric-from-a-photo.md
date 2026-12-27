# ADR 0013: Bending stiffness from a photo of a drape

- **Status:** accepted (2026-12-24)
- **Relates to:** D5, D7, D16, D23, FR-AI-01, FR-FAB-05, NFR-PERF-07, ADR 0008, ADR 0010, ADR 0012

## Context

A student lays a 300 mm circle of cloth on a round support, photographs it from above, and wants its
bending stiffness along and across the grain. PRD §4.12.1 asks for this by inverse simulation: change
the stiffness until the simulated outline matches the photographed one.

Done literally, that fails. **Drapes are chaotic.** Two simulations of satin whose stiffness differs by
0.1% can fall into different folds, and their outlines then differ by more than those of two cloths
whose stiffness differs by half. The distance between outlines has no slope to follow, and the best
of many falls is best by luck. The size of the shadow alone (the drape coefficient) is smooth enough,
but it gives one number where two are wanted.

## Decision

**Lead the simulated cloth into the photo's folds, then ask how much it disagrees.** Its edge is
drawn, level, towards the photographed outline while it falls. It starts several times stiffer than it
will end, so the large folds settle first. Then it is let go but for a slight hold, 3% of its weight for
each 10 mm out of place. Cloth of the right stiffness stays; softer cloth sinks and stiffer cloth lifts,
in a way that changes smoothly with the stiffness.

**A surface through many drapes gives the answer.** The search has three steps:

1. Fourteen free falls, equally stiff both ways, bracket the stiffness by the size of the shadow.
2. Drapes led over a wide range round it, 172 in three rounds, each round closer and centred on the
   answer of the one before.
3. A quadratic surface through their outlines, taken along the directions in which they vary most.
   Where the photo lies on it gives warp and weft; what the surface leaves unexplained, with the
   photo's own error, gives how sure each is.

The rounds after the first matter because the shadow's size says nothing of warp against weft: a cloth
much stiffer one way can lie at the edge of the first round, where the surface is poor.

**No two led drapes share a mesh.** Which folds settle where depends on where the particles lie: the
same cloth in the same folds on another mesh of 10 to 12 mm has its outline 3 to 5 mm elsewhere, which
is as much as a 30% change in stiffness does. On one mesh that error would be in every drape alike and
end in the answer. With a mesh of its own for each, 8 to 14 mm depending on the support, it scatters
and the surface averages it out. Friction and the solver's own settings move a settled drape by no
more than 0.2 mm.

The band shown is 95%, and never narrower than about 18% either way, because the simulation itself is
no surer than that (below). The outcome does not depend on the number of threads.

**The camera is part of the comparison.** The cloth hangs above the printed sheets, so its outline is
not where it seems to be on the table. The simulated cloth is seen from the camera's place, which comes
from the sheets, so the photo need not be square on. This needs the height of the support, which the
student types.

**The student draws a 100 mm line along the grain, through the middle of the swatch, and marks its
ends in the photo.** It gives the grain direction, which nothing else in the picture shows, and how far
off the support's middle the swatch lies. Its length also checks the typed height.

**It refuses rather than guesses** (FR-AI-01b): when the sheets fit worse than 1 mm, the swatch is
more than 10 mm off centre, the line is the wrong length, the cloth hangs straight down or barely
bends, no drape comes within 4.5 mm of the outline, or the answer is too unsure.

**Limp cloth goes on a wider support.** On a 180 mm support, satin, chiffon and jersey hang almost
straight down whatever their stiffness (PRD R10). On about 230 mm less hangs over and the outline
tells them apart. The program asks for the wider support when it sees such cloth. The standard
drape test (BS 5058) meets the same problem with other sizes of swatch.

**No learned model.** The start comes from the shadow's size, so nothing has to be trained or shipped.

## Options considered

1. **Matching outlines of free falls**, by descent or by sampling. Fails for the reason above.
2. **Comparing statistics that ignore where the folds are** (number of folds, their depth, the area).
   These are smooth on average, but one photo is one sample, and the spread between falls of the same
   cloth is as large as the effect of a 40% change in stiffness.
3. **Holding the cloth in the photo's folds and reading the force.** The force depends on how the
   outline was traced more than on the stiffness.

## Consequences

- An estimate keeps every processor thread but two busy for about a minute, so it runs in the
  background with its progress shown, and can be stopped.
- The result is as good as the simulation. Drapes simulated on a mesh of 6 to 7 mm read about 5%
  stiffer along the warp than they are, so the answer is lowered by that much. Real cloth has no mesh,
  and may need another correction.
- Tried on four sets of drapes of the 12 presets, simulated on meshes of 6 to 7 mm that the search
  never uses, all 96 values lay within the band shown and 86 within 15%. The ten that did not were nine
  of satin, chiffon, viscose lining and wool suiting, and one of organza. For limp cloth the band is
  wide, up to about 60% above the answer along the weft, and that is honest: one photo of one drape
  says no more.
- PRD M5 asks for 15% on every preset. On the kept set the wefts of satin (15%), organza (17%) and
  viscose lining (27%) are read too stiff for it (TD-008). Which values miss changes with the smallest
  change to the simulation, since other folds settle.
- Along the weft the answers average 4% too stiff, but by 1% to 9% from set to set. That is too unsteady
  to correct for.
- Accuracy on synthetic photos of the presets is checked in `tests/scenes/fabric_photo_test.cpp`.
  Accuracy on real swatches is still to be measured against the cantilever test (PRD M5).
- The optional second photo from the side is not used.
