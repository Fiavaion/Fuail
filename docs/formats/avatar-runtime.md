# Avatar runtime file (`.fuavatar`), format version 1

The parametric body that `fuail-core` evaluates at runtime (PRD D11, FR-AVA-01). It is baked
offline by `tools/bake_avatar/bake_avatar.py` from CC0 MakeHuman assets and read by
`fuail::avatar::BodyModel` (`fuail-core/include/fuail/core/avatar.hpp`). Status: M0 spike format;
M3 decides what it grows into (see `docs/spikes/spike-c-avatar.md`).

## Conventions

- Binary, little-endian, no padding. `u16`/`u32`/`i32` integers, `f32` IEEE floats, `i16`
  signed integers.
- Lengths in **millimetres** (D10). The loader converts to metres; nothing in the core sees mm.
- Model axes: +Y up, +Z the body's front, +X the body's left. Origin as in the MakeHuman base mesh
  (roughly the crotch); the soles are not at Y = 0.
- `string` = `u32` byte length (at most 256) followed by UTF-8 bytes, no terminator.

## Layout

| Field | Type | Notes |
|---|---|---|
| magic | 8 bytes | `FUAVATAR` |
| version | u32 | 1 |
| V | u32 | vertex count |
| T | u32 | triangle count |
| J | u32 | joint count (at most 65535) |
| K | u32 | skinning influences per vertex (1 to 8) |
| P | u32 | parameter count |
| N | u32 | shape target count |
| parameters | P × { string name, f32 default, u32 A, f32 anchors[A] } | anchors strictly increasing |
| base vertices | f32[V × 3] | mm |
| triangles | u32[T × 3] | indices into the vertices; counter-clockwise seen from outside |
| joints | J × { string name, i32 parent, f32 rest[3] } | parent < own index, -1 for the root; rest = joint centre of the base mesh, mm |
| skin joints | u16[V × K] | joint index per influence, strongest first |
| skin weights | f32[V × K] | per vertex: each in [0, 1], summing to 1 |
| targets | N × target | see below |

Each target:

| Field | Type | Notes |
|---|---|---|
| F | u32 | factor count (at most P) |
| factors | F × { u32 parameter, u32 anchor } | |
| scale | f32 | mm per unit of `deltas` |
| deltas | i16[V × 3] | vertex offsets, `delta_mm = value × scale` |
| joint deltas | f32[J × 3] | joint centre offsets, mm |

The file ends after the last target; trailing bytes are an error.

## Evaluation

For parameter values `x[p]` (clamped to each parameter's anchor range), the interpolation
coefficient of anchor `a` of parameter `p` is the usual piecewise-linear "hat" weight: if
`x[p]` lies between anchors `a_i` and `a_i+1`, anchor `i` gets `1 - t` and anchor `i+1` gets `t`
with `t = (x - a_i) / (a_i+1 - a_i)`; every other anchor gets 0. A target's coefficient is the
product of the coefficients of its factors. Then

    vertices = base + Σ_targets coefficient × deltas × scale
    joints   = rest + Σ_targets coefficient × joint deltas

This is Anny's phenotype scheme (NAVER LABS, Apache-2.0), implemented independently.

**Pose** (linear blend skinning): one rotation `R_j` per joint, relative to the rest pose. Rest
frames are aligned with the model axes, so `G_j = G_parent · R_j` and the posed joint centre is
`c_j = c_parent + G_parent · (joint_j - joint_parent)` (the root keeps its rest centre). A vertex
`v` moves to `Σ_k w_k (c_j + G_j (v - joint_j))` over its influences.

## Contents of `assets/avatar/body.fuavatar` (bake of 2026-12-06)

- 13,380 vertices and 26,756 triangles: the `body` group of MakeHuman's `hm08` base mesh, quads
  split into two triangles each. Helper geometry (eyes, teeth, tongue, eyelashes, hair, tights,
  skirt, joint cubes) is dropped.
- 163 joints: MPFB2's `rig.default.json`. Joint centres are the means of the vertices the rig
  names (its CUBE, MEAN and VERTEX strategies), so they follow the shape.
- K = 4: the four strongest weights of MPFB2's `weights.default.json` (the original MakeHuman
  weights), renormalised.
- Parameters, all defaulting to 0.5: `gender` (anchors 0, 1: female, male), `weight`
  (0, 0.5, 1: min, average, max) and `height` (0, 1: min, max).
- 20 targets. Frozen at bake time with Anny's defaults: age `young`, muscle `average`, race
  1/3 each of `african`, `asian`, `caucasian`, proportions 0.5 (`ideal` and `uncommon` each
  0.5). Frozen terms are multiplied in and targets with the same exposed factors are summed:
  2 race sums (gender), 6 universal + proportions sums (gender × weight), 12 height targets
  (gender × weight × height).
- 2,453,005 bytes; SHA256 `3347d04cd49de1e6a3d80bca0e5c1a55721b06e0f9dc47332bc34ed98f23f1dc`.
  The bake is deterministic: re-running it gives the same bytes.

## Regenerating

From the repository root, with Python 3.11 or later (Windows paths shown; on macOS use
`.venv/bin/python`):

    python -m venv tools/bake_avatar/.venv
    tools/bake_avatar/.venv/Scripts/python -m pip install -r tools/bake_avatar/requirements.txt
    tools/bake_avatar/.venv/Scripts/python -I tools/bake_avatar/bake_avatar.py

The tool downloads each source file from MPFB2 at commit
`3dd4b202ab5c2f1ac47e391d89302e0258ca3803` into `.scratch/bake_avatar/` (gitignored), refuses
any file whose SHA256 differs from the pinned value, and writes `assets/avatar/body.fuavatar`.

To look at the result, build `fuail-avatar-dump` (with the tests), write OBJs and render them:

    build/<dir>/tests/tools/Release/fuail-avatar-dump assets/avatar/body.fuavatar .scratch/avatar
    tools/bake_avatar/.venv/Scripts/python -I tools/bake_avatar/preview_obj.py .scratch/avatar .scratch/avatar/*.obj

## Versioning

Any change to the layout or the meaning of a field increments `version`. The loader accepts
only the version it was written for and reports any other as unsupported.
