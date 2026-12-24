"""Bake the parametric avatar runtime file from CC0 MakeHuman assets (PRD D11, ADR 0006).

Dev-only tool. Fetches the MakeHuman base mesh, rig, skinning weights, macro targets,
measurement targets and T pose from the MPFB2 repository at a pinned commit, checks each file's
SHA256 against sources.json, and writes assets/avatar/body.fuavatar in the format documented in
docs/formats/avatar-runtime.md (version 2).

The parameterisation follows Anny (NAVER LABS, Apache-2.0): each phenotype is a value
interpolated linearly between anchors, and each macro target's coefficient is the product of the
interpolation coefficients of the phenotype variations named in its file name. Bone frames follow
Blender's published bone convention (+Y from head to tail, roll about it). This file is an
independent implementation; no Anny, MakeHuman, MPFB2 or Blender code is copied.

Usage (from the repository root, with the venv described in docs/formats/avatar-runtime.md):
    tools/bake_avatar/.venv/Scripts/python -I tools/bake_avatar/bake_avatar.py
"""

import argparse
import gzip
import hashlib
import json
import struct
import sys
import urllib.request
from pathlib import Path

import numpy as np

REPO_ROOT = Path(__file__).resolve().parents[2]
SOURCE_COMMIT = "3dd4b202ab5c2f1ac47e391d89302e0258ca3803"
SOURCE_BASE = (f"https://raw.githubusercontent.com/makehumancommunity/mpfb2/{SOURCE_COMMIT}"
               "/src/mpfb/data/")
# Every file the bake reads, with its SHA256 at SOURCE_COMMIT. All are MakeHuman assets released
# under CC0 1.0 (MPFB2 LICENSE.md section C and LICENSE.ASSETS.md).
SOURCES = json.loads(Path(__file__).with_name("sources.json").read_text(encoding="utf-8"))

MAGIC = b"FUAVATAR"
FORMAT_VERSION = 2
INFLUENCES = 4
DM_TO_MM = 100.0  # MakeHuman meshes and targets are in decimetres.
MAX_BASIS_ERROR_MM = 0.05  # ADR 0006 section 3
MAX_FILE_BYTES = 6 * 1024 * 1024
MIN_ARM_CLEARANCE_MM = 5.0  # relaxed pose: the arms stay this far from the body
ARM_JUNCTION_MM = 30.0  # arm vertices this close to the trunk at rest form the armpit

# Exposed macro phenotypes: variations in anchor order (evenly spaced on [0, 1]) and default.
MACROS = {
    "gender": (["female", "male"], 0.5),
    "age": (["young", "old"], 0.0),
    "muscle": (["minmuscle", "averagemuscle", "maxmuscle"], 0.5),
    "weight": (["minweight", "averageweight", "maxweight"], 0.5),
    "height": (["minheight", "maxheight"], 0.5),
}
# Phenotypes frozen for this bake, as in Spike C: equal race mix, proportions 0.5.
RACES = {"african": 1 / 3, "asian": 1 / 3, "caucasian": 1 / 3}
PROPORTIONS = {"idealproportions": 0.5, "uncommonproportions": 0.5}
MODIFIER_ANCHORS = (-1.0, 0.0, 1.0)  # decr target at -1, none at 0, incr target at +1

# Model axes: +Y up, +Z front, +X the body's left. Blender (and MPFB2's rig rolls) use +Z up and
# -Y front: blender = (x, -z, y). BLENDER_TO_MODEL maps Blender coordinates to model coordinates.
BLENDER_TO_MODEL = np.array([[1.0, 0.0, 0.0], [0.0, 0.0, 1.0], [0.0, -1.0, 0.0]])

# The relaxed pose, authored for this project: Euler XYZ angles in radians in each bone's rest
# frame (the T pose file's convention). It lowers the A-pose arms 26 degrees towards the sides
# and straightens the elbows 17 degrees; the Z rotation mirrors between left and right.
RELAXED = {
    "upperarm01.L": (0.0, 0.0, -0.45),
    "upperarm01.R": (0.0, 0.0, 0.45),
    "lowerarm01.L": (-0.3, 0.0, 0.0),
    "lowerarm01.R": (-0.3, 0.0, 0.0),
}


