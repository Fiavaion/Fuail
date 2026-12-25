"""Trims, straightens and loops recorded walks into the clips that ship (FR-MOT-03, FR-MOT-08).

    python tools/bake_motion/bake_motion.py --source <folder of .bvh files> [--only <id>]

sources.json says which recordings to read, where they are from, and what to make of each. Writes assets/motion/<id>.bvh and
assets/motion/library.json. Development only: nothing here ships.

Three kinds of clip are made, all standing or starting at the origin, facing +Z, at 30 frames a second:

  walk   A few strides that repeat. A recorded walk wanders about the studio, so the path is taken out
         of it: what is left is the body against its own smoothed path, sent straight ahead at the
         speed it had. The strides are the ones whose ends match best, and what is left of the
         difference is spread over the whole clip, so that the last frame is the first one further on.
  stand  Standing, repeating in the same way, on the spot.
  turn   A half turn in the middle of a walk, turned by exactly 180 degrees. It does not repeat.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
from dataclasses import dataclass
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "assets" / "motion"
RATE = 30.0  # frames a second of what is written


# --- rotations as quaternions, w first, along the last axis ----------------------------------------


def q_mul(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    aw, ax, ay, az = np.moveaxis(a, -1, 0)
    bw, bx, by, bz = np.moveaxis(b, -1, 0)
    return np.stack(
        [
            aw * bw - ax * bx - ay * by - az * bz,
            aw * bx + ax * bw + ay * bz - az * by,
            aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw,
        ],
        -1,
    )


def q_inv(a: np.ndarray) -> np.ndarray:
    return a * np.array([1.0, -1.0, -1.0, -1.0])


def q_turn(q: np.ndarray, v: np.ndarray) -> np.ndarray:
    zero = np.zeros((*v.shape[:-1], 1))
    return q_mul(q_mul(q, np.concatenate([zero, v], -1)), q_inv(q))[..., 1:]


def q_about(axis: str, radians: np.ndarray) -> np.ndarray:
    radians = np.asarray(radians, float)
    out = np.zeros((*radians.shape, 4))
    out[..., 0] = np.cos(radians / 2)
    out[..., 1 + "XYZ".index(axis)] = np.sin(radians / 2)
    return out


def q_power(q: np.ndarray, power: np.ndarray) -> np.ndarray:
    """The shorter way round, `power` of the way."""
    q = np.where(q[..., :1] < 0, -q, q)
    length = np.linalg.norm(q[..., 1:], axis=-1, keepdims=True)
    angle = np.arctan2(length, q[..., :1]) * np.asarray(power, float)[..., None]
    axis = q[..., 1:] / np.maximum(length, 1e-12)
    return np.concatenate([np.cos(angle), axis * np.sin(angle)], -1)


def q_between(a: np.ndarray, b: np.ndarray, t: np.ndarray) -> np.ndarray:
    return q_mul(a, q_power(q_mul(q_inv(a), b), t))


# --- BVH -------------------------------------------------------------------------------------------


@dataclass
class Recording:
    """A tree of joints that each turn, the first of which also moves."""

    header: str  # the hierarchy, as in the file
    names: list[str]
    parents: list[int]
    offsets: np.ndarray  # joint, xyz
    order: str  # of the turns, for example "YXZ"
    rate: float
    root: np.ndarray  # frame, xyz: the first joint
    turns: np.ndarray  # frame, joint, wxyz: in the parent's axes

    def places(self) -> np.ndarray:
        """frame, joint, xyz"""
        frames = len(self.root)
        at = np.zeros((frames, len(self.names), 3))
        turn = np.zeros((frames, len(self.names), 4))
        for j, parent in enumerate(self.parents):
            if parent < 0:
                at[:, j], turn[:, j] = self.root, self.turns[:, j]
            else:
                at[:, j] = at[:, parent] + q_turn(
                    turn[:, parent], np.broadcast_to(self.offsets[j], (frames, 3))
                )
                turn[:, j] = q_mul(turn[:, parent], self.turns[:, j])
        return at


def read_bvh(path: Path) -> Recording:
    header, motion = path.read_text(encoding="utf-8").replace("\r", "").split("MOTION\n")
    names, parents, offsets, stack = [], [], [], []
    orders = set()
    words = iter(header.split())
    for word in words:
        if word in ("ROOT", "JOINT"):
            names.append(next(words))
            parents.append(next((s for s in reversed(stack) if s is not None), -1))
            pending = len(names) - 1
        elif word == "End":
            next(words)
            pending = None
        elif word == "{":
            stack.append(pending)
        elif word == "}":
            stack.pop()
        elif word == "OFFSET":
            offset = [float(next(words)) for _ in range(3)]
            if stack[-1] is not None:
                offsets.append(offset)
        elif word == "CHANNELS":
            channels = [next(words) for _ in range(int(next(words)))]
            expected = 6 if stack[-1] == 0 else 3
            if len(channels) != expected or channels[:-3] != [
                "Xposition",
                "Yposition",
                "Zposition",
            ][: expected - 3]:
                raise ValueError(f"{path.name}: only the first joint may move, X Y Z first")
            orders.add("".join(c[0] for c in channels[-3:]))
    if len(orders) != 1:
        raise ValueError(f"{path.name}: the joints turn in different orders")
    order = orders.pop()
    _, time, *rows = motion.strip().split("\n")
    data = np.array([row.split() for row in rows], float)
    angles = np.radians(data[:, 3:]).reshape(len(data), len(names), 3)
    turns = q_about(order[0], angles[..., 0])
    for k in (1, 2):
        turns = q_mul(turns, q_about(order[k], angles[..., k]))
    rate = 1.0 / float(time.split()[-1])
    return Recording(
        header, names, parents, np.array(offsets), order, rate, data[:, :3], turns
    )


def angles_of(turns: np.ndarray, order: str) -> np.ndarray:
    """Degrees about each axis in turn, for turns about first, then second, then third."""
    i, j, k = ("XYZ".index(c) for c in order)
    sign = 1.0 if (j - i) % 3 == 1 else -1.0
    axes = np.eye(3)
    columns = [q_turn(turns, np.broadcast_to(a, (*turns.shape[:-1], 3))) for a in axes]
    m = np.stack(columns, -1)  # m[..., row, column]
    middle = np.arcsin(np.clip(sign * m[..., i, k], -1.0, 1.0))
    first = np.arctan2(-sign * m[..., j, k], m[..., k, k])
    third = np.arctan2(-sign * m[..., i, j], m[..., i, i])
    return np.degrees(np.stack([first, middle, third], -1))


def write_bvh(path: Path, clip: Recording) -> None:
    angles = np.degrees(np.unwrap(np.radians(angles_of(clip.turns, clip.order)), axis=0))
    lines = [clip.header + "MOTION", f"Frames: {len(clip.root)}", f"Frame Time: {1 / clip.rate:.8f}"]
    for at, row in zip(clip.root, angles.reshape(len(angles), -1)):
        lines.append(" ".join([f"{v:.4f}" for v in at] + [f"{v:.3f}" for v in row]))
    path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


# --- the path taken out of a walk ------------------------------------------------------------------


def smoothed(values: np.ndarray, frames: float) -> np.ndarray:
    reach = int(3 * frames)
    kernel = np.exp(-0.5 * (np.arange(-reach, reach + 1) / frames) ** 2)
    kernel /= kernel.sum()
    padded = np.concatenate(
        [np.repeat(values[:1], reach, 0), values, np.repeat(values[-1:], reach, 0)]
    )
    return np.stack([np.convolve(c, kernel, "valid") for c in padded.reshape(len(padded), -1).T], -1)


@dataclass
class Walk:
    recording: Recording
    path: np.ndarray  # frame, xz: smoothed
    facing: np.ndarray  # frame: smoothed, radians about Y from +Z
    ahead: np.ndarray  # frame: how far along the path
    root: np.ndarray  # frame, xyz: against the path, facing +Z
    turns: np.ndarray  # as the recording's, facing +Z
    features: np.ndarray  # frame, n: where the joints are and how they move, against the path


def taken_apart(recording: Recording, seconds: float) -> Walk:
    r = recording
    front = q_turn(r.turns[:, 0], np.broadcast_to([0.0, 0.0, 1.0], (len(r.root), 3)))
    facing = smoothed(np.unwrap(np.arctan2(front[:, 0], front[:, 2]))[:, None], seconds * r.rate)[
        :, 0
    ]
    path = smoothed(r.root[:, [0, 2]], seconds * r.rate)
    step = np.gradient(path, axis=0)
    ahead = np.cumsum(step[:, 0] * np.sin(facing) + step[:, 1] * np.cos(facing))
    back = q_about("Y", -facing)
    root = r.root.copy()
    root[:, [0, 2]] -= path
    root = q_turn(back, root)
    turns = r.turns.copy()
    turns[:, 0] = q_mul(back, turns[:, 0])
    local = Recording(r.header, r.names, r.parents, r.offsets, r.order, r.rate, root, turns)
    places = local.places().reshape(len(root), -1)
    # A tenth of a second of movement weighs as much as the same distance out of place.
    speed = np.gradient(places, axis=0) * r.rate * 0.1
    pace = np.gradient(ahead)[:, None] * r.rate * 0.1
    features = np.concatenate([places, speed, 3.0 * pace], 1) / math.sqrt(places.shape[1] / 3)
    return Walk(r, path, facing, ahead, root, turns, features)


def resampled(walk: Walk, at: np.ndarray) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """The body against its path at fractional frames: root, turns, and how far along."""
    low = np.clip(np.floor(at).astype(int), 0, len(walk.root) - 2)
    t = at - low
    root = walk.root[low] * (1 - t[:, None]) + walk.root[low + 1] * t[:, None]
    joints = walk.turns.shape[1]
    turns = q_between(
        walk.turns[low], walk.turns[low + 1], np.repeat(t[:, None], joints, 1)
    )
    ahead = walk.ahead[low] * (1 - t) + walk.ahead[low + 1] * t
    return root, turns, ahead


def clip_of(walk: Walk, root: np.ndarray, turns: np.ndarray) -> Recording:
    r = walk.recording
    return Recording(r.header, r.names, r.parents, r.offsets, r.order, RATE, root, turns)


def repeating(walk: Walk, first: int, last: int, shortest: float, longest: float, pace: float | None):
    """The window whose ends match best, made to repeat. Returns the clip and a report.

    `pace`, m/s, is how fast the style walks: slower stretches are halts and turns. None: it stands.
    """
    rate = walk.recording.rate
    turning = np.concatenate([[0.0], np.cumsum(np.abs(np.diff(walk.facing)))])
    best = None
    for length in range(round(shortest * rate), round(longest * rate) + 1):
        start = np.arange(first, last - length)
        if len(start) == 0:
            break
        apart = np.linalg.norm(
            walk.features[start + length] - walk.features[start], axis=1
        )
        turned = turning[start + length] - turning[start]
        if pace is not None:
            speed = (walk.ahead[start + length] - walk.ahead[start]) / (length / rate) / 100
            slow = np.maximum(0.0, 1.0 - speed / pace)
            cost = apart + 12.0 * turned / (length / rate) + 40.0 * slow
        else:
            cost = apart + 60.0 * turned
        k = int(np.argmin(cost))
        if best is None or cost[k] < best[0]:
            best = (float(cost[k]), int(start[k]), length, float(apart[k]), float(turned[k]))
    cost, start, length, apart, turned = best
    count = max(2, round(length / rate * RATE))
    root, turns, ahead = resampled(walk, start + np.arange(count + 1) * length / count)
    # Half of what is left between the ends is taken up at each, evenly over the clip.
    share = np.arange(count + 1) / count - 0.5
    root = root + share[:, None] * (root[0] - root[-1])
    left = q_mul(q_inv(turns[-1]), turns[0])
    turns = q_mul(turns, q_power(np.repeat(left[None], count + 1, 0), np.repeat(share[:, None], turns.shape[1], 1)))
    if pace is not None:  # at the speed it had, slowing and gaining within each stride as it did
        root[:, 2] += ahead - ahead[0]
    root[:, [0, 2]] -= root[0, [0, 2]]
    report = {"frame": start, "seconds": round(length / rate, 2), "cost": round(cost, 2),
              "ends_apart_cm": round(apart, 2), "turned_deg": round(math.degrees(turned), 1),
              "speed_m_s": round(float(root[-1, 2]) / 100 * rate / length, 2)}
    return clip_of(walk, root, turns), report


def half_turn(walk: Walk, first: int, last: int, pace: float):
    """The quickest half turn between two straight stretches. Returns the clip and a report."""
    rate = walk.recording.rate
    lead = round(0.5 * rate)
    best = None
    for length in range(round(0.8 * rate), round(3.0 * rate), 2):
        start = np.arange(first + lead, last - length - lead)
        turned = walk.facing[start + length] - walk.facing[start]
        before = np.abs(walk.facing[start] - walk.facing[start - lead])
        after = np.abs(walk.facing[start + length + lead] - walk.facing[start + length])
        speed_in = (walk.ahead[start] - walk.ahead[start - lead]) / lead * rate / 100
        speed_out = (walk.ahead[start + length + lead] - walk.ahead[start + length]) / lead * rate / 100
        # Tight, as at the end of a catwalk: out and back on nearly the same line.
        wide = np.linalg.norm(walk.path[start + length + lead] - walk.path[start - lead], axis=1) / 100
        cost = (0.6 * wide + 3.0 * np.abs(np.abs(turned) - math.pi) + before + after + 0.4 * length / rate
                + 2.0 * np.abs(speed_in / pace - 1) + 2.0 * np.abs(speed_out / pace - 1))
        k = int(np.argmin(cost))
        if best is None or cost[k] < best[0]:
            best = (float(cost[k]), int(start[k]), length, float(turned[k]))
    cost, start, length, turned = best
    begin, end = start - lead, start + length + lead
    count = round((end - begin) / rate * RATE)
    at = begin + np.arange(count + 1) * (end - begin) / count
    root, turns, _ = resampled(walk, at)
    frames = np.arange(len(walk.facing))
    facing = np.interp(at, frames, walk.facing)
    path = np.stack([np.interp(at, frames, walk.path[:, k]) for k in (0, 1)], -1)
    # Turned by just as much more or less, all along, as makes a half turn of it.
    whole = facing[-1] - facing[0]
    more = math.copysign(math.pi, whole) / whole
    step = np.diff(path, axis=0)
    middle = 0.5 * (facing[1:] + facing[:-1])
    way = np.arctan2(step[:, 0], step[:, 1]) - middle  # of the path, against the way it faces
    size = np.linalg.norm(step, axis=1)
    facing = (facing - facing[0]) * more
    way = way + 0.5 * (facing[1:] + facing[:-1])
    path = np.concatenate([[[0.0, 0.0]], np.cumsum(np.stack([size * np.sin(way), size * np.cos(way)], -1), 0)])
    onto = q_about("Y", facing)
    root = q_turn(onto, root)
    root[:, [0, 2]] += path
    turns[:, 0] = q_mul(onto, turns[:, 0])
    root[:, [0, 2]] -= root[0, [0, 2]]
    report = {"frame": begin, "seconds": round((end - begin) / rate, 2), "cost": round(cost, 2),
              "turned_deg": round(math.degrees(turned), 1)}
    return clip_of(walk, root, turns), report


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--only")
    options = parser.parse_args()
    sources = json.loads((Path(__file__).parent / "sources.json").read_text(encoding="utf-8"))
    OUT.mkdir(parents=True, exist_ok=True)
    for made in sources["clips"]:
        if options.only and not made["id"].startswith(options.only):
            continue
        path = options.source / made["file"]
        expected = sources["sources"][made["source"]]["files"][made["file"]]
        if hashlib.sha256(path.read_bytes()).hexdigest() != expected:
            raise SystemExit(f"{path.name} is not the file that sources.json names")
        recording = read_bvh(path)
        first, last = made["frames"]
        if made["kind"] == "stand":
            walk = taken_apart(recording, 1.0)
            clip, report = repeating(walk, first, last, 4.0, 7.0, None)
        elif made["kind"] == "walk":
            walk = taken_apart(recording, 0.4)
            clip, report = repeating(walk, first, last, 0.7, 6.0, made["pace"])
        else:
            walk = taken_apart(recording, 0.25)
            clip, report = half_turn(walk, first, last, made["pace"])
        write_bvh(OUT / f"{made['id']}.bvh", clip)
        print(made["id"], report)
    library = {
        "schema": 1,
        "clips": [
            {key: made[key] for key in ("id", "kind", "style", "character", "source") if key in made}
            for made in sources["clips"]
        ],
        "sources": {
            name: {key: value for key, value in source.items() if key != "files"}
            for name, source in sources["sources"].items()
        },
    }
    (OUT / "library.json").write_text(
        json.dumps(library, indent=2, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n"
    )


if __name__ == "__main__":
    main()
