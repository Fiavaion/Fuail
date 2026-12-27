"""Makes the Mixamo-named recording and every recording's expected joint positions, in Blender:

    blender -b --factory-startup -P tests/corpus/motion/make_motion.py

The two .bvh files are cut from their sources (README.md) and are not made here.
"""
import json
from pathlib import Path

import bpy

HERE = Path(__file__).parent
SHOWN = (0, 37, 150, 239)  # frames whose positions are written down
FIRST = 1  # Blender's number for a recording's first frame

MIXAMO = {
    "Hips": "Hips", "Chest": "Spine", "Chest2": "Spine1", "Chest4": "Spine2", "Neck": "Neck", "Head": "Head",
    "LeftCollar": "LeftShoulder", "LeftShoulder": "LeftArm", "LeftElbow": "LeftForeArm", "LeftWrist": "LeftHand",
    "LeftHip": "LeftUpLeg", "LeftKnee": "LeftLeg", "LeftAnkle": "LeftFoot", "LeftToe": "LeftToeBase",
    "Chest3": "Chest3",
}
MIXAMO |= {k.replace("Left", "Right"): v.replace("Left", "Right") for k, v in MIXAMO.items() if "Left" in k}


def load(name):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_anim.bvh(filepath=str(HERE / name), global_scale=1.0, frame_start=FIRST, use_fps_scale=False)
    return bpy.context.object


def positions(rig, to_file):
    out = {}
    for frame in SHOWN:
        bpy.context.scene.frame_set(FIRST + frame)
        out[frame] = {b.name: [round(c, 5) for c in to_file(rig.matrix_world @ b.head)] for b in rig.pose.bones}
    return out


def write(name, source, joints):
    text = json.dumps({"source": source, "joints": joints}, indent=None, separators=(",", ":"))
    (HERE / name).with_suffix(".expect.json").write_text(text.replace('},"', '},\n"') + "\n", newline="\n")


def bvh_axes(v):  # what the importer turned to Z up, back to the file's Y up
    return v.x, v.z, -v.y


for bvh in ("100style_neutral.bvh", "cmu_07_01.bvh"):
    write(bvh, "Blender's BVH importer", positions(load(bvh), bvh_axes))

rig = load("100style_neutral.bvh")
for bone in rig.data.bones:
    bone.name = "mixamorig:" + MIXAMO[bone.name]
rig.scale = (0.01, 0.01, 0.01)  # centimetres to Blender's metres
scene = bpy.context.scene
scene.render.fps = 60
scene.frame_start, scene.frame_end = FIRST, FIRST + 239
# Blender's metres and Z up become FBX's centimetres and Y up.
write("mixamo_names.fbx", "Blender's own scene, before export",
      positions(rig, lambda v: (100 * v.x, 100 * v.z, -100 * v.y)))
bpy.ops.export_scene.fbx(filepath=str(HERE / "mixamo_names.fbx"), object_types={"ARMATURE"}, add_leaf_bones=False,
                         bake_anim_use_all_actions=False, bake_anim_use_nla_strips=False,
                         bake_anim_simplify_factor=0.0)