def fetch(cache):
    """Download every source file into `cache` (once) and check its SHA256."""
    for relative, expected in SOURCES.items():
        path = cache / relative
        if not path.is_file():
            path.parent.mkdir(parents=True, exist_ok=True)
            print(f"fetching {relative}")
            with urllib.request.urlopen(SOURCE_BASE + relative, timeout=60) as response:
                path.write_bytes(response.read())
        actual = hashlib.sha256(path.read_bytes()).hexdigest()
        if actual != expected:
            raise SystemExit(f"{path}: SHA256 {actual} does not match the pinned {expected}")


def read_obj(path):
    """All vertices (dm), the 'body' group's quads, and the vertex indices of each group."""
    vertices, body_faces, groups = [], [], {}
    group = None
    for line in path.read_text(encoding="utf-8").splitlines():
        parts = line.split()
        if not parts:
            continue
        if parts[0] == "v":
            vertices.append([float(x) for x in parts[1:4]])
        elif parts[0] == "g":
            group = parts[1]
        elif parts[0] == "f":
            face = [int(token.split("/")[0]) - 1 for token in parts[1:]]
            groups.setdefault(group, set()).update(face)
            if group == "body":
                body_faces.append(face)
    return np.array(vertices, dtype=np.float64), body_faces, groups


def read_target(path, vertex_count):
    delta = np.zeros((vertex_count, 3), dtype=np.float64)
    with gzip.open(path, "rt", encoding="utf-8") as stream:
        for line in stream:
            parts = line.split()
            if not parts or parts[0].startswith("#"):
                continue
            delta[int(parts[0])] = [float(x) for x in parts[1:4]]
    return delta


def regressor_row(end, groups, vertex_count):
    """Row averaging the vertices that define a bone end (MakeHuman's CUBE/MEAN/VERTEX)."""
    if end["strategy"] == "CUBE":
        ids = sorted(groups[end["cube_name"]])
    elif end["strategy"] == "MEAN":
        ids = end["vertex_indices"]
    elif end["strategy"] == "VERTEX":
        ids = [end["vertex_index"]]
    else:
        raise SystemExit(f"unknown bone-end strategy {end['strategy']}")
    row = np.zeros(vertex_count, dtype=np.float64)
    row[ids] = 1.0 / len(ids)
    return row


def skeleton(rig, groups, vertex_count):
    """Joint names in parent-first order, parent indices, rolls, and the head and tail
    regressors (joints x vertices)."""
    order, placed = [], set()
    pending = sorted(rig)
    while pending:
        ready = [n for n in pending if rig[n]["parent"] == "" or rig[n]["parent"] in placed]
        if not ready:
            raise SystemExit("rig has a cycle or a missing parent")
        for name in ready:
            order.append(name)
            placed.add(name)
        pending = [n for n in pending if n not in placed]
    index = {name: i for i, name in enumerate(order)}
    parents = [index[rig[n]["parent"]] if rig[n]["parent"] else -1 for n in order]
    rolls = np.array([float(rig[n]["roll"]) for n in order])
    heads = np.stack([regressor_row(rig[n]["head"], groups, vertex_count) for n in order])
    tails = np.stack([regressor_row(rig[n]["tail"], groups, vertex_count) for n in order])
    return order, parents, rolls, heads, tails


def skin(weights, joint_index, body_ids):
    """Top-INFLUENCES joints and normalised weights per body vertex."""
    remap = {old: new for new, old in enumerate(body_ids)}
    per_vertex = [[] for _ in body_ids]
    for bone, pairs in weights.items():
        for vertex, weight in pairs:
            if vertex in remap and weight > 0:
                per_vertex[remap[vertex]].append((weight, joint_index[bone]))
    joints = np.zeros((len(body_ids), INFLUENCES), dtype=np.uint16)
    values = np.zeros((len(body_ids), INFLUENCES), dtype=np.float32)
    for v, influences in enumerate(per_vertex):
        if not influences:
            raise SystemExit(f"body vertex {body_ids[v]} has no skinning weight")
        top = sorted(influences, reverse=True)[:INFLUENCES]
        total = sum(w for w, _ in top)
        for slot, (w, j) in enumerate(top):
            joints[v, slot] = j
            values[v, slot] = w / total
    return joints, values


