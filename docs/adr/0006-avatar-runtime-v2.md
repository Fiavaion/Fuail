# ADR 0006: Avatar runtime, format version 2

- **Status:** accepted (2026-12-10)
- **Relates to:** D10, D11, D14, FR-AVA-01 to 06, FR-MOT-02, Spike C
  (`docs/spikes/spike-c-avatar.md` §6), `docs/formats/avatar-runtime.md`

## Context

Spike C baked a body with three parameters (gender, weight, height) and posed it with rest
frames aligned to the model axes. M3 needs more:

- the FR-AVA-01 controls (height, build, age, sex-linked proportions);
- a solve from 15 body measurements (FR-AVA-02), which three global parameters cannot reach;
- anatomical bone frames, for pose presets (FR-AVA-05) and later retargeting (FR-MOT-02);
- named body points for measuring, for tapes and for arrangement points (FR-AVA-03, 06);
- a floor.

Spike C §6 listed these as open.

## Decision

The runtime file becomes version 2, still baked by `tools/bake_avatar/` from CC0 MakeHuman data
at the same pinned MPFB2 commit. Version 1 is no longer read: the file ships with the library and
is regenerated.

1. **Macro parameters:**
   - `gender` (0 female, 1 male);
   - `age` (0 = MakeHuman's `young`, 25 years; 1 = `old`, 90 years; linear in years between);
   - `muscle` (0, 0.5, 1 = min, average, max);
   - `weight` (0, 0.5, 1);
   - `height` (0, 1).

   Race stays frozen at a third each, and proportions at 0.5, as in Spike C; frozen terms are
   multiplied in and summed. Children are out of scope: the product is for adult bodies.
2. **Measurement modifiers:** MPFB2's 20 `measure-*` target pairs (`targets/{arms,feet,hands,legs,
   torso,neck,...}/measure-*-{decr,incr}`), CC0 like the rest of MPFB2's targets.
   - Each pair becomes one parameter with anchors −1, 0, 1: the `decr` target at −1, `incr` at +1.
   - The parameter's name is the target's stem, for example `measure-waist-circ`.
   - They apply additively after the macros, as in MakeHuman. The existing factor scheme expresses
     this unchanged.
3. **Storage:**
   - Modifier targets are local, so targets may be sparse: a vertex index list with its deltas.
   - The macro targets (about a hundred, dense) are stored as coefficients over a shared basis,
     the bake's truncated SVD of the target matrix. The bake keeps the smallest basis whose
     reconstruction error is at most 0.05 mm at every vertex of every target, and records the
     error it reached.
   - The file must stay under 6 MiB, so the embedded body does not slow every build.
4. **Bone frames:**
   - Each joint stores a head (the joint centre, as in version 1), a tail (from MPFB2's rig, by
     the same CUBE/MEAN/VERTEX strategies) and a roll.
   - Tails follow the shape through the targets, like heads.
   - The rest frame of a bone is Blender's convention: its +Y runs head to tail, rotated by roll
     about that axis. This is implemented independently from the published definition of
     Blender's bone matrices; no Blender or MPFB2 code is used.
   - `pose()` takes one rotation per joint in its bone's rest frame. Identity everywhere is still
     the rest pose (MakeHuman's A-pose).
5. **Poses:** the file carries named poses, each a sparse list of (joint, quaternion in the bone
   frame):
   - `a`, the rest pose, empty;
   - `t`, from MPFB2's `poses/default_fk/t-pose.json`, CC0;
   - `relaxed`, arms lowered towards the sides, authored in the bake script for this project.

   Pose from a motion frame (FR-AVA-05) arrives with BVH import in M6.
6. **Landmarks:**
   - Named body points that measurements, tapes and arrangement points are defined from, such as
     `crown`, `nape`, `bust_l`, `acromion_l`, `elbow_l`, `wrist_l`, `crotch` and `heel_l`.
   - Each is a vertex index chosen in the bake by a documented geometric rule on the base mesh
     (for example "most anterior vertex of the left breast region").
   - The mesh's topology is fixed, so a vertex index is stable across every shape (D8 is about
     cloth meshes; it does not apply to the body).
7. **Floor:**
   - `shape()` translates the body along Y only, so its lowest vertex in the rest pose lies on
     Y = 0. X and Z keep MakeHuman's frame, which is already symmetric about X = 0.
   - The body's own frame is therefore the world frame of a standing figure on the floor, the
     convention of Blender, Maya and Unreal characters.
   - Posing does not re-floor.
8. **Skinning** stays linear blend with four influences. Forearm twist is spread over MakeHuman's
   twist bones (`lowerarm01`/`02`, `upperarm01`/`02`) by the pose presets rather than by
   dual-quaternion skinning.

## Consequences

- Projects whose placements assumed Spike C's origin (near the crotch) need their positions
  raised by the depth of the default body's lowest vertex below that origin. Only the bundled
  samples exist, so schema 4 (ADR 0007) migrates them by that constant.
- Measurement definitions (girths as the convex hull of a body slice, lengths between landmarks)
  live in `fuail-core`, not in the file. Changing a definition changes no data.
- The licence audit of Spike C extends to the new files: the `measure-*` targets, the rig's tails
  and rolls, and `t-pose.json`. All are under MPFB2's CC0 data licence (`LICENSE.md` §C);
  `THIRD_PARTY.md` and `third_party/dependencies.json` are updated with the file list.
