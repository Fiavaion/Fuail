# Avatar runtime file (`.fuavatar`), format version 2

The parametric body that `fuail-core` evaluates at runtime (PRD D11, FR-AVA-01, FR-AVA-05; design:
ADR 0006). It is baked offline by `tools/bake_avatar/bake_avatar.py` from CC0 MakeHuman assets and
read by `fuail::avatar::BodyModel` (`fuail-core/include/fuail/core/avatar.hpp`). Version 1 (the
M0 Spike C format) is no longer read: the loader reports it as an unsupported version.

## Conventions

- Binary, little-endian, no padding. `u16`/`u32`/`i32` integers, `f32` IEEE floats, `i16`
  signed integers.
- Lengths in **millimetres** (D10). The loader converts to metres; nothing in the core sees mm.
- Model axes: +Y up, +Z the body's front, +X the body's left. The file keeps MakeHuman's origin
  (roughly the crotch); the runtime stands every shape on the floor (see Evaluation).
- `string` = `u32` byte length (at most 256) followed by UTF-8 bytes, no terminator.
- Vertex indices are `u16`, so a file holds at most 65,535 vertices; joint indices are `u16`.

## Layout

| Field | Type | Notes |
|---|---|---|
| magic | 8 bytes | `FUAVATAR` |
| version | u32 | 2 |
| V | u32 | vertex count (1 to 65535) |
| T | u32 | triangle count |
| J | u32 | joint count (1 to 65535) |
| K | u32 | skinning influences per vertex (1 to 8) |
| P | u32 | parameter count |
| B | u32 | basis vectors of the dense macro targets |
| M | u32 | macro target count |
| S | u32 | sparse target count |
| L | u32 | landmark count |
| Q | u32 | pose count |
| parameters | P × { string name, f32 default, u32 A, f32 anchors[A] } | anchors strictly increasing |
| base vertices | f32[V × 3] | mm |
| triangles | u16[T × 3] | indices into the vertices; counter-clockwise seen from outside |
| joints | J × { string name, i32 parent, f32 head[3], f32 tail[3], f32 roll } | parent < own index, -1 for the root; head and tail of the bone in the base mesh, mm, distinct; roll in radians (Blender's bone roll, see Bone frames) |
| skin joints | u16[V × K] | joint index per influence, strongest first |
| skin weights | f32[V × K] | per vertex: each in [0, 1], summing to 1 |
| basis | B × { f32 scale, i16 deltas[V × 3], f32 heads[J × 3], f32 tails[J × 3] } | vertex offsets `delta_mm = value × scale`; joint head and tail offsets in mm |
| macro targets | M × { factors, f32 coefficients[B] } | the target is `Σ_b coefficients[b] × basis[b]` |
| sparse targets | S × sparse target | see below |
| landmarks | L × { string name, u16 vertex } | names unique |
| poses | Q × { string name, u32 E, E × { u16 joint, f32 q[4] } } | names unique; joints strictly increasing; `q` = (w, x, y, z), a unit quaternion within 1e-3 |

`factors` = `u32 F` (at most P) followed by F × { `u32 parameter`, `u32 anchor` }.

Each sparse target:

| Field | Type | Notes |
|---|---|---|
| factors | see above | |
| N | u32 | vertices moved |
| vertices | u16[N] | strictly increasing |
| scale | f32 | mm per unit of `deltas` |
| deltas | i16[N × 3] | offsets of the listed vertices, `delta_mm = value × scale` |
| E | u32 | joints moved |
| joints | E × { u16 joint, f32 head[3], f32 tail[3] } | joints strictly increasing; head and tail offsets, mm |

The file ends after the last pose; trailing bytes are an error. Every float must be finite.

## Evaluation

**Coefficients.** For parameter values `x[p]` (clamped to each parameter's anchor range), the
interpolation coefficient of anchor `a` of parameter `p` is the piecewise-linear "hat" weight: if
`x[p]` lies between anchors `a_i` and `a_i+1`, anchor `i` gets `1 - t` and anchor `i+1` gets `t`
with `t = (x - a_i) / (a_i+1 - a_i)`; every other anchor gets 0. A target's coefficient `c` is the
product of the coefficients of its factors. This is Anny's phenotype scheme (NAVER LABS,
Apache-2.0), implemented independently.

**Shape.** With `w_b = Σ_macro c × coefficients[b]`,

    vertices = base + Σ_b w_b × basis[b].deltas × basis[b].scale + Σ_sparse c × deltas × scale
    heads    = rest heads + Σ_b w_b × basis[b].heads + Σ_sparse c × heads
    tails    = rest tails + Σ_b w_b × basis[b].tails + Σ_sparse c × tails

(sparse targets add to their listed vertices and joints only). Then the body is stood on the
floor: every vertex, head and tail is translated along Y by `-min(vertices.y)`, so the lowest
rest-pose vertex lies on Y = 0. X and Z are not changed; MakeHuman's mesh is symmetric about
X = 0. `Shape::lift` reports the translation.

**Bone frames.** A bone's rest frame is Blender's bone convention, evaluated in Blender's axes
(+Z up, -Y front), where a model point `(x, y, z)` is `(x, -z, y)`:

1. `n` = the unit vector from head to tail, in Blender's axes.
2. `A` = the rotation that takes +Y onto `n` along the shortest arc: about the axis `+Y × n`
   by the angle `acos(n.y)` (the identity when `n` = +Y). If `n` is within 1e-6 of -Y, `A` is
   the half turn about +Z.
3. `F_blender = A × R_Y(roll)`: the roll turns the frame about the bone's own +Y.
4. `F = C × F_blender` with `C` the change of axes from Blender's to the model's,
   `(x, y, z) → (x, z, -y)`.

The columns of `F` are the bone's X, Y and Z axes in model axes; Y points from head to tail.
This is implemented from the published definition of Blender's bone matrix; no Blender or MPFB2
code is used.

**Pose** (linear blend skinning). One rotation `R_j` per joint, expressed in its bone's rest
frame; all identities are the rest pose (MakeHuman's A pose). With rest frames `F_j` and heads
`h_j` of the shape, joints in parent-first order:

    W_root = F_root × R_root,               p_root = h_root
    W_j    = W_parent × F_parentᵀ × F_j × R_j
    p_j    = p_parent + W_parent × F_parentᵀ × (h_j - h_parent)

`p_j` is the posed head of joint `j`. Each joint's skinning transform maps a rest point `v` to
`p_j + W_j × F_jᵀ × (v - h_j)`, and a vertex moves to the weighted sum of its influences'
transforms. Posing does not re-floor the body.

**Poses in the file** are sparse: joints not listed keep the identity.

## Contents of `assets/avatar/body.fuavatar` (bake of 2026-12-10)

- 13,380 vertices and 26,756 triangles: the `body` group of MakeHuman's `hm08` base mesh, quads
  split into two triangles each. Helper geometry (eyes, teeth, tongue, eyelashes, hair, tights,
  skirt, joint cubes) is dropped.
- 163 joints: MPFB2's `rig.default.json`. Each head and tail is the mean of the vertices the rig
  names for it (its CUBE, MEAN and VERTEX strategies; joint cubes are helper geometry, so heads and
  tails are baked per target rather than derived from the body vertices), and the roll is the
  rig's.
- K = 4: the four strongest weights of MPFB2's `weights.default.json` (the original MakeHuman
  weights), renormalised.
- 25 parameters, in this order:
  - five macros (ADR 0006 §1): `gender` (anchors 0, 1: female, male; default 0.5), `age` (0, 1:
    `young` 25 years, `old` 90 years; default 0), `muscle` (0, 0.5, 1: min, average, max; default
    0.5), `weight` (0, 0.5, 1; default 0.5), `height` (0, 1: min, max; default 0.5). The defaults
    are Spike C's body.
  - twenty measurement modifiers (ADR 0006 §2), each with anchors −1, 0, 1 (MPFB2's
    `measure-*-decr` target at −1, nothing at 0, `measure-*-incr` at +1) and default 0, in this
    order: `measure-ankle-circ`, `measure-bust-circ`, `measure-calf-circ`,
    `measure-frontchest-dist`, `measure-hips-circ`, `measure-knee-circ`,
    `measure-lowerarm-length`, `measure-lowerleg-height`, `measure-napetowaist-dist`,
    `measure-neck-circ`, `measure-neck-height`, `measure-shoulder-dist`, `measure-thigh-circ`,
    `measure-underbust-circ`, `measure-upperarm-circ`, `measure-upperarm-length`,
    `measure-upperleg-height`, `measure-waist-circ`, `measure-waisttohip-dist`,
    `measure-wrist-circ`.
- 112 macro targets from 192 MPFB2 files. Race is frozen at a third each of `african`, `asian`
  and `caucasian`, and proportions at 0.5 (`ideal` and `uncommon` each 0.5); frozen terms are
  multiplied in and targets with the same exposed factors are summed: 4 race sums (gender × age),
  36 universal + proportions sums (gender × age × muscle × weight) and 72 height targets
  (gender × age × muscle × weight × height).
- **Basis: B = 54** vectors, the truncated SVD of the 112 macro targets (vertex, head and tail
  deltas together; the targets have rank 54). Stored as written (i16 vertex deltas, f32
  coefficients), the worst reconstruction error over every vertex of every target is
  **0.019 mm** (tolerance 0.05 mm), and over every joint head and tail 0.0001 mm.
- 40 sparse targets (the 20 `measure-*` pairs), 101,275 vertex entries in all.
- 28 landmarks and 3 poses, listed below.
- **6,062,358 bytes** (5.78 MiB; budget 6 MiB); SHA256
  `57190b9ac406e03e08dad437de9d3dbb3df8fedec181c73b8a7612aa5074aa0d`. The bake is deterministic:
  re-running it gives the same bytes.
- The default body's lowest vertex lies **818.36 mm** below MakeHuman's origin, so `shape()`
  raises it by that much (version 1's default body gives the same, 818.36 mm, within 0.01 mm).

### Landmarks

Each landmark is one vertex index, chosen in the bake by the rule below on the default shape
(all parameters at their defaults, before flooring), except `bust_l`, which is found on the
female body (`gender` 0, other defaults) because the default's breast apex is not its nipple.
The mesh topology is fixed, so the same vertex serves every shape. "Midline" means
`|x| < 0.5 mm`; "front" and "back" midline vertices have a normal with `z > 0.5` or `< -0.5`;
"dominated by" refers to a vertex's strongest skinning influence; "the left arm" is the joint
`clavicle.L` and its descendants, "the left leg" `upperleg01.L` and its descendants, and "an arm
bone" either arm's joints; a "slab" is the set of
vertices within 10 mm of a plane (about half the mesh spacing); "nearest the level h" means the
vertex whose height is closest to `h`. Ties go to the lowest vertex index. Joint positions are
bone heads.

| Name | Rule |
|---|---|
| `crown` | Highest midline vertex. |
| `nape` | Back midline vertex nearest the level of the `neck01` joint (the cervicale, C7). |
| `chin` | Midline vertex dominated by `jaw` that is farthest forward and down (largest `z − y`). |
| `neck_front` | Front midline vertex below `neck01`, nearest to the midpoint of the `clavicle.L` and `clavicle.R` joints (the jugular notch). |
| `neck_side_l` | In the left half of the coronal slab through `neck01`, among vertices above `acromion_l` and below 40 mm above `nape`: the outline vertex farthest from the chord between the slab's outermost vertex and its highest one (the corner where the neck meets the shoulder slope). |
| `acromion_l` | Highest vertex within 10 mm in X and Z of the `upperarm01.L` joint (the top of the shoulder above the joint). |
| `armpit_l` | In the left half of the coronal slab through `upperarm01.L`, among vertices more than 20 mm below that joint and medial to it: the highest (the apex of the armpit). |
| `bust_l` | On the female body: the vertex farthest forward on the left, not dominated by an arm bone, between the lowest vertex dominated by `breast.L` and the `upperarm01.L` joint's height (the bust point). |
| `underbust_front` | Front midline vertex nearest the level of the lowest vertex dominated by `breast.L` (the breast fold). |
| `waist_front`, `waist_back` | Front and back midline vertices nearest the natural-waist level: the height, in 1 mm steps between the `upperleg01.L` joint and the breast fold, where the section through the mesh (arm bones excluded) is narrowest in X. |
| `navel` | The front midline vertex from 120 mm below to 20 mm above the waist level that is deepest relative to the front midline vertices 10 to 40 mm above and below it. |
| `crotch` | Lowest midline vertex. |
| `hip_back` | Back midline vertex nearest the level of the fullest buttock: the farthest-back vertex, not dominated by an arm bone, between `crotch` and the waist level. |
| `high_hip_front` | Front midline vertex nearest the level halfway between the waist and `hip_back`. |
| `elbow_l` | Farthest-back vertex dominated by the left arm, in the slab through the `lowerarm01.L` joint normal to the upper arm (the point of the elbow). |
| `bicep_l` | Farthest-forward vertex dominated by the left arm, in the slab through the upper arm's midpoint (between the `upperarm01.L` and `lowerarm01.L` joints) normal to it. |
| `wrist_l` | Vertex dominated by the left arm, in the slab through the `wrist.L` joint normal to the forearm, farthest towards the little finger (the direction to `finger5-1.L`, made normal to the forearm): the ulnar styloid. |
| `thigh_l` | Outermost vertex dominated by the left leg in the horizontal slab 30 mm below `crotch`. |
| `knee_l` | Farthest-forward vertex dominated by the left leg in the horizontal slab through the `lowerleg01.L` joint (the kneecap). |
| `calf_l` | Farthest-back vertex dominated by the left leg between the `lowerleg01.L` joint and 50 mm above the `foot.L` joint (the fullest calf). |
| `ankle_l` | Outermost vertex dominated by the left leg in the horizontal slab through the `foot.L` joint (the lateral malleolus). |
| `heel_l` | Farthest-back vertex dominated by the left leg below the `foot.L` joint. |
| `sole_l` | Lowest vertex dominated by the left leg. |
| `bust_r`, `acromion_r`, `neck_side_r`, `armpit_r` | The mirror image (−x, y, z) of the left landmark's vertex (the mesh is symmetric to 0.1 mm). |

### Poses

Rotations are stored as quaternions in each bone's rest frame. The authored angles below are
Euler angles in radians in Blender's XYZ order (`R = R_Z × R_Y × R_X`), the convention of MPFB2's
pose files.

| Name | Content | Check |
|---|---|---|
| `a` | Empty: the rest pose, MakeHuman's A pose (upper arms about 48° below horizontal) | — |
| `t` | MPFB2's `poses/default_fk/t-pose.json`, `bone_rotations` only (16 bones: clavicles, shoulders, upper arms, forearms, pelvis, upper legs, feet); its root translation (under 6 mm) is not used | Upper arms within 0.6° of horizontal on the default body |
| `relaxed` | Authored for this project: `upperarm01.L` (0, 0, −0.45), `upperarm01.R` (0, 0, 0.45), `lowerarm01.L` and `lowerarm01.R` (−0.3, 0, 0): arms lowered to about 74° below horizontal, elbows straightened 17° | The bake refuses a relaxed pose that brings an arm within 5 mm of the trunk or legs (arm vertices more than 30 mm from the trunk at rest; the armpit is one surface); 6.5 mm at the default body |

## Regenerating

From the repository root, with Python 3.11 or later (Windows paths shown; on macOS use
`.venv/bin/python`):

    python -m venv tools/bake_avatar/.venv
    tools/bake_avatar/.venv/Scripts/python -m pip install -r tools/bake_avatar/requirements.txt
    tools/bake_avatar/.venv/Scripts/python -I tools/bake_avatar/bake_avatar.py

The tool downloads each source file listed in `tools/bake_avatar/sources.json` from MPFB2 at
commit `3dd4b202ab5c2f1ac47e391d89302e0258ca3803` into `.scratch/bake_avatar/` (gitignored),
refuses any file whose SHA256 differs from the pinned value, and writes
`assets/avatar/body.fuavatar`. It prints the basis size and error, the relaxed pose's clearance
and the default body's lowest vertex, and refuses to write a file of 6 MiB or more.

To look at the result, build `fuail-avatar-dump` (with the tests), write OBJs (default, short,
tall, heavy, male, old, muscular, a wide waist, the T and relaxed poses) and a landmark list, and
render them:

    build/<dir>/tests/tools/Release/fuail-avatar-dump assets/avatar/body.fuavatar .scratch/avatar
    tools/bake_avatar/.venv/Scripts/python -I tools/bake_avatar/preview_obj.py .scratch/avatar .scratch/avatar/*.obj

## Versioning

Any change to the layout or the meaning of a field increments `version`. The loader accepts
only the version it was written for and reports any other as unsupported.
