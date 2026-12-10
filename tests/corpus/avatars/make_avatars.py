"""Make the imported-avatar test corpus (FR-AVA-07) in Blender.

Run from this folder's parent repository with Blender 5.1:

    blender -b --factory-startup -P tests/corpus/avatars/make_avatars.py

Writes, next to this script, two low-poly figures, each as OBJ, glTF (.gltf with its .bin), GLB
and FBX:

- static: a figure of seven closed parts (torso, head, arms, legs, a hat brim), each a separate
  object with its own location, rotation and scale left unapplied, so a reader must merge every
  mesh and apply every node transform.
- skinned: one closed mesh bound to an armature (spine and two arm bones) and then posed: arms
  raised 60 degrees and the spine bent 15 degrees. glTF and FBX carry the skeleton in that pose;
  skinned.obj is the bind pose and skinned_posed.obj the posed mesh, so a reader that applies the
  pose instead of the bind pose is caught.

Metres, +Y up, +Z the figure's front in every file. Everything is triangulated before export, and
no normals, texture coordinates or materials are written, so every format of a figure holds the
same vertices and triangles. OBJ and FBX exports use bare file names from this folder, so no
machine path is written into a file.
"""

import math
import os

import bmesh
import bpy

HERE = os.path.dirname(os.path.abspath(__file__))


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.scene.unit_settings.system = "METRIC"
    bpy.context.scene.unit_settings.scale_length = 1.0


def triangulate(obj):
    mesh = obj.data
    bm = bmesh.new()
    bm.from_mesh(mesh)
    bmesh.ops.triangulate(bm, faces=bm.faces[:])
    bm.to_mesh(mesh)
    bm.free()


def part(kind, name, location, rotation_deg=(0, 0, 0), scale=(1, 1, 1), **size):
    rotation = tuple(math.radians(a) for a in rotation_deg)
    if kind == "cube":
        bpy.ops.mesh.primitive_cube_add(size=1.0, location=location, rotation=rotation, scale=scale)
    elif kind == "cylinder":
        bpy.ops.mesh.primitive_cylinder_add(vertices=8, radius=size["radius"], depth=size["depth"],
                                            end_fill_type="NGON", location=location,
                                            rotation=rotation, scale=scale)
    else:
        bpy.ops.mesh.primitive_uv_sphere_add(segments=10, ring_count=6, radius=size["radius"],
                                             location=location, rotation=rotation, scale=scale)
    obj = bpy.context.active_object
    obj.name = name
    triangulate(obj)
    return obj


# Blender is +Z up with the figure facing -Y; the exporters below write +Y up with it facing +Z.
def figure_parts():
    return [
        part("cube", "torso", (0, 0, 1.25), (0, 0, 0), (0.36, 0.22, 0.6)),
        part("sphere", "head", (0, 0, 1.72), (0, 0, 20), (1, 1, 1.15), radius=0.11),
        part("cylinder", "leg_l", (0.1, 0, 0.475), (0, 4, 0), radius=0.07, depth=0.95),
        part("cylinder", "leg_r", (-0.1, 0, 0.475), (0, -4, 0), radius=0.07, depth=0.95),
        part("cylinder", "arm_l", (0.45, 0, 1.45), (0, 90, 0), radius=0.05, depth=0.6),
        part("cylinder", "arm_r", (-0.45, 0, 1.45), (0, 90, 0), radius=0.05, depth=0.6),
    ]


def export_all(stem, posed_obj=None):
    os.chdir(HERE)
    bpy.ops.wm.obj_export(filepath=stem + ".obj", forward_axis="NEGATIVE_Z", up_axis="Y",
                          global_scale=1.0, apply_modifiers=True, export_selected_objects=False,
                          export_uv=False, export_normals=False, export_materials=False,
                          export_triangulated_mesh=True)
    gltf = dict(export_yup=True, export_apply=True, export_normals=False, export_texcoords=False,
                export_materials="NONE", export_skins=True, export_animations=False,
                export_morph=False, export_rest_position_armature=False, export_def_bones=False)
    # The glTF exporter needs a full path to put the .bin beside the .gltf; it writes only the
    # bare file name into the file.
    path = os.path.join(HERE, stem)
    bpy.ops.export_scene.gltf(filepath=path + ".glb", export_format="GLB", **gltf)
    bpy.ops.export_scene.gltf(filepath=path + ".gltf", export_format="GLTF_SEPARATE", **gltf)
    bpy.ops.export_scene.fbx(filepath=stem + ".fbx", use_selection=False, apply_unit_scale=True,
                             apply_scale_options="FBX_SCALE_NONE", global_scale=1.0,
                             axis_forward="-Z", axis_up="Y", use_mesh_modifiers=True,
                             mesh_smooth_type="OFF", add_leaf_bones=False, bake_anim=False,
                             use_armature_deform_only=True, embed_textures=False)


def make_static():
    reset()
    parts = figure_parts()
    # A seventh part, scaled and turned about every axis: a hat brim.
    parts.append(part("cylinder", "brim", (0, 0, 1.84), (8, -5, 30), (1.6, 1.6, 0.15),
                      radius=0.1, depth=0.1))
    export_all("static")


def make_skinned():
    reset()
    parts = figure_parts()
    bpy.ops.object.select_all(action="DESELECT")
    for p in parts:
        p.select_set(True)
    bpy.context.view_layer.objects.active = parts[0]
    bpy.ops.object.join()
    body = bpy.context.active_object
    body.name = "body"
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)

    bpy.ops.object.armature_add(enter_editmode=True, location=(0, 0, 0))
    rig = bpy.context.active_object
    rig.name = "rig"
    bones = rig.data.edit_bones
    spine = bones[0]
    spine.name = "spine"
    spine.head, spine.tail = (0, 0, 0.95), (0, 0, 1.5)
    for side, sign in (("l", 1), ("r", -1)):
        arm = bones.new("arm_" + side)
        arm.head, arm.tail = (sign * 0.18, 0, 1.45), (sign * 0.75, 0, 1.45)
        arm.parent = spine
    bpy.ops.object.mode_set(mode="OBJECT")

    groups = {name: body.vertex_groups.new(name=name) for name in ("spine", "arm_l", "arm_r")}
    for v in body.data.vertices:
        x = v.co.x
        name = "arm_l" if x > 0.19 else "arm_r" if x < -0.19 else "spine"
        groups[name].add([v.index], 1.0, "REPLACE")
    body.parent = rig
    modifier = body.modifiers.new("rig", "ARMATURE")
    modifier.object = rig

    pose = rig.pose.bones
    for name, angle in (("arm_l", 60), ("arm_r", -60)):
        pose[name].rotation_mode = "XYZ"
        pose[name].rotation_euler = (0, 0, math.radians(angle))
    pose["spine"].rotation_mode = "XYZ"
    pose["spine"].rotation_euler = (math.radians(15), 0, 0)
    bpy.context.view_layer.update()

    export_all("skinned")
    # skinned.obj above is posed (OBJ export applies the armature); keep it as the posed
    # reference and write the bind pose as skinned.obj.
    os.replace(os.path.join(HERE, "skinned.obj"), os.path.join(HERE, "skinned_posed.obj"))
    rig.data.pose_position = "REST"
    bpy.context.view_layer.update()
    bpy.ops.wm.obj_export(filepath="skinned.obj", forward_axis="NEGATIVE_Z", up_axis="Y",
                          global_scale=1.0, apply_modifiers=True, export_selected_objects=False,
                          export_uv=False, export_normals=False, export_materials=False,
                          export_triangulated_mesh=True)


make_static()
make_skinned()