def macro_terms():
    """(source file, frozen coefficient, factors) for every macro target used. A factor is
    (parameter index, anchor index); macros are the first parameters, in MACROS order."""
    names = list(MACROS)

    def factor(phenotype, variation):
        return (names.index(phenotype), MACROS[phenotype][0].index(variation))

    terms = []
    for gender in MACROS["gender"][0]:
        for age in MACROS["age"][0]:
            ga = (factor("gender", gender), factor("age", age))
            for race, share in RACES.items():
                terms.append((f"targets/macrodetails/{race}-{gender}-{age}.target.gz", share, ga))
            for muscle in MACROS["muscle"][0]:
                for weight in MACROS["weight"][0]:
                    gamw = ga + (factor("muscle", muscle), factor("weight", weight))
                    stem = f"{gender}-{age}-{muscle}-{weight}"
                    terms.append((f"targets/macrodetails/universal-{stem}.target.gz", 1.0, gamw))
                    for proportions, share in PROPORTIONS.items():
                        terms.append((f"targets/macrodetails/proportions/{stem}-{proportions}"
                                      ".target.gz", share, gamw))
                    for height in MACROS["height"][0]:
                        terms.append((f"targets/macrodetails/height/{stem}-{height}.target.gz",
                                      1.0, gamw + (factor("height", height),)))
    return terms


def modifier_files():
    """{stem: (decr file, incr file)} for MPFB2's measure-* target pairs, sorted by stem."""
    pairs = {}
    for relative in SOURCES:
        name = relative.rsplit("/", 1)[-1]
        if name.startswith("measure-") and name.endswith("-incr.target.gz"):
            stem = name[: -len("-incr.target.gz")]
            pairs[stem] = (relative.replace("-incr.target.gz", "-decr.target.gz"), relative)
    return dict(sorted(pairs.items()))


def svd_basis(vertex_part, joint_part):
    """Truncated SVD of the dense macro targets (rows; vertex deltas, then head and tail deltas,
    all mm), with the vertex part quantised to i16 as stored. Returns the smallest basis whose
    stored reconstruction is within MAX_BASIS_ERROR_MM of every vertex and every joint end of
    every target: coefficients (targets x B), vertex scales, quantised vertex deltas (B x 3V),
    joint deltas (B x 6J), and the worst vertex and joint errors reached."""
    full = np.hstack([vertex_part, joint_part])
    u, s, vt = np.linalg.svd(full, full_matrices=False)
    split = vertex_part.shape[1]
    for k in range(1, len(s) + 1):
        basis = s[:k, None] * vt[:k]
        coefficients = u[:, :k].copy()
        # Fix each vector's sign so that its largest component is positive (repeatable bytes).
        flip = np.sign(basis[np.arange(k), np.abs(basis).argmax(axis=1)])
        basis *= flip[:, None]
        coefficients *= flip[None, :]
        coefficients = coefficients.astype(np.float32).astype(np.float64)
        scales = np.maximum(np.abs(basis[:, :split]).max(axis=1), 1e-6) / 32767.0
        scales = scales.astype(np.float32).astype(np.float64)
        quantised = np.rint(basis[:, :split] / scales[:, None])
        joints = basis[:, split:].astype(np.float32).astype(np.float64)
        vertices = coefficients @ (quantised * scales[:, None])
        vertex_error = np.linalg.norm((vertices - vertex_part).reshape(len(full), -1, 3),
                                      axis=2).max()
        joint_error = np.linalg.norm((coefficients @ joints - joint_part).reshape(
            len(full), -1, 3), axis=2).max()
        if vertex_error <= MAX_BASIS_ERROR_MM and joint_error <= MAX_BASIS_ERROR_MM:
            return coefficients, scales, quantised.astype(np.int16), joints, vertex_error, \
                joint_error
    raise SystemExit("no basis reaches the reconstruction tolerance")


# --- Bone frames and posing (the same maths as fuail-core, for authoring and checks) -----------

def shortest_arc(to):
    """Rotation taking +Y onto the unit vector `to` about their common perpendicular."""
    x, y, z = to
    if y < -1.0 + 1e-6:
        return np.diag([-1.0, -1.0, 1.0])  # +Y onto -Y: half turn about Z
    axis = np.array([z, 0.0, -x])  # +Y cross `to`
    return axis_angle(axis, np.arccos(np.clip(y, -1.0, 1.0)))


def axis_angle(axis, angle):
    length = np.linalg.norm(axis)
    if length == 0.0:
        return np.eye(3)
    u = axis / length
    k = np.array([[0.0, -u[2], u[1]], [u[2], 0.0, -u[0]], [-u[1], u[0], 0.0]])
    return np.eye(3) + np.sin(angle) * k + (1.0 - np.cos(angle)) * (k @ k)


