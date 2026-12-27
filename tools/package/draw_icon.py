"""Draws the program's icon, fuail-app/windows/fuail.ico: a threaded needle over a line of stitches.

Needs Pillow (dev only). Run it again only to change the drawing; the result is in the repository.
"""

import math
import pathlib

from PIL import Image, ImageDraw

SIZE = 1024  # drawn large and made smaller, which smooths the edges
BLUE = (31, 78, 140, 255)
WHITE = (255, 255, 255, 255)
YELLOW = (255, 209, 71, 255)


def draw() -> Image.Image:
    image = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    d = ImageDraw.Draw(image)
    d.rounded_rectangle((16, 16, SIZE - 16, SIZE - 16), radius=190, fill=BLUE)
    # The stitches: three dashes along the foot.
    for x in (150, 420, 690):
        d.line((x, 850, x + 180, 850), fill=YELLOW, width=70)
    # The needle: a long thin leaf from its point, lower left, to its eye, upper right.
    point, eye = (190, 700), (800, 170)
    along = math.atan2(eye[1] - point[1], eye[0] - point[0])
    side = (-math.sin(along) * 62, math.cos(along) * 62)
    d.polygon([point, (eye[0] + side[0], eye[1] + side[1]), (eye[0] - side[0], eye[1] - side[1])],
              fill=WHITE)
    d.ellipse((eye[0] - 62, eye[1] - 62, eye[0] + 62, eye[1] + 62), fill=WHITE)
    # The thread, through the eye and down to the last stitch.
    hole = (775, 192)
    curve = []
    ends = (hole, (560, 700), (1000, 560), (850, 850))
    for i in range(161):
        t = i / 160
        w = ((1 - t) ** 3, 3 * t * (1 - t) ** 2, 3 * t * t * (1 - t), t ** 3)
        curve.append(tuple(sum(k * p[axis] for k, p in zip(w, ends)) for axis in (0, 1)))
    for x, y in curve:
        d.ellipse((x - 30, y - 30, x + 30, y + 30), fill=YELLOW)
    return image


if __name__ == "__main__":
    target = pathlib.Path(__file__).parents[2] / "fuail-app" / "windows" / "fuail.ico"
    draw().save(target, sizes=[(s, s) for s in (16, 20, 24, 32, 40, 48, 64, 128, 256)])
