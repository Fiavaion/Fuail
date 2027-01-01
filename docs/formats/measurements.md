# Body measurements

The 15 measurements a user can enter to fit the built-in body (PRD FR-AVA-02; ADR 0007), how
they are taken on the body, how the fit finds a body for them, and the arrangement points that
pieces are placed at (FR-AVA-06). The names are used in `project.json` ([project.md](project.md)),
in body presets and in size-chart headers ([body.md](body.md)). Every value is in millimetres,
1 to 3000.

The code is `fuail-core/include/fuail/core/measure.hpp`; it and this page change together. The
definitions live in the code, not in the runtime file (ADR 0006), so changing one changes no data.

## Names

| Name | Meaning | Kind |
|---|---|---|
| `height` | standing height, floor to the top of the head | length |
| `bust` | girth round the fullest part of the bust or chest, level | girth |
| `underbust` | girth round the ribcage just below the bust, level | girth |
| `waist` | girth round the natural waist, the narrowest part of the torso, level | girth |
| `high_hip` | girth round the top of the hip bones, between the waist and the hip, level | girth |
| `hip` | girth round the fullest part of the seat, level | girth |
| `shoulder_width` | across the back, from one shoulder point to the other | length |
| `neck` | girth round the middle of the neck, square to it: the collar size | girth |
| `bicep` | girth round the fullest part of the upper arm, square to it | girth |
| `wrist` | girth round the wrist bone, square to the forearm | girth |
| `arm_length` | shoulder point over the elbow to the wrist bone | length |
| `back_waist_length` | centre back, from the nape of the neck down to the waist | length |
| `inseam` | inside leg, crotch to the floor | length |
| `thigh` | girth round the fullest part of the upper thigh, level | girth |
| `calf` | girth round the fullest part of the calf, level | girth |

The fit aims for each length within **5 mm** and each girth within **10 mm** (milestone M3, C1).

## How each is taken

Every measurement is taken on the body in its rest pose (the A pose), standing on the floor, from
the landmarks of the runtime file ([avatar-runtime.md](avatar-runtime.md), Landmarks) and the
joint centres (bone heads). Each has a **tape**: the polyline that a tape measure would follow,
whose length is the measurement (FR-AVA-03).

- A **girth** is a tape pulled round a section of the body. The body mesh is cut by a plane; of
  the closed loops the plane cuts, the one whose centre lies nearest a reference point is taken
  (so a section through the chest leaves out the arms); the tape is the convex hull of that loop,
  which bridges hollows such as the cleavage as a real tape does. Every corner of the tape is a
  point of the body surface.
- A **surface length** is a tape pulled taut over the body between two points, in a plane through
  both: the upper convex hull, on the outer side of the straight line between them, of the
  section's points between the two.

| Name | Tape |
|---|---|
| `height` | Vertical, from the floor straight up to `crown`. |
| `bust` | Level girth at the height of `bust_l`, round the torso. |
| `underbust` | Level girth at the height of `underbust_front` (the breast fold), round the torso. |
| `waist` | Level girth at the height of `waist_front` (the natural waist), round the torso. |
| `high_hip` | Level girth at the height of `high_hip_front`, round the torso. |
| `hip` | Level girth at the height of `hip_back` (the fullest seat), round the torso. |
| `shoulder_width` | Surface length from `acromion_l` to `acromion_r` across the back, in the plane through both and `nape`. |
| `neck` | Girth through the `neck02` joint, square to the line from the `neck01` joint to the `head` joint, round the neck. |
| `bicep` | Girth through `bicep_l`, square to the upper arm (`upperarm01.L` to `lowerarm01.L` joints), round the arm. |
| `wrist` | Girth through `wrist_l`, square to the forearm (`lowerarm01.L` to `wrist.L` joints), round the arm. |
| `arm_length` | Straight from `acromion_l` to `elbow_l`, then to `wrist_l`. |
| `back_waist_length` | Surface length from `nape` to `waist_back` down the centre back (the plane x = 0). |
| `inseam` | Vertical, from `crotch` straight down to the floor. |
| `thigh` | Level girth at the height of `thigh_l` (30 mm below the crotch), round the left leg. |
| `calf` | Level girth at the height of `calf_l`, round the left leg. |

"Round the torso" picks the loop nearest the point on the midline halfway between `waist_front`
and `waist_back` in depth; "round the leg" or "the arm" the loop nearest the limb's bone line at
the plane. The body is symmetric, so the left side stands for both.

The default body (every parameter at its default) measures height 1838, bust 963, underbust 890,
waist 787, high hip 845, hip 993, shoulder width 411, neck 349, bicep 296, wrist 157, arm length
619, back waist length 378, inside leg 880, thigh 583 and calf 387 mm.

### Custom tapes