def bone_frames(heads, tails, rolls):
    """Rest frame per bone in model axes: columns are the bone's X, Y (head to tail), Z."""
    frames = []
    for head, tail, roll in zip(heads, tails, rolls):
        direction = BLENDER_TO_MODEL.T @ (tail - head)
        direction /= np.linalg.norm(direction)
        frame = shortest_arc(direction) @ axis_angle(np.array([0.0, 1.0, 0.0]), roll)
        frames.append(BLENDER_TO_MODEL @ frame)
    return np.array(frames)


def euler_xyz(angles):
    """Blender's XYZ Euler order: X first, then Y, then Z."""
    x, y, z = angles
    return (axis_angle(np.array([0.0, 0.0, 1.0]), z) @ axis_angle(np.array([0.0, 1.0, 0.0]), y)
            @ axis_angle(np.array([1.0, 0.0, 0.0]), x))


def quaternion(m):
    """Unit quaternion (w, x, y, z) of a rotation matrix, with w >= 0."""
    w = np.sqrt(max(0.0, 1.0 + m[0, 0] + m[1, 1] + m[2, 2])) / 2.0
    x = np.sqrt(max(0.0, 1.0 + m[0, 0] - m[1, 1] - m[2, 2])) / 2.0
    y = np.sqrt(max(0.0, 1.0 - m[0, 0] + m[1, 1] - m[2, 2])) / 2.0
    z = np.sqrt(max(0.0, 1.0 - m[0, 0] - m[1, 1] + m[2, 2])) / 2.0
    x = np.copysign(x, m[2, 1] - m[1, 2])
    y = np.copysign(y, m[0, 2] - m[2, 0])
    z = np.copysign(z, m[1, 0] - m[0, 1])
    q = np.array([w, x, y, z])
    return q / np.linalg.norm(q)


def pose(vertices, heads, frames, parents, skin_joints, skin_weights, rotations):
    """Posed vertices and joint heads; rotations[j] is in bone j's rest frame."""
    count = len(parents)
    world_rot = np.zeros((count, 3, 3))
    world_pos = np.zeros((count, 3))
    for j in range(count):
        local = frames[j] @ rotations[j]
        p = parents[j]
        if p < 0:
            world_rot[j], world_pos[j] = local, heads[j]
        else:
            # Parent's posed transform times the child's rest transform relative to the parent.
            to_parent = frames[p].T
            world_rot[j] = world_rot[p] @ to_parent @ local
            world_pos[j] = world_pos[p] + world_rot[p] @ to_parent @ (heads[j] - heads[p])
    skin_rot = world_rot @ frames.transpose(0, 2, 1)
    out = np.zeros_like(vertices)
    for k in range(skin_joints.shape[1]):
        j = skin_joints[:, k]
        moved = np.einsum("vab,vb->va", skin_rot[j], vertices - heads[j]) + world_pos[j]
        out += skin_weights[:, k, None] * moved
    return out, world_pos


# --- Landmarks ----------------------------------------------------------------------------------

class Body:
    """The default shape in mm with its skeleton and mesh, for the landmark rules."""

    def __init__(self, vertices, triangles, heads, names, parents, skin_joints):
        self.v = vertices
        self.heads = heads
        self.names = names
        self.index = {n: i for i, n in enumerate(names)}
        self.parents = parents
        self.dominant = np.array([names[j] for j in skin_joints[:, 0]])
        self.mid = np.abs(vertices[:, 0]) < 0.5  # on the plane of symmetry
        tri = np.asarray(triangles)
        face_normals = np.cross(vertices[tri[:, 1]] - vertices[tri[:, 0]],
                                vertices[tri[:, 2]] - vertices[tri[:, 0]])
        normals = np.zeros_like(vertices)
        for corner in range(3):
            np.add.at(normals, tri[:, corner], face_normals)
        self.normals = normals / np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), 1e-12)
        edges = np.concatenate([tri[:, [0, 1]], tri[:, [1, 2]], tri[:, [2, 0]]])
        self.edges = np.unique(np.sort(edges, axis=1), axis=0)

    def head(self, name):
        return self.heads[self.index[name]]

    def subtree(self, root):
        members = {self.index[root]}
        for j, p in enumerate(self.parents):
            if p in members:
                members.add(j)
        return {self.names[j] for j in members}

    def dominated_by(self, joint_names):
        return np.isin(self.dominant, sorted(joint_names))

    def pick(self, mask, score):
        """Index of the vertex in `mask` with the highest score (ties: lowest index)."""
        candidates = np.flatnonzero(mask)
        if len(candidates) == 0:
            raise SystemExit("landmark rule matched no vertex")
        return int(candidates[np.argmax(score[candidates])])

    def section(self, height, mask):
        """Points where mesh edges with both ends in `mask` cross the plane y = height."""
        a, b = self.v[self.edges[:, 0]], self.v[self.edges[:, 1]]
        crossing = ((a[:, 1] - height) * (b[:, 1] - height) < 0.0) & \
            mask[self.edges[:, 0]] & mask[self.edges[:, 1]]
        a, b = a[crossing], b[crossing]
        t = (height - a[:, 1]) / (b[:, 1] - a[:, 1])
        return a + t[:, None] * (b - a)

    def mirror(self, vertex):
        """The vertex at the mirror image (-x, y, z) of `vertex`."""
        target = self.v[vertex] * np.array([-1.0, 1.0, 1.0])
        distances = np.linalg.norm(self.v - target, axis=1)
        found = int(np.argmin(distances))
        if distances[found] > 0.1:
            raise SystemExit(f"vertex {vertex} has no mirror image")
        return found


