"""Bake the parametric avatar runtime file from CC0 MakeHuman assets (PRD D11, FR-AVA-01).

Dev-only tool. Fetches the MakeHuman base mesh, rig, skinning weights and macro targets from
the MPFB2 repository at a pinned commit, checks each file's SHA256, and writes
assets/avatar/body.fuavatar in the format documented in docs/formats/avatar-runtime.md.

The parameterisation follows Anny (NAVER LABS, Apache-2.0): each phenotype is a value in [0, 1]
interpolated linearly between anchors, and each macro target's coefficient is the product of the
interpolation coefficients of the phenotype variations named in its file name. This file is an
independent implementation of that scheme; no Anny or MakeHuman code is copied.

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
SOURCE_REPO = "https://github.com/makehumancommunity/mpfb2"
SOURCE_COMMIT = "3dd4b202ab5c2f1ac47e391d89302e0258ca3803"
SOURCE_BASE = (f"https://raw.githubusercontent.com/makehumancommunity/mpfb2/{SOURCE_COMMIT}"
               "/src/mpfb/data/")

# Every file the bake reads, with its SHA256 at SOURCE_COMMIT. All are MakeHuman assets released
# under CC0 1.0 (MPFB2 LICENSE.md section C and LICENSE.ASSETS.md).
SOURCES = {
    "3dobjs/base.obj": "8e761e6624b8f54536409135d1636da63b32486a90d4897f84e121d144f6fb4c",
    "rigs/standard/rig.default.json":
        "8b949de35c2dd70dbb5094e57a8586c3b9a9f650775a293212581a8f67be6797",
    "rigs/standard/weights.default.json":
        "154b866774a8c2b055a8e86419f22a87b76c60440fdcb70bcb78345f00924e89",
    "targets/macrodetails/african-female-young.target.gz":
        "1147ae55ecb0f66bade3f45176b3af187e265878322db172ad1090e9f3108e84",
    "targets/macrodetails/asian-female-young.target.gz":
        "ee17da733288434e5b6fa120497f1fa6e72bf7faad5d694b0431d7275139170d",
    "targets/macrodetails/caucasian-female-young.target.gz":
        "e9d6212373ac5f1e2c596fa145e363385f4d169c3c6c88ede3bab93b681af041",
    "targets/macrodetails/universal-female-young-averagemuscle-minweight.target.gz":
        "5c65527e5d6e83b98ffa3da5bd61372eff70f89e95585bdacd0e3f70e48062aa",
    "targets/macrodetails/height/female-young-averagemuscle-minweight-minheight.target.gz":
        "3962aa0cabfa8eddd9df0208110a206c91741e8a7409c6bd622c7064f720e497",
    "targets/macrodetails/height/female-young-averagemuscle-minweight-maxheight.target.gz":
        "612c1a87fde1eceb4a7b184409d743315ee94a7f3bbb7b6e9a16c8aa0ee0cf04",
    "targets/macrodetails/proportions/female-young-averagemuscle-minweight-idealproportions"
    ".target.gz": "0dd3299209678093e170ffa42f201712c1272b0e935f23091354d5c7e71beff8",
    "targets/macrodetails/proportions/female-young-averagemuscle-minweight-uncommonproportions"
    ".target.gz": "3649482fd28082d21c2ed461097064e28dbeaec1dec87559cf6c96065cb97cf3",
    "targets/macrodetails/universal-female-young-averagemuscle-averageweight.target.gz":
        "30046c85a461249824548d5319d74c16392842a1ee00ca9a4485ea3eeb06e2e8",
    "targets/macrodetails/height/female-young-averagemuscle-averageweight-minheight.target.gz":
        "74ac00a058c43d5779169897234ed90cf3570ece15b13f1497afee68527c2504",
    "targets/macrodetails/height/female-young-averagemuscle-averageweight-maxheight.target.gz":
        "fd692c1dc10a8b1d791436bb034e1f1cfcb18bee722e9f5df07656553dec4116",
    "targets/macrodetails/proportions/female-young-averagemuscle-averageweight-idealproportions"
    ".target.gz": "e23ce571fde4469264a520c5631f19b8a75f20a2bb0a56d315ca7fbeb683d19f",
    "targets/macrodetails/proportions/female-young-averagemuscle-averageweight"
    "-uncommonproportions.target.gz":
        "c16ee8d4ec37dec92bff01b2084f1733504dd07facd9765f4eaadf06bd0c5afa",
    "targets/macrodetails/universal-female-young-averagemuscle-maxweight.target.gz":
        "eaec00c7fe67738765170b94648e6cdf1078ff15a2c0f745645750eb6fef45bf",
    "targets/macrodetails/height/female-young-averagemuscle-maxweight-minheight.target.gz":
        "7e61a8da871702409753fba7844f121ae45dd61860eddafcb1622a49506dfba9",
    "targets/macrodetails/height/female-young-averagemuscle-maxweight-maxheight.target.gz":
        "e7044b94d96c72d0bc14246abb047390469d6dd9a5fc14dad2019eb0a148d4a2",
    "targets/macrodetails/proportions/female-young-averagemuscle-maxweight-idealproportions"
    ".target.gz": "0802fe0c7b2aa79b2091fcb734cda7d920e66f8d53599cad92ebcf6f51a0e998",
    "targets/macrodetails/proportions/female-young-averagemuscle-maxweight-uncommonproportions"
    ".target.gz": "7e863257f83f22e68a77c57021547d73931e2d04a09b6b6779e442a1d94366ce",
    "targets/macrodetails/african-male-young.target.gz":
        "05ed84d6df36e788cdfa8da0be15376850524b960cf2f17f3e592b9cf7d21c85",
    "targets/macrodetails/asian-male-young.target.gz":
        "0928ed8b9f08f60afb9884cf9e9f33a939ed3a85d7f136de9ccc88a76981d6d7",
    "targets/macrodetails/caucasian-male-young.target.gz":
        "ffe69537e53148edff2776204ba48cf3bf1f3cbc72966592c8a562ab80b07333",
    "targets/macrodetails/universal-male-young-averagemuscle-minweight.target.gz":
        "e4a993057e265088e082ee2aeccc860505e759b27251dc63a78314e1f8c78a16",
    "targets/macrodetails/height/male-young-averagemuscle-minweight-minheight.target.gz":
        "5b9079815ccf6cb15fecd3b2a1bd88a7853f62ae86afaa3fb84f8623ede33254",
    "targets/macrodetails/height/male-young-averagemuscle-minweight-maxheight.target.gz":
        "361f80104cf63d28c35465452b6bfca6ec9fe7888d7593a1b432ceb681c5dd99",
    "targets/macrodetails/proportions/male-young-averagemuscle-minweight-idealproportions"
    ".target.gz": "e6cdfe84dfa8599a9be59466833356b70fe994b494165fd74d92e0abe06c0351",
    "targets/macrodetails/proportions/male-young-averagemuscle-minweight-uncommonproportions"
    ".target.gz": "5847dee5dcda9217a50a2c65ae4cd1dcdcff993daf5f6d44c336f582cdc80b0e",
    "targets/macrodetails/universal-male-young-averagemuscle-averageweight.target.gz":
        "e814651195c53971503d9823d6841216718a561951ef064f81d132297f4fa494",
    "targets/macrodetails/height/male-young-averagemuscle-averageweight-minheight.target.gz":
        "8d62bfc00708e12589d4c59204cb75cd529c49f3c7c48930ce14361c1237c268",
    "targets/macrodetails/height/male-young-averagemuscle-averageweight-maxheight.target.gz":
        "d9cfea6360e29628fdcaeb1991ba1fb11f64e4ae5067cd7d0ebc494e393d83e5",
    "targets/macrodetails/proportions/male-young-averagemuscle-averageweight-idealproportions"
    ".target.gz": "b6cccc61b5f5af2e7c668b0a18013e5f3fa8ff082bf8513dcb9578c41275baeb",
    "targets/macrodetails/proportions/male-young-averagemuscle-averageweight"
    "-uncommonproportions.target.gz":
        "6c4671204cfab1432711b01a4b6e154b456446a247546fdde186e274ae5fc007",
    "targets/macrodetails/universal-male-young-averagemuscle-maxweight.target.gz":
        "13b79074ecf00a0d028495a51865ae9e86c06b5801b6a614257b455ffbec7d10",
    "targets/macrodetails/height/male-young-averagemuscle-maxweight-minheight.target.gz":
        "d242324b7d1fb938e7bfe2c628a33084dbc0183bca5bfa0a65a98a687391d6e0",
    "targets/macrodetails/height/male-young-averagemuscle-maxweight-maxheight.target.gz":
        "b606aefb157a0732da16ce7326f9c987ab0b2defbee113710ca3c0015015ee7e",
    "targets/macrodetails/proportions/male-young-averagemuscle-maxweight-idealproportions"
    ".target.gz": "89e85432718a5cb0b0d57ce0837eec05ebf114cc139f00da344ba1012e8d8ebe",
    "targets/macrodetails/proportions/male-young-averagemuscle-maxweight-uncommonproportions"
    ".target.gz": "d0ca10b4c277e7da1ddbe90c14f5ae2acff26d20406099093ba377bd1b47f0c4",
}

MAGIC = b"FUAVATAR"
FORMAT_VERSION = 1
INFLUENCES = 4
DM_TO_MM = 100.0  # MakeHuman meshes and targets are in decimetres.

# Phenotypes exposed at runtime, with their variations in anchor order (Anny's scheme: anchors
# evenly spaced on [0, 1]). gender 0 = female, 1 = male.
EXPOSED = {
    "gender": ["female", "male"],
    "weight": ["minweight", "averageweight", "maxweight"],
    "height": ["minheight", "maxheight"],
}
# Phenotypes frozen for this bake: variation -> coefficient (Anny's defaults: age young, muscle
# average, equal race mix, proportions 0.5 which weights ideal and uncommon equally).
FROZEN = {
    "young": 1.0,
    "averagemuscle": 1.0,
    "african": 1 / 3,
    "asian": 1 / 3,
    "caucasian": 1 / 3,
    "idealproportions": 0.5,
    "uncommonproportions": 0.5,
}
DEFAULT_VALUE = 0.5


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


def joint_regressor(rig, groups, vertex_count):
    """Joint names in parent-first order, parent indices, and a (joints x vertices) matrix whose
    rows average the vertices that define each joint's head (MakeHuman's CUBE/MEAN/VERTEX)."""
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
    regressor = np.zeros((len(order), vertex_count), dtype=np.float64)
    for row, name in enumerate(order):
        head = rig[name]["head"]
        if head["strategy"] == "CUBE":
            ids = sorted(groups[head["cube_name"]])
        elif head["strategy"] == "MEAN":
            ids = head["vertex_indices"]
        elif head["strategy"] == "VERTEX":
            ids = [head["vertex_index"]]
        else:
            raise SystemExit(f"{name}: unknown head strategy {head['strategy']}")
        regressor[row, ids] = 1.0 / len(ids)
    return order, parents, regressor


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


def target_terms():
    """(source file, coefficient after freezing, exposed factors) for every macro target used.

    A factor is (exposed phenotype index, anchor index)."""
    names = list(EXPOSED)
    terms = []
    for gender in EXPOSED["gender"]:
        g = (names.index("gender"), EXPOSED["gender"].index(gender))
        for race in ("african", "asian", "caucasian"):
            terms.append((f"targets/macrodetails/{race}-{gender}-young.target.gz",
                          FROZEN[race], (g,)))
        for weight in EXPOSED["weight"]:
            w = (names.index("weight"), EXPOSED["weight"].index(weight))
            stem = f"{gender}-young-averagemuscle-{weight}"
            terms.append((f"targets/macrodetails/universal-{stem}.target.gz", 1.0, (g, w)))
            for proportions in ("idealproportions", "uncommonproportions"):
                terms.append((f"targets/macrodetails/proportions/{stem}-{proportions}.target.gz",
                              FROZEN[proportions], (g, w)))
            for height in EXPOSED["height"]:
                h = (names.index("height"), EXPOSED["height"].index(height))
                terms.append((f"targets/macrodetails/height/{stem}-{height}.target.gz", 1.0,
                              (g, w, h)))
    return terms


def bake(cache):
    vertices, faces, groups = read_obj(cache / "3dobjs/base.obj")
    rig = json.loads((cache / "rigs/standard/rig.default.json").read_text(encoding="utf-8"))
    weights = json.loads((cache / "rigs/standard/weights.default.json").read_text(encoding="utf-8"))
    if weights.get("license") != "CC0":
        raise SystemExit("weights file does not declare CC0")

    body_ids = sorted({i for face in faces for i in face})
    remap = {old: new for new, old in enumerate(body_ids)}
    triangles = []
    for a, b, c, d in ([remap[i] for i in face] for face in faces):
        triangles += [(a, b, c), (a, c, d)]

    order, parents, regressor = joint_regressor(rig, groups, len(vertices))
    skin_joints, skin_weights = skin(weights["weights"], {n: i for i, n in enumerate(order)},
                                     body_ids)

    # Sum the frozen terms into one delta per distinct set of exposed factors.
    merged = {}
    for relative, coefficient, factors in target_terms():
        delta = coefficient * read_target(cache / relative, len(vertices))
        merged[factors] = merged.get(factors, 0.0) + delta

    out = bytearray()
    out += MAGIC
    out += struct.pack("<7I", FORMAT_VERSION, len(body_ids), len(triangles), len(order),
                       INFLUENCES, len(EXPOSED), len(merged))
    for name, variations in EXPOSED.items():
        anchors = np.linspace(0.0, 1.0, len(variations))
        out += pack_string(name)
        out += struct.pack("<fI", DEFAULT_VALUE, len(anchors))
        out += np.asarray(anchors, dtype="<f4").tobytes()
    out += np.asarray(vertices[body_ids] * DM_TO_MM, dtype="<f4").tobytes()
    out += np.asarray(triangles, dtype="<u4").tobytes()
    rest = regressor @ vertices * DM_TO_MM
    for row, name in enumerate(order):
        out += pack_string(name)
        out += struct.pack("<i3f", parents[row], *rest[row])
    out += skin_joints.astype("<u2").tobytes()
    out += skin_weights.astype("<f4").tobytes()
    for factors, delta in merged.items():
        mm = delta[body_ids] * DM_TO_MM
        scale = max(float(np.abs(mm).max()), 1e-6) / 32767.0
        out += struct.pack("<I", len(factors))
        for parameter, anchor in factors:
            out += struct.pack("<2I", parameter, anchor)
        out += struct.pack("<f", scale)
        out += np.asarray(np.rint(mm / scale), dtype="<i2").tobytes()
        out += np.asarray(regressor @ delta * DM_TO_MM, dtype="<f4").tobytes()
    return bytes(out), len(body_ids), len(triangles), len(order), len(merged)


def pack_string(text):
    data = text.encode("utf-8")
    return struct.pack("<I", len(data)) + data


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cache", type=Path, default=REPO_ROOT / ".scratch" / "bake_avatar",
                        help="download cache for the source files")
    parser.add_argument("--out", type=Path,
                        default=REPO_ROOT / "assets" / "avatar" / "body.fuavatar")
    args = parser.parse_args(argv)
    fetch(args.cache)
    data, vertex_count, triangle_count, joint_count, target_count = bake(args.cache)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(data)
    print(f"{args.out}: {len(data)} bytes, {vertex_count} vertices, {triangle_count} triangles, "
          f"{joint_count} joints, {target_count} targets, "
          f"sha256 {hashlib.sha256(data).hexdigest()}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
