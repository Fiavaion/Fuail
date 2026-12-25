# Movement: files, bone mappings, and how a body follows them

Covers FR-MOT-01 and FR-MOT-02. Code: `fuail-core/src/motion/`, `fuail-core/src/io/bvh.cpp`,
`fuail-core/src/io/fbx_motion.cpp`.

## What is read

| Format | Taken | Left |
|---|---|---|
| BVH | The first tree of joints and all its frames. Any channel order; position channels on any joint | Files with more than one figure are refused |
| FBX | Every bone and what it hangs from; the first animation, sampled at the file's own frame rate. The rest pose is the skin's bind pose where the file has one | Meshes, other animations, scaling of bones other than its effect on where the next bone is |

The unit and the axes of a file are not needed: up is the axis that best follows hips to shoulders in the
rest pose, left the one from the right hip to the left, and sizes are taken in proportion to the legs.

A recording may have up to 1,000 bones and 50 million poses (bones times frames).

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
  that no joint moves faster than 1.2 m/s against the origin.
