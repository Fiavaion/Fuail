# Movement: files, bone mappings, and how a body follows them

Covers FR-MOT-01 to FR-MOT-07. Code: `fuail-core/src/motion/`, `fuail-core/src/io/bvh.cpp`,
`fuail-core/src/io/fbx_motion.cpp`.

## What is read

| Format | Taken | Left |
|---|---|---|
| BVH | The first tree of joints and all its frames. Any channel order; position channels on any joint | Files with more than one figure are refused |
| FBX | Every bone and what it hangs from; the first animation, sampled at the file's own frame rate. The rest pose is the skin's bind pose where the file has one | Meshes, other animations, scaling of bones other than its effect on where the next bone is |

The unit and the axes of a file are not needed: up is the axis that best follows hips to shoulders in the
rest pose, left the one from the right hip to the left, and sizes are taken in proportion to the legs.

A recording may have up to 1,000 bones and 50 million poses (bones times frames). Bone names that are not UTF-8 are
read as Latin-1.

A walk in which a joint moves faster than 20 m/s is refused, with the time at which it does: that is a fault in the
recording, and no contact could follow it.

## Whose bone is whose

A body has 20 parts that a recording can move. These are needed: `hips`, `upper_arm_left`,
`upper_arm_right`, `forearm_left`, `forearm_right`, `thigh_left`, `thigh_right`, `shin_left`, `shin_right`,
`foot_left`, `foot_right`. The others follow their neighbours when they have no bone: `chest`, `neck`,
`head`, `shoulder_left`, `shoulder_right`, `hand_left`, `hand_right`, `toes_left`, `toes_right`.

Three sets of names are known and found by themselves: Xsens (also 100STYLE), CMU (the usual BVH conversion)
and Mixamo. A prefix that all bones share, such as `mixamorig:`, does not matter.

### Mapping file (`.fubones`)

JSON, UTF-8:

```json
{
  "schema": 1,
  "bones": {
    "hips": "Hips",
    "thigh_left": "LeftUpLeg"
  }
}
```

`schema` is 1. Each key of `bones` is a part, each value the name of the recording's bone, exactly as in the
file. Parts may be left out; an unknown part is an error.

## How the body follows

1. **Limbs point as recorded.** Each bone's turn away from its own rest pose is given to the body's joint,
   after the joint has been turned to where the recording's bone points at rest. So the two may rest
   differently, as a T pose and an A pose do. The bend from hips to chest is shared along the spine.
2. **The stride fits the legs.** The hips travel as recorded, scaled by the body's leg length over the
   recording's.
3. **The start.** The first frame is above the origin. The walk is turned so that the body faces +Z on
   average over the first second.
4. **The feet.** A foot stands while the recording's ankle or toe joint is within 35 mm of its lowest (on this
   body's scale) and moves along the floor at less than 0.45 m/s: on its ball if the toes do, else on its heel. A standing foot is held in place with its lowest point on the floor by bending hip and
   knee. Through the air the correction eases from one step's to the next. The hips come down where a leg
   would not reach.

## The walk library

`assets/motion/` holds the clips that ship, compiled into the program: `library.json` and a BVH file for each
clip, both written by `tools/bake_motion/bake_motion.py`. Every clip starts at the origin, faces +Z and has 30
frames a second.

| Kind | What it is |
|---|---|
| `walk` | One stride or more, straight ahead. Its last frame is its first, further on, so it can go on for ever |
| `stand` | Standing on the spot, repeating in the same way |
| `turn` | A half turn in the middle of a walk. It does not repeat |

