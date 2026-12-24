# Imported-avatar corpus

Small test avatars for the OBJ, glTF and FBX body readers (FR-AVA-07, M3 criterion C7). They were
made for this project in Blender by `make_avatars.py`, which regenerates them all:

```
blender -b --factory-startup -P tests/corpus/avatars/make_avatars.py
```

These files are released under CC0 1.0 (public domain dedication).

| File | What it is |
|---|---|
| `static.obj`, `.gltf` (+ `static.bin`), `.glb`, `.fbx` | A low-poly figure of seven closed parts, each its own object with its transform unapplied |
| `skinned.gltf` (+ `skinned.bin`), `.glb`, `.fbx` | The same figure as one mesh bound to an armature that is posed: arms raised 60°, spine bent 15° |
| `skinned.obj` | The skinned figure in its bind pose, the reference the skinned files must match |
| `skinned_posed.obj` | The skinned figure as posed, to show the pose moves it well away from the bind pose |

Every file is in metres with +Y up and the figure facing +Z, triangulated, without normals,
texture coordinates or materials. `tests/unit/avatar_import_test.cpp` reads them.
