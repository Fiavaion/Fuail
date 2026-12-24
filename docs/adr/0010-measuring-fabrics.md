# ADR 0010: Measured fabrics and virtual swatch tests (fabric file schema 2)

- **Status:** accepted (2026-12-24)
- **Relates to:** D7, D22, FR-FAB-03, FR-FAB-04, FR-FAB-05, FR-AI-01, NFR-QUAL-01, NFR-QUAL-02,
  ADR 0003, ADR 0004

## Context

FR-FAB-03 gives every value a provenance tag, but ADR 0003 stored one tag for the whole fabric. A
student with a ruler and scales measures some values and not others, so one tag would either call
guesses measured or hide what was measured. FR-FAB-04 turns readings into parameters, and
FR-FAB-05 runs the same tests in the simulation to set beside them.

## Decision

**Provenance per value.** A fabric's `measured` maps a parameter's key to the date and the swatch
it was measured on. A parameter not listed is provisional. This is `.fufab` schema 2; schema 1
files, and the fabrics in project files up to schema 4, still load. Changing a measured value by
hand makes that value provisional again and leaves the others alone.

**Readings.** `fabric::measure` is a pure function from readings to parameters, and
`fabric.measure` is the command that applies them, so the wizard is scriptable and undoes as one
step. Any subset of the tests can be given. Impossible readings, such as a strip that got shorter
under its weight, are refused with a reason. The readings themselves are not stored: the swatch
reference says where to find them, and the parameters are what the simulation uses.

**Bending length** comes from Peirce's rule at 41.5°, half the overhang. Solving the exact
heavy elastica gives a ratio of 2.0003, so the rule adds no error worth correcting.

**Virtual swatches** are small ordinary projects, meshed and simulated by the same code as a
garment, on the CPU solver so that the same fabric always gives the same reading. They report the
reading a student would take, not a parameter, so the two can be compared directly. The scene
tests for NFR-QUAL-01 and 02 use the same projects.

- The cantilever simulates one overhang of about twice the bending length and works back to the
  overhang that would reach 41.5°, rather than sliding the strip out.
- The drape follows Cusick: a 300 mm swatch on a 180 mm disc.
- The strips use the Fine settings. The drape uses the Normal ones and a looser rest speed
  (2 mm/s), because at Fine it takes minutes and a limp cloth's folds creep long after the shadow
  has stopped changing.

## Options considered

1. **One provenance per fabric, "partly measured" added.** Smaller change, but it cannot say which
   values are which, and FR-FAB-03 asks for the tag on every value.
2. **Storing the readings in the fabric.** Lets a mistyped reading be corrected later, at the cost
   of a second source of truth beside the parameters. Undo and typing it again are enough.
3. **Running the virtual tests on the GPU solver.** Faster, but the readings would differ slightly
   between machines, and these meshes are small.

## Consequences

- FR-AI-01 (M5) adds its photo provenance as another kind of entry in `measured`.
- The hang test on the bias reads about 13% less stretch in the simulation than the formula
  expects for a 50 x 200 mm strip, because the clamp and the weight stop its ends narrowing. A real
  strip does the same, so the wizard asks for a strip at least four times as long as it is wide.
- The drape coefficients of the presets rest on provisional values and are not a validation
  against real cloth.