SLICE_MM = 10.0  # half-thickness of the slabs the rules search (about half the mesh spacing)


def landmarks(body, female):
    """{name: vertex index} by the rules documented in docs/formats/avatar-runtime.md. Rules
    run on the default shape `body`, except the bust point, found on the `female` vertices."""
    v = body.v
    x, y, z = v[:, 0], v[:, 1], v[:, 2]
    left = x > 0.5
    front_mid = body.mid & (body.normals[:, 2] > 0.5)
    back_mid = body.mid & (body.normals[:, 2] < -0.5)
    arms = body.dominated_by(body.subtree("clavicle.L") | body.subtree("clavicle.R"))
    left_arm = left & body.dominated_by(body.subtree("clavicle.L"))
    left_leg = left & body.dominated_by(body.subtree("upperleg01.L"))
    marks = {}

    def level(mask, height):
        """The vertex of `mask` nearest to the plane y = height."""
        return body.pick(mask, -np.abs(y - height))

    def slab(origin, axis):
        """Vertices within SLICE_MM of the plane through `origin` normal to `axis`."""
        return np.abs((v - origin) @ (axis / np.linalg.norm(axis))) <= SLICE_MM

    # Head and neck.
    marks["crown"] = body.pick(body.mid, y)
    neck = body.head("neck01")
    marks["nape"] = level(back_mid, neck[1])
    marks["chin"] = body.pick(body.mid & body.dominated_by({"jaw"}), z - y)
    notch = (body.head("clavicle.L") + body.head("clavicle.R")) / 2.0
    marks["neck_front"] = body.pick(front_mid & (y < neck[1]),
                                    -np.linalg.norm(v - notch, axis=1))

    # Torso levels.
    shoulder = body.head("upperarm01.L")
    breast = body.dominated_by({"breast.L"})
    fold = y[breast].min()
    marks["bust_l"] = body.pick(left & ~arms & (y > fold) & (y < shoulder[1]), female[:, 2])
    marks["underbust_front"] = level(front_mid, fold)
    hip_joint = body.head("upperleg01.L")[1]
    heights = np.arange(np.ceil(hip_joint), np.floor(fold))
    widths = [np.abs(body.section(h, ~arms)[:, 0]).max() for h in heights]
    waist = heights[int(np.argmin(widths))]
    marks["waist_front"] = level(front_mid, waist)
    marks["waist_back"] = level(back_mid, waist)
    marks["crotch"] = body.pick(body.mid, -y)
    crotch = y[marks["crotch"]]
    fullest = y[body.pick(~arms & (y < waist) & (y > crotch), -z)]
    marks["hip_back"] = level(back_mid, fullest)
    marks["high_hip_front"] = level(front_mid, (waist + fullest) / 2.0)
    # Navel: the deepest dent of the front midline from 120 mm below the waist to 20 mm above.
    profile = np.flatnonzero(front_mid & (y > waist - 120.0) & (y < waist + 20.0))
    depth = np.full(len(v), -np.inf)
    for i in profile:
        gap = np.abs(y[profile] - y[i])
        ring = profile[(gap > 10.0) & (gap < 40.0)]
        if len(ring):
            depth[i] = z[ring].mean() - z[i]
    marks["navel"] = int(np.argmax(depth))

    # Shoulder and arm.
    above = left & (np.abs(x - shoulder[0]) <= SLICE_MM) & (np.abs(z - shoulder[2]) <= SLICE_MM) \
        & (y > shoulder[1])
    marks["acromion_l"] = body.pick(above, y)
    # Side neck point: the corner of the left outline in the coronal slab through the neck
    # joint, between the shoulder top and the neck: the outline vertex farthest from the chord
    # joining the outline's outermost point (shoulder end) and its highest point (40 mm above the
    # nape).
    outline = np.flatnonzero(left & slab(neck, np.array([0.0, 0.0, 1.0]))
                             & (y > y[marks["acromion_l"]]) & (y < y[marks["nape"]] + 40.0))
    end = outline[np.argmax(x[outline])]
    top = outline[np.argmax(y[outline])]
    chord = v[top, :2] - v[end, :2]
    offset = v[outline, :2] - v[end, :2]
    away = np.abs(chord[0] * offset[:, 1] - chord[1] * offset[:, 0]) / np.linalg.norm(chord)
    marks["neck_side_l"] = int(outline[np.argmax(away)])
    marks["armpit_l"] = body.pick(left & slab(shoulder, np.array([0.0, 0.0, 1.0]))
                                  & (y < shoulder[1] - 20.0) & (x < shoulder[0]), y)
    elbow = body.head("lowerarm01.L")
    marks["elbow_l"] = body.pick(left_arm & slab(elbow, elbow - shoulder), -z)
    marks["bicep_l"] = body.pick(left_arm & slab((shoulder + elbow) / 2.0, elbow - shoulder), z)
    wrist = body.head("wrist.L")
    forearm = (wrist - elbow) / np.linalg.norm(wrist - elbow)
    ulnar = body.head("finger5-1.L") - wrist
    ulnar -= (ulnar @ forearm) * forearm
    marks["wrist_l"] = body.pick(left_arm & slab(wrist, forearm), v @ ulnar)

    # Leg and foot.
    marks["thigh_l"] = body.pick(left_leg & slab(np.array([0.0, crotch - 30.0, 0.0]),
                                                 np.array([0.0, 1.0, 0.0])), x)
    knee = body.head("lowerleg01.L")
    marks["knee_l"] = body.pick(left_leg & slab(knee, np.array([0.0, 1.0, 0.0])), z)
    ankle = body.head("foot.L")
    shin = left_leg & (y < knee[1]) & (y > ankle[1] + 50.0)
    marks["calf_l"] = body.pick(shin, -z)
    marks["ankle_l"] = body.pick(left_leg & slab(ankle, np.array([0.0, 1.0, 0.0])), x)
    foot = left_leg & (y < ankle[1])
    marks["heel_l"] = body.pick(foot, -z)
    marks["sole_l"] = body.pick(foot, -y)

    for name in ("bust", "acromion", "neck_side", "armpit"):
        marks[f"{name}_r"] = body.mirror(marks[f"{name}_l"])
    return dict(sorted(marks.items()))