A custom tape between two body points (FR-AVA-03) reports the straight distance and the length of
a tape pulled taut over the surface from one to the other. The surface tape is a surface length
(above) in the plane through both points that holds the surface's mean outward normal at them
(the area-weighted normals of the triangles round each point's nearest vertex), over the loops of
that plane's section that hold the two points.

## The fit

`body.fit` (and every row of a size chart) finds the built-in body's parameters for a set of
target measurements (FR-AVA-02):

1. Every parameter starts at its default. Parameters the caller gives are held at those values
   (clamped to their range); the rest are fitted. Starting from the defaults, not from the body
   as it is, makes the result depend on the targets alone.
2. The residual of each target is (measured − target) / tolerance. Each fitted parameter adds a
   weak pull towards its start, 0.02 × (value − start), so that parameters no target depends on
   stay where they were.
3. Levenberg-Marquardt with a forward-difference Jacobian (step 0.01, taken inwards at a bound),
   at most 40 steps. Each step keeps every parameter within its anchor range: a parameter at a
   bound that the step would push outwards is held for that step. It stops when every target is
   within a quarter of its tolerance, when a step lowers the cost by less than 1e-4 of it, or when
   no damping finds a lower cost.
4. The values are rounded to 1e-4, and the body they give is measured again for the report.

The Jacobian's columns are spread over threads; each column is computed the same way whatever the
thread count, so the result is the same on every run. A fit of all 15 measurements takes under
1.5 s on the development laptop.

The result lists, for each target, the value reached. A target missed by more than its tolerance
is **unmet**: the fit reports it with the string-table key `body.fit.unmet.<name>` and the values
`target` and `achieved` (mm, one decimal). An unmet target is not an error: `body.fit` stores the
parameters found and the targets as given, so the body panel can show each target, the value
reached and the difference.

### `body.fit`

| Argument | Type | Notes |
|---|---|---|
| `measurements` | object | each measurement name to its target, 1 to 3000 mm. Stored as the body's `measurements` |
| `parameters` | object, optional | parameter names to values held during the fit, each within −1 to 1 and clamped to its own range |
| `pose` | `a`, `t` or `relaxed`, optional | set in the same step (loading a preset is one undo) |

It stores every parameter of the built-in body (the fitted ones and the held ones) and the
targets, as one undoable step; the pose is kept unless `pose` is given. On an imported body it brings the built-in body
back, as `body.set_parameters` does.

## Arrangement points

The 13 arrangement points of the built-in body (FR-AVA-06) are frames on the body that a piece's
placement can be given in ([project.md](project.md), placements). Each is found on a section of the
body, like a girth:

- the **surface point** is where a ray from the loop's centre, in the plane, leaves the loop going
  outwards;
- the **span** is the stretch of body a piece placed there covers: for the front and back bodice,
  from the height of `hip_back` to the shoulders (the mean height of the acromions); for the sides,
  from `waist_front` to `bust_l`; for the front and back waist, from `hip_back` to `waist_front`;
  for a limb, from its distal joint three quarters of the way to its proximal one (further up, a
  cut across the limb takes in the torso); for the collar, its own section. The span is cut by 13
  evenly spaced sections square to the point's own;
- the **clearance** is a base clearance (20 mm on the torso and thighs, 15 mm on the arms and
  neck) plus how far any loop across the span reaches beyond the surface point outwards (a hollow
  such as the cleavage, or a belly, the shoulder blades or the buttocks), so that a flat piece
  starts clear of all of them;
- the **origin** is the surface point pushed out by the clearance along **z**, the outward
  direction in the section's plane;
- **y** is up (for a limb: along the limb, towards the body), made square to z; **x** = y × z;
- the **wrap radius** is that of the smallest circle through the origin, centred on the line back
  from it along z, that keeps every point of the loops across the span at least half the base
  clearance inside it. A piece wrapped round it (about the frame's y) starts outside the body
  across its span; how far the piece itself reaches beyond the span is up to the pattern.

The front and back bodice differ in two ways, so that a front and a back placed there start with
their side seams near each other and drape as one garment:

- they share one wrap: the circle centred halfway between the furthest the loops across the span
  reach forwards and backwards, that keeps the loops from the bottom of the span up to `bust_l` the
  base clearance inside it. (Higher loops take in the arms.) Each origin is where z meets that
  circle, so its clearance is what that leaves;
- their origins are raised or lowered to the middle of the span, where the middle of a bodice
  belongs, instead of the height of the section.

| Name | Section | Outwards |
|---|---|---|
| `front_bodice` | level at the height of `bust_l`, round the torso | +Z (front) |
| `back_bodice` | the same | −Z (back) |
| `side_l`, `side_r` | level halfway between `bust_l` and `waist_front`, round the torso | +X, −X |
| `waist_front` | level at the height of `waist_front`, round the torso | +Z |
| `waist_back` | the same | −Z |
| `collar` | level at the height of `nape`, round the neck | −Z |
| `upper_arm_l`, `upper_arm_r` | square to the upper arm at the midpoint of the `upperarm01` and `lowerarm01` joints | +X, −X, made square to the arm |
| `forearm_l`, `forearm_r` | square to the forearm at the midpoint of the `lowerarm01` and `wrist` joints | +X, −X, made square to the arm |
| `thigh_l`, `thigh_r` | square to the thigh at the midpoint of the `upperleg01` and `lowerleg01` joints | +Z, made square to the leg |

The frames are found on the body's rest shape, so they follow every shape change. On a posed body
each frame is carried by the skinning transform of the joint that most moves the body vertex
nearest its surface point.
