# Motion corpus

Recordings that the BVH and FBX readers and the body's movement are tested with (FR-MOT-01, FR-MOT-02, M6
criteria C1 to C3), in `tests/unit/motion_test.cpp`.

| File | What it is | Source and licence |
|---|---|---|
| `100style_neutral.bvh` | 4 s of a neutral walk (`Neutral_FW.bvh`, frames 601 to 840), otherwise as published | The 100STYLE Dataset, Ian Mason, <https://doi.org/10.5281/zenodo.8127870>, CC BY 4.0 |
| `cmu_07_01.bvh` | A walk, whole | CMU Graphics Lab Motion Capture Database, <http://mocap.cs.cmu.edu>, "free for all uses"; BVH conversion by B. Hahne (cgspeed). The data was obtained from mocap.cs.cmu.edu; the database was created with funding from NSF EIA-0196217 |
| `mixamo_names.fbx` | The first recording again with Mixamo's bone names, written as FBX by Blender. No Mixamo data | As `100style_neutral.bvh` |

Each `.expect.json` holds where Blender puts every joint in four of the frames, in the file's own unit and
axes. `make_motion.py` makes these and the FBX file.