# --- Writing ------------------------------------------------------------------------------------

def pack_string(text):
    data = text.encode("utf-8")
    return struct.pack("<I", len(data)) + data


def pack_factors(factors):
    out = struct.pack("<I", len(factors))
    for parameter, anchor in factors:
        out += struct.pack("<2I", parameter, anchor)
    return out


def bake(cache):
    vertices, faces, groups = read_obj(cache / "3dobjs/base.obj")
    vertex_count = len(vertices)
    rig = json.loads((cache / "rigs/standard/rig.default.json").read_text(encoding="utf-8"))
    weights = json.loads((cache / "rigs/standard/weights.default.json").read_text(encoding="utf-8"))
    if weights.get("license") != "CC0":
        raise SystemExit("weights file does not declare CC0")
    t_pose = json.loads((cache / "poses/default_fk/t-pose.json").read_text(encoding="utf-8"))

    body_ids = sorted({i for face in faces for i in face})
    if len(body_ids) > 65535:
        raise SystemExit("vertex indices are stored as u16")
    remap = {old: new for new, old in enumerate(body_ids)}
    triangles = []
    for a, b, c, d in ([remap[i] for i in face] for face in faces):
        triangles += [(a, b, c), (a, c, d)]

    names, parents, rolls, head_rows, tail_rows = skeleton(rig, groups, vertex_count)
    joint_count = len(names)
    joint_index = {n: i for i, n in enumerate(names)}
    skin_joints, skin_weights = skin(weights["weights"], joint_index, body_ids)

    def mm(delta):
        """Body vertex deltas, head deltas and tail deltas of a full-mesh delta, in mm."""
        return (delta[body_ids] * DM_TO_MM, head_rows @ delta * DM_TO_MM,
                tail_rows @ delta * DM_TO_MM)

    # Macro targets: frozen terms summed per distinct set of exposed factors.
    merged = {}
    for relative, share, factors in macro_terms():
        merged[factors] = merged.get(factors, 0.0) + share * read_target(cache / relative,
                                                                         vertex_count)
    macro_factors = list(merged)
    parts = [mm(merged[f]) for f in macro_factors]
    vertex_part = np.stack([p[0].reshape(-1) for p in parts])
    joint_part = np.stack([np.concatenate([p[1].reshape(-1), p[2].reshape(-1)]) for p in parts])
    coefficients, scales, quantised, basis_joints, vertex_error, joint_error = svd_basis(
        vertex_part, joint_part)

    # Parameters: macros, then one per measure-* pair.
    modifiers = modifier_files()
    parameters = [(name, default, np.linspace(0.0, 1.0, len(variations)))
                  for name, (variations, default) in MACROS.items()]
    parameters += [(stem, 0.0, np.array(MODIFIER_ANCHORS)) for stem in modifiers]
    sparse = []
    for offset, (decr, incr) in enumerate(modifiers.values()):
        parameter = len(MACROS) + offset
        for anchor, relative in ((0, decr), (2, incr)):
            sparse.append(((parameter, anchor), mm(read_target(cache / relative, vertex_count))))

    # The default shape (mm), for the floor report, the landmarks and the pose checks.
    base = vertices[body_ids] * DM_TO_MM
    base_heads = head_rows @ vertices * DM_TO_MM
    base_tails = tail_rows @ vertices * DM_TO_MM
    def macro_shape(values):
        """Vertices, heads and tails (mm) for macro values; modifiers at 0."""
        vs, hs, ts = base.copy(), base_heads.copy(), base_tails.copy()
        for factors, (dv, dh, dt) in zip(macro_factors, parts):
            c = np.prod([np.interp(values[p], parameters[p][2],
                                   np.eye(len(parameters[p][2]))[a]) for p, a in factors])
            vs += c * dv
            hs += c * dh
            ts += c * dt
        return vs, hs, ts

    defaults = [p[1] for p in parameters]
    shape_v, shape_h, shape_t = macro_shape(defaults)
    frames = bone_frames(shape_h, shape_t, rolls)
    body = Body(shape_v, triangles, shape_h, names, parents, skin_joints)
    female = macro_shape([0.0] + defaults[1:])[0]
    marks = landmarks(body, female)

    # Poses: the T pose from MPFB2, and the relaxed pose authored above.
    poses = {"a": {}, "relaxed": RELAXED, "t": t_pose["bone_rotations"]}
    unknown = {n for p in poses.values() for n in p} - set(names)
    if unknown:
        raise SystemExit(f"pose names unknown joints: {sorted(unknown)}")
    pose_quaternions = {name: {joint_index[j]: quaternion(euler_xyz(angles))
                               for j, angles in rotations.items()}
                        for name, rotations in poses.items()}
    relaxed = np.repeat(np.eye(3)[None], joint_count, axis=0)
    for joint, angles in RELAXED.items():
        relaxed[joint_index[joint]] = euler_xyz(angles)
    clearance = arm_clearance(shape_v, shape_h, frames, parents, skin_joints, skin_weights,
                              relaxed, body)
    if clearance <= MIN_ARM_CLEARANCE_MM:
        raise SystemExit(f"relaxed pose: an arm comes within {clearance:.1f} mm of the body")

    out = bytearray()
    out += MAGIC
    out += struct.pack("<11I", FORMAT_VERSION, len(body_ids), len(triangles), joint_count,
                       INFLUENCES, len(parameters), len(scales), len(macro_factors), len(sparse),
                       len(marks), len(poses))
    for name, default, anchors in parameters:
        out += pack_string(name)
        out += struct.pack("<fI", default, len(anchors))
        out += np.asarray(anchors, dtype="<f4").tobytes()
    out += np.asarray(base, dtype="<f4").tobytes()
    out += np.asarray(triangles, dtype="<u2").tobytes()
    for j, name in enumerate(names):
        out += pack_string(name)
        out += struct.pack("<i7f", parents[j], *base_heads[j], *base_tails[j], rolls[j])
    out += skin_joints.astype("<u2").tobytes()
    out += skin_weights.astype("<f4").tobytes()
    for k, scale in enumerate(scales):
        out += struct.pack("<f", scale)
        out += quantised[k].astype("<i2").tobytes()
        out += basis_joints[k].astype("<f4").tobytes()
    for row, factors in enumerate(macro_factors):
        out += pack_factors(factors)
        out += coefficients[row].astype("<f4").tobytes()
    for factor, (dv, dh, dt) in sparse:
        out += pack_factors((factor,))
        moved = np.flatnonzero(np.abs(dv).max(axis=1) > 0.0)
        scale = np.float32(max(float(np.abs(dv).max()), 1e-6) / 32767.0)
        out += struct.pack("<I", len(moved))
        out += moved.astype("<u2").tobytes()
        out += struct.pack("<f", scale)
        out += np.rint(dv[moved] / scale).astype("<i2").tobytes()
        joints = np.flatnonzero(np.maximum(np.abs(dh).max(axis=1), np.abs(dt).max(axis=1)) > 0.0)
        out += struct.pack("<I", len(joints))
        for j in joints:
            out += struct.pack("<H6f", j, *dh[j], *dt[j])
    for name, vertex in marks.items():
        out += pack_string(name)
        out += struct.pack("<H", vertex)
    for name in sorted(poses):
        rotations = pose_quaternions[name]
        out += pack_string(name)
        out += struct.pack("<I", len(rotations))
        for j in sorted(rotations):
            out += struct.pack("<H4f", j, *rotations[j])

    report = {
        "vertices": len(body_ids), "triangles": len(triangles), "joints": joint_count,
        "parameters": len(parameters), "macro targets": len(macro_factors),
        "basis": len(scales), "basis vertex error mm": round(float(vertex_error), 4),
        "basis joint error mm": round(float(joint_error), 4), "sparse targets": len(sparse),
        "landmarks": len(marks), "poses": sorted(poses),
        "default lowest vertex y before flooring mm": round(float(shape_v[:, 1].min()), 3),
        "relaxed arm clearance mm": round(float(clearance), 1),
    }
    return bytes(out), report


