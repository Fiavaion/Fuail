"""Render OBJ meshes to PNG previews for visual checks (dev only, M0 Spike C).

Each mesh is drawn front-on and from its left side with an orthographic z-buffered rasteriser and
flat Lambert shading, at a fixed scale (pixels per metre) and with the floor at a fixed row, so
images of different bodies can be compared for size. A lineup image shows every mesh front-on.

Usage: python -I preview_obj.py <out dir> <mesh.obj>...
Coordinates are read as metres with +Y up and +Z towards the viewer of the front view.
"""

import struct
import sys
import zlib
from pathlib import Path

import numpy as np

PIXELS_PER_METRE = 220
HEIGHT_PX = 600
FLOOR_ROW = 570
PANEL_WIDTH = 300
LIGHT = np.array([0.3, 0.5, 1.0]) / np.linalg.norm([0.3, 0.5, 1.0])


def read_obj(path):
    vertices, faces = [], []
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        parts = line.split()
        if parts and parts[0] == "v":
            vertices.append([float(x) for x in parts[1:4]])
        elif parts and parts[0] == "f":
            faces.append([int(token.split("/")[0]) - 1 for token in parts[1:4]])
    return np.array(vertices), np.array(faces)


def render(vertices, faces, axis_h, axis_depth, flip_h, floor_y):
    """One panel. axis_h is the horizontal model axis, axis_depth points towards the viewer."""
    image = np.full((HEIGHT_PX, PANEL_WIDTH), 255.0)
    depth = np.full((HEIGHT_PX, PANEL_WIDTH), -np.inf)
    h = vertices[:, axis_h] * (-1 if flip_h else 1)
    sx = PANEL_WIDTH / 2 + h * PIXELS_PER_METRE
    sy = FLOOR_ROW - (vertices[:, 1] - floor_y) * PIXELS_PER_METRE
    sz = vertices[:, axis_depth]
    view = np.zeros(3)
    view[axis_depth] = 1.0
    normals = np.cross(vertices[faces[:, 1]] - vertices[faces[:, 0]],
                       vertices[faces[:, 2]] - vertices[faces[:, 0]])
    normals /= np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), 1e-12)
    # Light from the viewer's upper right, expressed in model axes for this view.
    light = np.zeros(3)
    light[axis_h] = LIGHT[0] * (-1 if flip_h else 1)
    light[1] = LIGHT[1]
    light[axis_depth] = LIGHT[2]
    shade = 40 + 200 * np.clip(np.abs(normals @ light), 0, 1)
    for f, (a, b, c) in enumerate(faces):
        xs, ys = sx[[a, b, c]], sy[[a, b, c]]
        x0, x1 = int(max(np.floor(xs.min()), 0)), int(min(np.ceil(xs.max()), PANEL_WIDTH - 1))
        y0, y1 = int(max(np.floor(ys.min()), 0)), int(min(np.ceil(ys.max()), HEIGHT_PX - 1))
        if x0 > x1 or y0 > y1:
            continue
        area = (xs[1] - xs[0]) * (ys[2] - ys[0]) - (xs[2] - xs[0]) * (ys[1] - ys[0])
        if abs(area) < 1e-12:
            continue
        px, py = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        w0 = ((xs[1] - px) * (ys[2] - py) - (xs[2] - px) * (ys[1] - py)) / area
        w1 = ((xs[2] - px) * (ys[0] - py) - (xs[0] - px) * (ys[2] - py)) / area
        w2 = 1 - w0 - w1
        inside = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
        if not inside.any():
            continue
        z = w0 * sz[a] + w1 * sz[b] + w2 * sz[c]
        region = depth[y0:y1 + 1, x0:x1 + 1]
        nearer = inside & (z > region)
        region[nearer] = z[nearer]
        image[y0:y1 + 1, x0:x1 + 1][nearer] = shade[f]
    image[FLOOR_ROW, :] = 0
    for metre in (1.0, 2.0):  # height marks every metre above the floor
        row = int(FLOOR_ROW - metre * PIXELS_PER_METRE)
        if 0 <= row < HEIGHT_PX:
            image[row, :12] = 0
    return image


def write_png(path, grey):
    rows = np.clip(grey, 0, 255).astype(np.uint8)
    raw = b"".join(b"\x00" + row.tobytes() for row in rows)
    chunk = lambda kind, data: (struct.pack(">I", len(data)) + kind + data
                                + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF))
    header = struct.pack(">IIBBBBB", rows.shape[1], rows.shape[0], 8, 0, 0, 0, 0)
    Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
                           + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    out = Path(argv[1])
    out.mkdir(parents=True, exist_ok=True)
    fronts = []
    for name in argv[2:]:
        vertices, faces = read_obj(name)
        floor_y = vertices[:, 1].min()
        # Facing the body: its left (+X) is on the viewer's right.
        front = render(vertices, faces, axis_h=0, axis_depth=2, flip_h=False, floor_y=floor_y)
        # From the body's left (+X towards the viewer): its front (+Z) faces the viewer's left.
        side = render(vertices, faces, axis_h=2, axis_depth=0, flip_h=True, floor_y=floor_y)
        fronts.append(front)
        stem = Path(name).stem
        write_png(out / f"{stem}.png", np.hstack([front, side]))
        print(f"{stem}: stature {1000 * (vertices[:, 1].max() - floor_y):.1f} mm")
    write_png(out / "lineup.png", np.hstack(fronts))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
