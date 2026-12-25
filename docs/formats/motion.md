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