def nearest(points, others):
    """Distance from each of `points` to the nearest of `others`."""
    out = np.empty(len(points))
    for start in range(0, len(points), 256):
        chunk = points[start:start + 256]
        out[start:start + 256] = np.linalg.norm(chunk[:, None, :] - others[None, :, :],
                                                axis=2).min(axis=1)
    return out


def arm_clearance(vertices, heads, frames, parents, skin_joints, skin_weights, rotations, body):
    """Smallest distance (mm), in the pose `rotations` (matrices), from an arm vertex to the trunk
    or legs. Arm vertices are those weighted mostly to upperarm02 or below that lie more than
    ARM_JUNCTION_MM from the trunk in the rest pose; this leaves out the armpit, where arm and
    trunk are one surface."""
    posed, _ = pose(vertices, heads, frames, parents, skin_joints, skin_weights, rotations)
    arm = body.dominated_by(body.subtree("upperarm02.L") | body.subtree("upperarm02.R"))
    trunk = body.dominated_by(set(body.names) - body.subtree("clavicle.L")
                              - body.subtree("clavicle.R") - body.subtree("neck01"))
    arm_ids = np.flatnonzero(arm)
    free = arm_ids[nearest(vertices[arm_ids], vertices[trunk]) > ARM_JUNCTION_MM]
    return float(nearest(posed[free], posed[trunk]).min())


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cache", type=Path, default=REPO_ROOT / ".scratch" / "bake_avatar",
                        help="download cache for the source files")
    parser.add_argument("--out", type=Path,
                        default=REPO_ROOT / "assets" / "avatar" / "body.fuavatar")
    args = parser.parse_args(argv)
    fetch(args.cache)
    data, report = bake(args.cache)
    if len(data) >= MAX_FILE_BYTES:
        raise SystemExit(f"runtime file is {len(data)} bytes, over the 6 MiB budget")
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(data)
    for key, value in report.items():
        print(f"{key}: {value}")
    print(f"{args.out}: {len(data)} bytes, sha256 {hashlib.sha256(data).hexdigest()}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