For each clip `library.json` gives `id`, `kind`, `character` (named in the string table under
`motion.character.`), `style` (the makers' own name) and `source`; for each source `title`, `author`, `url`,
`licence` and `changes`. To add recordings, list them in `tools/bake_motion/sources.json` with their
checksums and run the script; the build picks up what it writes.

## One after another

A sequence is a list of steps, each a recording and how long it is played. A step begins before the one before it
has ended, and they fade into each other over 0.4 s or half the shorter step.

- A step that repeats begins at the point of its round where the body is most like it was. Before a step that
  does not repeat, a repeating one goes on for up to one round more until the two fit.
- Half-way through the fade both bodies are in one place and on one course. A course within 0.2 radians of a
  right angle to the first is made exactly that, so a walk back is parallel to the walk out.
- Then the feet are put right as above, over the whole sequence. A foot that has to be put down elsewhere is
  given time to get there, at 0.6 m/s, and is lifted on the way.
- From the pose the garment was draped in, the body goes to the first frame in at least 1 s, and slowly enough
  that no joint moves faster than 1.2 m/s against the origin. Then it sets off: the first step is played from a
  standstill up to its own pace over 1 s. Started at full pace, the body was at 1.1 m/s within two frames.

## Room for cloth

The recorded actor's arms hang where their own body let them. On this body they would pass through the trunk and the
thighs, and cloth between two parts of a body that overlap has nowhere to be. After the feet, the arms are
therefore swung outwards, over the whole sequence:

- First the upper arm from the shoulder, the forearm still pointing where it did; then the forearm from the
  elbow; then the whole arm, for what is left. In the walks the upper arm goes out by about 12° on average.
- How far is read from the body's outline seen from that side: at the height and depth of each point of the
  arm's skin, how far out the trunk or a leg comes. The arm keeps 15 mm from it, less near the armpit, and
  nothing within 60 mm below the shoulder counts, where arm and trunk are one.
- A forearm held up before the trunk is turned forwards from the elbow instead, until the hand is 15 mm before
  the trunk there, and below its fullest part before that, because cloth hangs from it. In the graceful walk
  the hand was up to 61 mm inside the trunk and pushed the bodice in.
- No limb is swung out beyond 0.45 radians from hanging down: nothing is in its way there.
- The angle is the most needed within 0.25 s either side, then the mean over as long, so the arm does not
  jerk.

## The body as the simulation takes it

`motion::Stage` gives the solver the body frame by frame, in axes that slide over the floor with it along its
path, smoothed over 0.25 s. Air and damping then hold the cloth to the body and not to the room, and the
cloth's coordinates stay small however far it walks. What the cloth would feel of the axes' own gaining or
losing speed is added to gravity (`Stage::pull`), so the result is the same as in the room.

## A run

`motion::Run` takes a garment that is draped on the standing body through a stage, a frame at a time.

- The body's first frame is the pose and the place the garment was draped in.
- Tacks to the body go with the body. Pins to the room and frozen pieces are let go: on a body that walks away they
  would tear the garment off.
- A frame of 1/30 s takes the substeps of the project's quality, and at least 20: in fewer, cloth moves as if it were
  softer than its fabric and falls too slowly to follow the walker. At another frame rate their number changes with
  the frame's length, rounded up. Where the body moves fast near the cloth the solver takes more (ADR 0008).
- A frame that puts cloth more than 1 mm into the body is taken again from the frame before, with the body in
  four times smaller steps, and if that does not help, in sixteen times smaller ones. Cloth held between two folds of the body's own skin does not count.
- An imported body has no joints the program knows, so it cannot walk.
- The ten bundled walks are checked in full on the GPU solver (`tests/scenes/gpu_runway_test.cpp`). On the CPU
  solver one takes hours, so there only the first 1.5 s are checked.

### Kept frames (`.fucache`)

The frames of a run are kept beside the project, in a file with its name and the ending `.fucache` (D13). It can be
deleted at any time; the walk is then simulated again. A project saved under another name takes a copy along. Where the
project's folder is only for reading, kept frames can be watched and new ones last until the program closes. It is read only by the same build of the program on the same
kind of machine: numbers lie in it as they do in memory, little-endian.

| Bytes | What |
|---|---|
| 8 | `FUCACHE1` |
| 8 | the garment: a hash of the mesh's triangles and pattern points |
| 8 | the movement: a hash of the `motion` and `body` parts of the project and the recordings |
| 8 | made from: a hash of everything in the project that changes the run, so not colours or backgrounds |
| 6 × 4 | vertices, frames of the whole run, lead-in frames, frames a second, bytes of a solver state, frames kept so far |

Then groups of the same size: a solver's state, and the 15 frames that begin with the one it belongs to. A frame is
each vertex's x, y and z as 32-bit floats, in m, in the travelling axes.

- A file whose garment or movement is another's is not shown. One that only differs in what it was made from is
  shown as out of date.
- To simulate again from a frame, the run goes on from the last state kept at or before it and gives up what came
  after. With nothing changed it gives the same frames again, bit for bit on the CPU solver.
- A state belongs to the solver that made it. Going on with the other solver is refused.
- A run that was cut off is read up to its last whole frame.
